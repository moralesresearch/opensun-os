/* SPDX-License-Identifier: CDDL-1.0
 * Copyright 2026 Abdon Morales
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "table.h"

#define MIB (1024 * 1024)
#define GPT_MIN_ENTRIES 128
#define MAX_LBS 4096

static guint32 get16 (const guchar *p) { return p[0] | p[1] << 8; }
static guint32 get32 (const guchar *p) { return get16 (p) | get16 (p + 2) << 16; }
static guint64 get64 (const guchar *p) { return get32 (p) | (guint64) get32 (p + 4) << 32; }
static void put32 (guchar *p, guint32 v) { for (int i = 0; i < 4; i++) p[i] = v >> (8 * i); }
static void put64 (guchar *p, guint64 v) { put32 (p, v); put32 (p + 4, v >> 32); }

static guint32
crc32 (const guchar *p, gsize n)
{
	guint32 c = ~0u;

	while (n--) {
		c ^= *p++;
		for (int i = 0; i < 8; i++)
			c = c >> 1 ^ (c & 1 ? 0xedb88320 : 0);
	}
	return ~c;
}

static gboolean
read_at (Disk *d, guint64 lba, void *buf, gsize len)
{
	return pread (d->fd, buf, len, lba * d->lbs) == (gssize) len;
}

static gboolean
write_at (Disk *d, guint64 lba, const void *buf, gsize len, GError **error)
{
	int e = d->write (d, lba, buf, len);

	if (e != 0)
		g_set_error (error, TABLE_ERROR, TABLE_FAILED, "Error writing the partition table: %s", g_strerror (e));
	return e == 0;
}

static gboolean
fail (GError **error, const char *message)
{
	g_set_error_literal (error, TABLE_ERROR, TABLE_FAILED, message);
	return FALSE;
}

/* On disk the first three groups are little-endian */
static char *
guid_to_string (const guchar *g)
{
	return g_strdup_printf ("%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", get32 (g), get16 (g + 4), get16 (g + 6),
	    g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
}

static gboolean
guid_from_string (const char *s, guchar *g)
{
	static const guint8 order[16] = { 3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15 };
	guint n = 0;

	for (; *s != '\0' && n < 32; s++) {
		int v = g_ascii_xdigit_value (*s);

		if (*s == '-')
			continue;
		if (v < 0)
			return FALSE;
		g[order[n / 2]] = n % 2 ? g[order[n / 2]] | v : v << 4;
		n++;
	}
	return n == 32 && *s == '\0';
}

static void
random_guid (guchar *g)
{
	char *s = g_uuid_string_random ();

	guid_from_string (s, g);
	g_free (s);
}

static void
part_free (gpointer data)
{
	Part *p = data;

	g_free (p->name);
	g_free (p->uuid);
	g_free (p);
}

void
table_free (Table *t)
{
	if (t == NULL)
		return;
	g_ptr_array_unref (t->parts);
	g_free (t);
}

Part *
table_find (Table *t, guint number)
{
	for (guint i = 0; t != NULL && i < t->parts->len; i++)
		if (((Part *) t->parts->pdata[i])->number == number)
			return t->parts->pdata[i];
	return NULL;
}

static gint
by_offset (gconstpointer a, gconstpointer b)
{
	const Part *x = *(Part *const *) a, *y = *(Part *const *) b;

	return x->offset != y->offset ? (x->offset < y->offset ? -1 : 1) : (gint) x->number - (gint) y->number;
}

/* ---- GPT ---- */

typedef struct {
	guchar *header;		/* one block */
	guchar *entries;
	guint32 num, esize;
	gsize len;		/* of the entries, in whole blocks */
	guint64 lba, other, first, last;
	gboolean both;		/* the other copy is good too */
} Gpt;

static void
gpt_free (Gpt *g)
{
	if (g == NULL)
		return;
	g_free (g->header);
	g_free (g->entries);
	g_free (g);
}

static Gpt *
gpt_read_at (Disk *d, guint64 lba)
{
	guint64 blocks = d->size / d->lbs;
	Gpt *g = g_new0 (Gpt, 1);
	guint32 hlen, crc;
	guchar *h = g->header = g_malloc0 (d->lbs);

	if (blocks < 40 || !read_at (d, lba, h, d->lbs) || memcmp (h, "EFI PART", 8) != 0)
		goto bad;
	hlen = get32 (h + 12);
	if (hlen < 92 || hlen > d->lbs)
		goto bad;
	crc = get32 (h + 16);
	put32 (h + 16, 0);
	if (crc32 (h, hlen) != crc || get64 (h + 24) != lba)
		goto bad;
	put32 (h + 16, crc);
	g->lba = lba;
	g->other = get64 (h + 32);
	g->first = get64 (h + 40);
	g->last = get64 (h + 48);
	g->num = get32 (h + 80);
	g->esize = get32 (h + 84);
	if (g->esize < 128 || g->esize > 4096 || g->num == 0 || g->num > 1024 || g->first > g->last || g->last >= blocks)
		goto bad;
	g->len = ((gsize) g->num * g->esize + d->lbs - 1) / d->lbs * d->lbs;
	if (get64 (h + 72) >= blocks || get64 (h + 72) + g->len / d->lbs > blocks)
		goto bad;
	g->entries = g_malloc0 (g->len);
	if (!read_at (d, get64 (h + 72), g->entries, g->len) || crc32 (g->entries, (gsize) g->num * g->esize) != get32 (h + 88))
		goto bad;
	return g;
 bad:
	gpt_free (g);
	return NULL;
}

/* The first copy, or the one at the end if that is damaged */
static Gpt *
gpt_read (Disk *d)
{
	guint64 last = d->size / d->lbs - 1;
	Gpt *g = gpt_read_at (d, 1), *b = gpt_read_at (d, g != NULL ? g->other : last);

	if (g == NULL)
		return b;
	g->both = b != NULL && b->len == g->len && memcmp (b->entries, g->entries, g->len) == 0;
	gpt_free (b);
	return g;
}

static gboolean
gpt_write_copy (Disk *d, Gpt *g, guint64 lba, guint64 other, guint64 entries, GError **error)
{
	guint32 hlen = get32 (g->header + 12);

	put64 (g->header + 24, lba);
	put64 (g->header + 32, other);
	put64 (g->header + 72, entries);
	put32 (g->header + 88, crc32 (g->entries, (gsize) g->num * g->esize));
	put32 (g->header + 16, 0);
	put32 (g->header + 16, crc32 (g->header, hlen));
	return write_at (d, entries, g->entries, g->len, error) && write_at (d, lba, g->header, d->lbs, error);
}

/* The copy at the end first, so that one good copy is there at any time */
static gboolean
gpt_write (Disk *d, Gpt *g, GError **error)
{
	guint64 end = d->size / d->lbs - 1, n = g->len / d->lbs;

	/* A disk image that was copied to a larger disk keeps its limits: its second copy moves only if there is room. */
	if (g->last + n >= end)
		return fail (error, "The partition table leaves no room for its second copy");
	if (g->first < 2 + n)
		return fail (error, "The partition table is of an unknown form");
	return gpt_write_copy (d, g, end, 1, end - n, error) && gpt_write_copy (d, g, 1, end, 2, error);
}

static guchar *
gpt_entry (Gpt *g, guint number)
{
	static const guchar zero[16];
	guchar *e;

	if (number < 1 || number > g->num)
		return NULL;
	e = g->entries + (gsize) (number - 1) * g->esize;
	return memcmp (e, zero, 16) != 0 ? e : NULL;
}

static void
gpt_set_name (guchar *e, const char *name)
{
	glong n = 0;
	gunichar2 *w = g_utf8_to_utf16 (name, -1, NULL, &n, NULL);

	memset (e + 56, 0, 72);
	for (glong i = 0; w != NULL && i < n && i < 36; i++) {
		e[56 + 2 * i] = w[i] & 0xff;
		e[57 + 2 * i] = w[i] >> 8;
	}
	g_free (w);
}

static void
gpt_list (Disk *d, Gpt *g, Table *t)
{
	t->type = "gpt";
	t->first = g->first * d->lbs;
	t->last = (g->last + 1) * d->lbs;
	for (guint n = 1; n <= g->num; n++) {
		guchar *e = gpt_entry (g, n);
		gunichar2 w[37] = { 0 };
		char *s;
		Part *p;

		if (e == NULL || get64 (e + 40) < get64 (e + 32) || get64 (e + 40) >= d->size / d->lbs)
			continue;
		p = g_new0 (Part, 1);
		p->number = n;
		p->offset = get64 (e + 32) * d->lbs;
		p->size = (get64 (e + 40) - get64 (e + 32) + 1) * d->lbs;
		s = guid_to_string (e);
		g_strlcpy (p->type, s, sizeof p->type);
		g_free (s);
		p->uuid = guid_to_string (e + 16);
		p->flags = get64 (e + 48);
		for (int i = 0; i < 36; i++)
			w[i] = get16 (e + 56 + 2 * i);
		p->name = g_utf16_to_utf8 (w, -1, NULL, NULL, NULL);
		if (p->name == NULL)
			p->name = g_strdup ("");
		g_ptr_array_add (t->parts, p);
	}
}

/* ---- MBR ---- */

static gboolean
is_extended (guint type)
{
	return type == 0x05 || type == 0x0f || type == 0x85;
}

static Part *
mbr_part (Disk *d, const guchar *e, guint number, guint64 base, guint32 signature)
{
	Part *p = g_new0 (Part, 1);

	p->number = number;
	p->offset = (base + get32 (e + 8)) * d->lbs;
	p->size = (guint64) get32 (e + 12) * d->lbs;
	g_snprintf (p->type, sizeof p->type, "0x%02x", e[4]);
	p->name = g_strdup ("");
	p->uuid = g_strdup_printf ("%08x-%02x", signature, number);
	p->flags = e[0];
	return p;
}

static gboolean
mbr_list (Disk *d, const guchar *b, Table *t)
{
	guint found = 0;

	if (b[510] != 0x55 || b[511] != 0xaa)
		return FALSE;
	/* The first block of a FAT or NTFS file system has the same end: a table's flags are 0 or 0x80. */
	for (int i = 0; i < 4; i++) {
		const guchar *e = b + 446 + 16 * i;

		if ((e[0] & 0x7f) != 0 || (e[4] != 0 && (get32 (e + 12) == 0 || (guint64) get32 (e + 8) * d->lbs >= d->size)))
			return FALSE;
		found += e[4] != 0;
	}
	if (found == 0 && (memcmp (b + 54, "FAT", 3) == 0 || memcmp (b + 82, "FAT", 3) == 0 || memcmp (b + 3, "NTFS", 4) == 0 ||
	    memcmp (b + 3, "EXFAT", 5) == 0))
		return FALSE;
	t->type = "dos";
	t->first = MIN (MIB, d->size);
	t->last = MIN (d->size, (guint64) G_MAXUINT32 * d->lbs);
	for (int i = 0; i < 4; i++) {
		const guchar *e = b + 446 + 16 * i;
		Part *p;

		if (e[4] == 0)
			continue;
		p = mbr_part (d, e, i + 1, 0, get32 (b + 440));
		g_ptr_array_add (t->parts, p);
		if (is_extended (e[4])) {
			/* Each logical partition's block names it and the next such block */
			guint64 start = get32 (e + 8), at = start;
			guchar *l = g_malloc0 (d->lbs);

			p->container = TRUE;
			for (guint n = 5; n < 37 && at * d->lbs < d->size && read_at (d, at, l, d->lbs) &&
			    l[510] == 0x55 && l[511] == 0xaa; n++) {
				if (l[446 + 4] != 0 && get32 (l + 446 + 12) != 0) {
					Part *q = mbr_part (d, l + 446, n, at, get32 (b + 440));

					q->contained = TRUE;
					g_ptr_array_add (t->parts, q);
				}
				if (!is_extended (l[462 + 4]) || get32 (l + 462 + 8) == 0 || start + get32 (l + 462 + 8) <= at)
					break;
				at = start + get32 (l + 462 + 8);
			}
			g_free (l);
		}
	}
	return TRUE;
}

/* ---- both ---- */

Table *
table_read (Disk *d)
{
	Table *t = g_new0 (Table, 1);
	guchar *b = g_malloc0 (MAX (d->lbs, 512));
	Gpt *g;

	t->parts = g_ptr_array_new_with_free_func (part_free);
	if (d->lbs >= 512 && d->lbs <= MAX_LBS && d->size > 0 && read_at (d, 0, b, d->lbs)) {
		gboolean protective = b[510] == 0x55 && b[511] == 0xaa &&
		    (b[450] == 0xee || b[466] == 0xee || b[482] == 0xee || b[498] == 0xee);

		/* A GPT left over under a newer MBR does not count */
		g = protective ? gpt_read (d) : NULL;
		if (g != NULL)
			gpt_list (d, g, t);
		else if (!protective)
			mbr_list (d, b, t);
		gpt_free (g);
	}
	g_free (b);
	g_ptr_array_sort (t->parts, by_offset);
	return t;
}

gboolean
table_wipe (Disk *d, GError **error)
{
	guint64 blocks = d->size / d->lbs, n = MIN (MIB / d->lbs, blocks);
	guchar *z = g_malloc0 (n * d->lbs);
	gboolean ok = write_at (d, blocks - n, z, n * d->lbs, error) && write_at (d, 0, z, n * d->lbs, error);

	g_free (z);
	return ok;
}

gboolean
table_create (Disk *d, const char *type, GError **error)
{
	guint64 blocks = d->size / d->lbs;
	guchar *b;
	gboolean ok;

	if (d->size < 4 * MIB)
		return fail (error, "The disk is too small");
	if (g_strcmp0 (type, "dos") != 0 && g_strcmp0 (type, "gpt") != 0) {
		g_set_error (error, TABLE_ERROR, TABLE_UNSUPPORTED, "Partition tables of type %s can't be made here", type);
		return FALSE;
	}
	if (!table_wipe (d, error))
		return FALSE;
	b = g_malloc0 (d->lbs);
	b[510] = 0x55;
	b[511] = 0xaa;
	if (*type == 'd') {
		do put32 (b + 440, g_random_int ()); while (get32 (b + 440) == 0);
		ok = write_at (d, 0, b, d->lbs, error);
	} else {
		guint32 n = (GPT_MIN_ENTRIES * 128 + d->lbs - 1) / d->lbs;
		Gpt g = { .header = g_malloc0 (d->lbs), .num = GPT_MIN_ENTRIES, .esize = 128, .len = (gsize) n * d->lbs };

		g.entries = g_malloc0 (g.len);
		b[446 + 2] = 2;
		b[446 + 4] = 0xee;
		b[446 + 5] = b[446 + 6] = b[446 + 7] = 0xff;
		put32 (b + 446 + 8, 1);
		put32 (b + 446 + 12, MIN (blocks - 1, G_MAXUINT32));
		memcpy (g.header, "EFI PART\0\0\1\0\x5c\0\0\0", 16);
		g.first = 2 + n;
		g.last = blocks - 2 - n;
		put64 (g.header + 40, g.first);
		put64 (g.header + 48, g.last);
		random_guid (g.header + 56);
		put32 (g.header + 80, g.num);
		put32 (g.header + 84, g.esize);
		ok = write_at (d, 0, b, d->lbs, error) && gpt_write (d, &g, error);
		g_free (g.header);
		g_free (g.entries);
	}
	g_free (b);
	return ok;
}

/* Where a partition can go: its start on a whole MiB, its end before the next one. */
static gboolean
find_room (Disk *d, Table *t, guint64 *offset, guint64 *size, GError **error)
{
	guint64 start = (MAX (*offset, t->first) + MIB - 1) / MIB * MIB, end, limit = t->last;

	/* 0 means the first free place */
	for (guint i = 0; *offset == 0 && i < t->parts->len; i++) {
		Part *p = t->parts->pdata[i];

		if (!p->contained && start >= p->offset && start < p->offset + p->size)
			start = (p->offset + p->size + MIB - 1) / MIB * MIB;
	}
	for (guint i = 0; i < t->parts->len; i++) {
		Part *p = t->parts->pdata[i];

		if (p->contained)
			continue;
		if (start >= p->offset && start < p->offset + p->size)
			return fail (error, "There is a partition at that place already");
		if (p->offset > start)
			limit = MIN (limit, p->offset);
	}
	if (start >= limit)
		return fail (error, "There is not enough free space at that place");
	/* A request for the whole gap counts from its unrounded start */
	end = *size == 0 || *size > limit - start ? limit : start + *size;
	if (*size > limit - start && *size - (limit - start) > 2 * MIB)
		return fail (error, "There is not enough free space at that place");
	end = end / d->lbs * d->lbs;
	if (end <= start)
		return fail (error, "There is not enough free space at that place");
	*offset = start;
	*size = end - start;
	return TRUE;
}

static guint
mbr_type (const char *type)
{
	char *end;
	guint64 v = type != NULL ? g_ascii_strtoull (type, &end, 0) : 0;

	return type != NULL && end != type && *end == '\0' && v < 256 ? v : 0;
}

static void
mbr_set (guchar *e, Disk *d, guint64 offset, guint64 size, guint type)
{
	memset (e, 0, 16);
	/* No cylinders: these values say "use the block numbers" */
	e[1] = 0xfe; e[2] = e[3] = 0xff;
	e[4] = type;
	e[5] = 0xfe; e[6] = e[7] = 0xff;
	put32 (e + 8, offset / d->lbs);
	put32 (e + 12, size / d->lbs);
}

static guint
create_in (Disk *d, Table *t, guint64 offset, guint64 size, const char *type, const char *name, GError **error)
{
	guint n;

	if (t->type == NULL)
		return fail (error, "The disk has no partition table");
	if (!find_room (d, t, &offset, &size, error))
		return 0;
	if (*t->type == 'g') {
		Gpt *g = gpt_read (d);
		guchar *e, guid[16];

		if (type == NULL || !guid_from_string (type, guid)) {
			gpt_free (g);
			return fail (error, "Unknown partition type");
		}
		for (n = 1; g != NULL && n <= g->num && gpt_entry (g, n) != NULL; n++)
			;
		if (g == NULL || n > g->num) {
			gpt_free (g);
			return fail (error, "The partition table is full");
		}
		e = g->entries + (gsize) (n - 1) * g->esize;
		memset (e, 0, g->esize);
		memcpy (e, guid, 16);
		random_guid (e + 16);
		put64 (e + 32, offset / d->lbs);
		put64 (e + 40, (offset + size) / d->lbs - 1);
		gpt_set_name (e, name != NULL ? name : "");
		if (!gpt_write (d, g, error))
			n = 0;
		gpt_free (g);
	} else {
		guchar *b = g_malloc0 (d->lbs);
		guint code = mbr_type (type);

		for (n = 1; n <= 4 && table_find (t, n) != NULL; n++)
			;
		if (is_extended (code)) {
			g_set_error_literal (error, TABLE_ERROR, TABLE_UNSUPPORTED, "Extended partitions can't be made here");
			n = 0;
		} else if (code == 0) {
			n = fail (error, "Unknown partition type");
		} else if (n > 4) {
			n = fail (error, "This type of partition table holds four partitions at most");
		} else if (!read_at (d, 0, b, d->lbs)) {
			n = fail (error, "The partition table can't be read");
		} else {
			mbr_set (b + 446 + 16 * (n - 1), d, offset, size, code);
			if (!write_at (d, 0, b, d->lbs, error))
				n = 0;
		}
		g_free (b);
	}
	return n;
}

guint
part_create (Disk *d, guint64 offset, guint64 size, const char *type, const char *name, GError **error)
{
	Table *t = table_read (d);
	guint n = create_in (d, t, offset, size, type, name, error);

	table_free (t);
	return n;
}

/* An entry of either kind, changed or cleared */
static gboolean
edit (Disk *d, guint number, gboolean clear, const char *type, const char *name, gboolean set_flags, guint64 flags, GError **error)
{
	Table *t = table_read (d);
	Part *p = table_find (t, number);
	gboolean ok = FALSE;

	if (p == NULL) {
		fail (error, "The partition is no longer there");
	} else if (*t->type == 'g') {
		Gpt *g = gpt_read (d);
		guchar *e = gpt_entry (g, number), guid[16];

		if (type != NULL && !guid_from_string (type, guid)) {
			fail (error, "Unknown partition type");
		} else {
			if (clear)
				memset (e, 0, g->esize);
			else {
				if (type != NULL)
					memcpy (e, guid, 16);
				if (name != NULL)
					gpt_set_name (e, name);
				if (set_flags)
					put64 (e + 48, flags);
			}
			ok = gpt_write (d, g, error);
		}
		gpt_free (g);
	} else if (p->contained) {
		g_set_error_literal (error, TABLE_ERROR, TABLE_UNSUPPORTED, "Logical partitions can't be changed here");
	} else {
		guchar *b = g_malloc0 (d->lbs), *e = b + 446 + 16 * (number - 1);
		guint code = mbr_type (type);

		if (clear && p->container)
			for (guint i = 0; i < t->parts->len; i++)
				if (((Part *) t->parts->pdata[i])->contained)
					code = 256;
		if (code == 256)
			fail (error, "There are still logical partitions in it");
		else if (type != NULL && (code == 0 || is_extended (code) != p->container))
			fail (error, "The partition can't have that type");
		else if (!read_at (d, 0, b, d->lbs))
			fail (error, "The partition table can't be read");
		else {
			if (clear)
				memset (e, 0, 16);
			else {
				if (type != NULL)
					e[4] = code;
				if (set_flags) {
					for (int i = 0; (flags & 0x80) && i < 4; i++)
						b[446 + 16 * i] = 0;	/* one active partition */
					e[0] = flags & 0x80;
				}
			}
			ok = write_at (d, 0, b, d->lbs, error);
		}
		g_free (b);
	}
	table_free (t);
	return ok;
}

gboolean
part_delete (Disk *d, guint number, GError **error)
{
	return edit (d, number, TRUE, NULL, NULL, FALSE, 0, error);
}

gboolean
part_modify (Disk *d, guint number, const char *type, const char *name, gboolean set_flags, guint64 flags, GError **error)
{
	return edit (d, number, FALSE, type, name, set_flags, flags, error);
}
