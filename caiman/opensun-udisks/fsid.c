/* SPDX-License-Identifier: CDDL-1.0
 * Copyright 2026 Abdon Morales
 */
#include <string.h>
#include <unistd.h>
#ifdef __sun
#include <libnvpair.h>
#include <sys/fs/zfs.h>
#endif
#include "fsid.h"

#define HEAD (512 * 1024)

static guint32 get16 (const guchar *p) { return p[0] | p[1] << 8; }
static guint32 get32 (const guchar *p) { return get16 (p) | get16 (p + 2) << 16; }
static guint32 get16b (const guchar *p) { return p[0] << 8 | p[1]; }
static gboolean is (const guchar *p, const char *s) { return memcmp (p, s, strlen (s)) == 0; }

/* Text of a fixed length, without the blanks at its end */
static char *
text (const guchar *p, gsize n)
{
	char *s = g_strndup ((const char *) p, n), *u;

	g_strchomp (s);
	u = g_utf8_validate (s, -1, NULL) ? g_strdup (s) : g_convert (s, -1, "UTF-8", "CP850", NULL, NULL, NULL);
	g_free (s);
	return u != NULL ? u : g_strdup ("");
}

static char *
text16 (const guchar *p, gsize units, gboolean big)
{
	gunichar2 *w = g_new0 (gunichar2, units + 1);
	char *s;

	for (gsize i = 0; i < units; i++)
		w[i] = big ? get16b (p + 2 * i) : get16 (p + 2 * i);
	s = g_utf16_to_utf8 (w, -1, NULL, NULL, NULL);
	g_free (w);
	return s != NULL ? g_strchomp (s) : g_strdup ("");
}

static char *
uuid (const guchar *p)
{
	return g_strdup_printf ("%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", p[0], p[1], p[2], p[3],
	    p[4], p[5], p[6], p[7], p[8], p[9], p[10], p[11], p[12], p[13], p[14], p[15]);
}

static gboolean
found (FsId *f, const char *usage, const char *type, char *label, char *id)
{
	f->usage = usage;
	f->type = type;
	if (label != NULL) {
		g_free (f->label);
		f->label = label;
	}
	if (id != NULL) {
		g_free (f->uuid);
		f->uuid = id;
	}
	return TRUE;
}

/* The first two of the four labels of a disk in a pool */
static gboolean
zfs (FsId *f, const guchar *b, gsize len)
{
#ifdef __sun
	for (gsize at = 16 * 1024; at + 112 * 1024 <= len; at += 256 * 1024) {
		nvlist_t *nv = NULL, *tree = NULL, **kids;
		uint64_t v;
		uint_t n;
		char *s;

		if (nvlist_unpack ((char *) b + at, 112 * 1024, &nv, 0) != 0)
			continue;
		if (nvlist_lookup_uint64 (nv, ZPOOL_CONFIG_POOL_STATE, &v) == 0 && v != POOL_STATE_DESTROYED) {
			f->pool_state = v;
			(void) nvlist_lookup_uint64 (nv, ZPOOL_CONFIG_GUID, &f->vdev);
			if (nvlist_lookup_uint64 (nv, ZPOOL_CONFIG_POOL_GUID, &f->pool) != 0)
				f->pool = 0;	/* a spare: its pool is not named */
			found (f, "raid", "zfs_member", NULL, g_strdup_printf ("%" G_GUINT64_FORMAT, f->pool));
			if (nvlist_lookup_string (nv, ZPOOL_CONFIG_POOL_NAME, &s) == 0)
				found (f, f->usage, f->type, g_strdup (s), NULL);
			(void) nvlist_lookup_uint64 (nv, ZPOOL_CONFIG_VDEV_CHILDREN, &f->pool_vdevs);
			if (nvlist_lookup_nvlist (nv, ZPOOL_CONFIG_VDEV_TREE, &tree) == 0) {
				if (nvlist_lookup_string (tree, ZPOOL_CONFIG_TYPE, &s) == 0) {
					uint64_t p;

					f->level = strcmp (s, "raidz") == 0 && nvlist_lookup_uint64 (tree, ZPOOL_CONFIG_NPARITY, &p) == 0 ?
					    g_strdup_printf ("raidz%d", (int) p) : g_strdup (s);
				}
				f->pool_devices = nvlist_lookup_nvlist_array (tree, ZPOOL_CONFIG_CHILDREN, &kids, &n) == 0 ? n : 1;
			}
			nvlist_free (nv);
			return TRUE;
		}
		nvlist_free (nv);
	}
#else
	(void) f, (void) b, (void) len;
#endif
	return FALSE;
}

/* The volume label is an entry in the root folder */
static char *
fat_label (int fd, guint64 offset, const guchar *b, gboolean fat32)
{
	guint bps = get16 (b + 11), spc = b[13], fats = b[16];
	guint64 fat = fat32 ? get32 (b + 36) : get16 (b + 22), data = (get16 (b + 14) + fats * fat) * bps;
	guint64 at = fat32 ? data + (guint64) (get32 (b + 44) - 2) * spc * bps : data;
	gsize n = fat32 ? (gsize) spc * bps : (gsize) get16 (b + 17) * 32;
	guchar *d;
	char *ret = NULL;

	n = (MIN (n, 128 * 1024) + 4095) / 4096 * 4096;
	d = g_malloc0 (n);
	/* Raw disks want whole blocks */
	if (at % 512 == 0 && pread (fd, d, n, offset + at) == (gssize) n)
		for (gsize i = 0; i + 32 <= n && d[i] != 0; i += 32)
			if (d[i] != 0xe5 && (d[i + 11] & 0x3f) == 0x08) {
				ret = text (d + i, 11);
				break;
			}
	g_free (d);
	return ret;
}

/* The volume's name is an attribute of file 3 */
static char *
ntfs_label (int fd, guint64 offset, const guchar *b)
{
	guint64 cluster = (guint64) get16 (b + 11) * b[13], at;
	int r = (gint8) b[64];
	guint64 rec = r < 0 ? (guint64) 1 << MIN (-r, 20) : r * cluster;
	guchar d[4096];

	if (rec < 1024 || rec > sizeof d)
		return NULL;
	at = (get32 (b + 48) | (guint64) get32 (b + 52) << 32) * cluster + 3 * rec;
	if (at % 512 != 0 || pread (fd, d, rec, offset + at) != (gssize) rec || !is (d, "FILE"))
		return NULL;
	for (guint64 i = get16 (d + 20); i + 24 <= rec && get32 (d + i + 4) >= 24; i += get32 (d + i + 4))
		if (get32 (d + i) == 0x60) {
			guint64 n = get32 (d + i + 16), v = i + get16 (d + i + 20);

			return d[i + 8] == 0 && n <= 256 && v + n <= rec ? text16 (d + v, n / 2, FALSE) : NULL;
		}
	return NULL;
}

static gboolean
identify (FsId *f, int fd, guint64 offset, guint64 size, const guchar *b, gsize len)
{
	static const guchar none[16];

	if (len < 128 * 1024)
		return FALSE;
	if (is (b, "LUKS\xba\xbe"))
		return found (f, "crypto", "crypto_LUKS", NULL, g_strndup ((const char *) b + 168, 36));
	/* Before the others: a pool does not clear what its first 8 KiB held */
	if (zfs (f, b, len))
		return TRUE;
	if (is (b + 3, "NTFS    "))
		return found (f, "filesystem", "ntfs", ntfs_label (fd, offset, b), g_strdup_printf ("%08X%08X", get32 (b + 76), get32 (b + 72)));
	if (is (b + 3, "EXFAT   ")) {
		/* The label is one of the first entries of the root folder */
		guint shift = b[108], cluster = b[109];
		guint64 at = shift >= 9 && shift <= 12 && cluster <= 16 ?
		    ((guint64) get32 (b + 88) + ((guint64) (get32 (b + 96) - 2) << cluster)) << shift : size;
		guchar d[4096];
		char *label = NULL;

		if (at < size && pread (fd, d, sizeof d, offset + at) == sizeof d)
			for (int i = 0; i < 4096 && d[i] != 0; i += 32)
				if (d[i] == 0x83 && d[i + 1] <= 11)
					label = text16 (d + i + 2, d[i + 1], FALSE);
		return found (f, "filesystem", "exfat", label, g_strdup_printf ("%04X-%04X", get16 (b + 102), get16 (b + 100)));
	}
	if (b[510] == 0x55 && b[511] == 0xaa && (b[0] == 0xeb || b[0] == 0xe9) && get16 (b + 11) >= 512 && get16 (b + 11) <= 4096 &&
	    b[13] != 0 && (b[13] & (b[13] - 1)) == 0 && get16 (b + 14) != 0 && (b[16] == 1 || b[16] == 2)) {
		gboolean big = is (b + 82, "FAT32");

		if (big || is (b + 54, "FAT")) {
			const guchar *x = big ? b + 64 : b + 36;
			char *label = fat_label (fd, offset, b, big);

			if (label == NULL && x[2] == 0x29 && !is (x + 7, "NO NAME"))
				label = text (x + 7, 11);
			/* what illumos's mkfs writes when there is no name */
			if (g_strcmp0 (label, "NONAME") == 0)
				*label = '\0';
			g_free (f->version);
			f->version = big ? g_strdup ("FAT32") : text (b + 54, 5);
			return found (f, "filesystem", "vfat", label, get32 (x + 3) != 0 ? g_strdup_printf ("%04X-%04X", get16 (x + 5), get16 (x + 3)) : NULL);
		}
	}
	if (get16 (b + 1024 + 56) == 0xef53) {
		const guchar *s = b + 1024;
		guint32 compat = get32 (s + 92), incompat = get32 (s + 96), ro = get32 (s + 100);

		return found (f, "filesystem", (incompat & ~0x16u) || (ro & ~0x7u) ? "ext4" : compat & 4 ? "ext3" : "ext2",
		    text (s + 120, 16), uuid (s + 104));
	}
	if (is (b, "XFSB"))
		return found (f, "filesystem", "xfs", text (b + 108, 12), uuid (b + 32));
	if (is (b + 65536 + 64, "_BHRfS_M"))
		return found (f, "filesystem", "btrfs", text (b + 65536 + 299, 256), uuid (b + 65536 + 32));
	if (is (b + 1024, "H+") || is (b + 1024, "HX"))
		return found (f, "filesystem", "hfsplus", NULL, NULL);
	if (is (b + 1024, "BD") && get16b (b + 1024 + 20) >= 512)
		return found (f, "filesystem", "hfs", NULL, NULL);
	if (is (b + 32, "NXSB"))
		return found (f, "filesystem", "apfs", NULL, uuid (b + 72));
	if (get32 (b + 8192 + 1372) == 0x00011954 || get32 (b + 8192 + 1372) == 0xdecade)
		return found (f, "filesystem", "ufs", text (b + 8192 + 1100, 6), NULL);
	if (is (b + 32768 + 1, "CD001")) {
		const guchar *p = b + 32768;
		char *label = text (p + 40, 32);

		/* The second one can hold the full name in Unicode */
		for (const guchar *q = p + 2048; q < b + 32768 + 16 * 2048 && is (q + 1, "CD001") && *q != 255; q += 2048)
			if (*q == 2 && q[88] == '%' && q[89] == '/') {
				char *full = text16 (q + 40, 16, TRUE);

				if (*full != '\0' && !g_str_has_prefix (label, full)) {
					g_free (label);
					label = g_strdup (full);
				}
				g_free (full);
			}
		return found (f, "filesystem", "iso9660", label, NULL);
	}
	if (is (b + 32768 + 1, "BEA01"))
		return found (f, "filesystem", "udf", NULL, NULL);
	if (is (b + 4086, "SWAPSPACE2"))
		return found (f, "other", "swap", text (b + 1052, 16), memcmp (b + 1036, none, 16) ? uuid (b + 1036) : NULL);
	if (is (b + 512, "LABELONE") || is (b + 536, "LVM2 001"))
		return found (f, "raid", "LVM2_member", NULL, NULL);
	if (get32 (b + 4096) == 0xa92b4efc || get32 (b) == 0xa92b4efc)
		return found (f, "raid", "linux_raid_member", NULL, NULL);
	return FALSE;
}

FsId *
fsid_read (int fd, guint64 offset, guint64 size)
{
	FsId *f = g_new0 (FsId, 1);
	guint64 want = MIN (HEAD, size / 4096 * 4096);
	guchar *b = g_malloc0 (HEAD);
	gssize n = want > 0 ? pread (fd, b, want, offset) : 0;

	f->usage = f->type = "";
	f->pool_state = -1;
	f->version = g_strdup ("");
	f->label = g_strdup ("");
	f->uuid = g_strdup ("");
	if (n > 0)
		(void) identify (f, fd, offset, size, b, n);
	g_free (b);
	return f;
}

void
fsid_free (FsId *f)
{
	if (f == NULL)
		return;
	g_free (f->version);
	g_free (f->label);
	g_free (f->uuid);
	g_free (f->level);
	g_free (f);
}
