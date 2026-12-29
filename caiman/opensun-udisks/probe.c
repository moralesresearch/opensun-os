/* SPDX-License-Identifier: CDDL-1.0
 * Copyright 2026 Abdon Morales
 */
#include <stdio.h>
#include <sys/types.h>
#include <sys/dkio.h>
#include <sys/efi_partition.h>
#include <sys/fs/zfs.h>
#include <sys/mnttab.h>
#include <sys/stat.h>
#include <errno.h>
#include <fcntl.h>
#include <libdevinfo.h>
#include <libnvpair.h>
#include <libzfs.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <stropts.h>
#include <unistd.h>
#include <gio/gio.h>
#include "probe.h"

/* ---- disks ---- */

static int
label_write (Disk *d, guint64 lba, const void *buf, gsize len)
{
	const guchar *p = buf;

	/* A master boot record on its own */
	if (lba == 0 && len == d->lbs && p[510] == 0x55 && p[511] == 0xaa && p[450] != 0xee)
		return ioctl (d->fd, DKIOCSMBOOT, buf) == 0 ? 0 : errno;
	while (len > 0) {
		gsize n = MIN (len, 128 * 1024);
		dk_efi_t e = { .dki_lba = lba, .dki_length = n };

		e.dki_data = (efi_gpt_t *) p;
		if (ioctl (d->fd, DKIOCSETEFI, &e) != 0)
			return errno;
		p += n;
		len -= n;
		lba += n / d->lbs;
	}
	return 0;
}

gboolean
disk_open (Disk *d, Drive *v, gboolean writable, GError **error)
{
	char *path = g_strdup_printf ("/dev/rdsk/%sp0", v->name);

	d->fd = open (path, (writable ? O_RDWR : O_RDONLY) | O_NDELAY | O_CLOEXEC);
	if (d->fd < 0)
		g_set_error (error, G_IO_ERROR, g_io_error_from_errno (errno), "Error opening %s: %s", path, g_strerror (errno));
	d->lbs = v->lbs;
	d->size = v->size;
	d->write = label_write;
	g_free (path);
	return d->fd >= 0;
}

void
disk_close (Disk *d)
{
	struct extpart_info info;

	/* Asking for a partition's place makes the driver read the table again */
	(void) ioctl (d->fd, DKIOCEXTPARTINFO, &info);
	close (d->fd);
}

static char *
prop (di_node_t node, const char *name)
{
	char *s;

	return g_strstrip (g_strdup (di_prop_lookup_strings (DDI_DEV_T_ANY, node, name, &s) > 0 ? s : ""));
}

/* Names and the bus, from the device tree */
static void
describe (Drive *v, const char *link)
{
	char path[PATH_MAX], *end;
	di_node_t node;

	v->bus = "scsi";
	if (realpath (link, path) == NULL || !g_str_has_prefix (path, "/devices/"))
		return;
	if ((end = strrchr (path, ':')) != NULL)
		*end = '\0';
	node = di_init (path + strlen ("/devices"), DINFOCPYALL);
	if (node != DI_NODE_NIL) {
		v->vendor = prop (node, "inquiry-vendor-id");
		v->model = prop (node, "inquiry-product-id");
		v->revision = prop (node, "inquiry-revision-id");
		v->serial = prop (node, "inquiry-serial-no");
		di_fini (node);
	}
	if (strstr (path, "/storage@") != NULL || strstr (path, "/scsa2usb") != NULL) {
		v->bus = "usb";
	} else if ((end = strrchr (path, '/')) != NULL) {
		const char *driver = NULL;

		*end = '\0';
		node = di_init (path + strlen ("/devices"), DINFOCPYALL);
		if (node != DI_NODE_NIL) {
			driver = di_driver_name (node);
			if (driver != NULL && strcmp (driver, "nvme") == 0)
				v->bus = "nvme";
			else if (driver != NULL && strcmp (driver, "vioblk") == 0)
				v->bus = "virtio";
			else if (driver != NULL && (strcmp (driver, "ahci") == 0 || strcmp (driver, "ata") == 0 || strcmp (driver, "pci-ide") == 0))
				v->bus = "ata";
			di_fini (node);
		}
	}
	/* What stands for a SATA disk's maker */
	if (v->vendor != NULL && strcmp (v->vendor, "ATA") == 0)
		*v->vendor = '\0';
}

static void
part_copy_free (Part *p)
{
	if (p == NULL)
		return;
	g_free (p->name);
	g_free (p->uuid);
	g_free (p);
}

static void
dev_free (gpointer data)
{
	Dev *d = data;

	g_free (d->id);
	g_free (d->node);
	g_strfreev (d->mounts);
	part_copy_free (d->part);
	fsid_free (d->fs);
	g_free (d);
}

static void
drive_free (gpointer data)
{
	Drive *v = data;

	g_free (v->name);
	g_free (v->vendor);
	g_free (v->model);
	g_free (v->revision);
	g_free (v->serial);
	table_free (v->table);
	g_free (v);
}

static void
leaf_free (gpointer data)
{
	Leaf *l = data;

	g_free (l->path);
	g_free (l);
}

static void
pool_free (gpointer data)
{
	Pool *p = data;

	g_free (p->name);
	g_free (p->level);
	g_ptr_array_unref (p->leaves);
	g_free (p);
}

static guint64
rdev_of (const char *node)
{
	char *path = g_strconcat ("/dev/dsk/", node, NULL);
	struct stat st;
	guint64 ret = stat (path, &st) == 0 ? st.st_rdev : 0;

	g_free (path);
	return ret;
}

/* Which device node a partition has. The eighth of a GPT has none: the name
 * stands for the whole disk. */
static char *
part_node (Drive *v, Part *p)
{
	if (*v->table->type == 'd')
		return g_strdup_printf ("%sp%u", v->name, p->number);
	return p->number <= 16 && p->number != 8 ? g_strdup_printf ("%ss%u", v->name, p->number - 1) : NULL;
}

static void
add_disk (World *w, const char *name)
{
	char *raw = g_strdup_printf ("/dev/rdsk/%sp0", name);
	struct dk_minfo info;
	struct dk_cinfo ctl;
	int fd = open (raw, O_RDONLY | O_NDELAY | O_CLOEXEC), yes;
	Drive *v;
	Dev *d;

	if (fd < 0 || ioctl (fd, DKIOCINFO, &ctl) != 0)
		goto out;
	v = g_new0 (Drive, 1);
	v->name = g_strdup (name);
	describe (v, raw);
	v->removable = ioctl (fd, DKIOCREMOVABLE, &yes) == 0 && yes;
	v->hotplug = ioctl (fd, DKIOCHOTPLUGGABLE, &yes) == 0 && yes;
	v->ssd = ioctl (fd, DKIOCSOLIDSTATE, &yes) == 0 && yes;
	v->optical = ctl.dki_ctype == DKC_CDROM;
	v->readonly = v->optical;
#ifdef DKIOCREADONLY
	if (ioctl (fd, DKIOCREADONLY, &yes) == 0 && yes)
		v->readonly = TRUE;
#endif
	v->lbs = 512;
	if (ioctl (fd, DKIOCGMEDIAINFO, &info) == 0 && info.dki_lbsize >= 512) {
		v->media = TRUE;
		v->lbs = info.dki_lbsize;
		v->size = info.dki_capacity * info.dki_lbsize;
	}
	g_ptr_array_add (w->drives, v);

	Disk disk = { .fd = fd, .lbs = v->lbs, .size = v->size };
	v->table = table_read (&disk);

	d = g_new0 (Dev, 1);
	d->id = g_strdup (name);
	d->node = g_strconcat (name, "p0", NULL);
	d->drive = v;
	d->size = v->size;
	d->rdev = rdev_of (d->node);
	d->fs = fsid_read (fd, 0, v->table->type == NULL ? v->size : 0);
	g_ptr_array_add (w->devs, d);

	for (guint i = 0; i < v->table->parts->len; i++) {
		Part *p = v->table->parts->pdata[i];

		d = g_new0 (Dev, 1);
		d->drive = v;
		d->part = g_new (Part, 1);
		*d->part = *p;
		d->part->name = g_strdup (p->name);
		d->part->uuid = g_strdup (p->uuid);
		d->node = part_node (v, p);
		d->id = d->node != NULL ? g_strdup (d->node) : g_strdup_printf ("%spart%u", name, p->number);
		d->offset = p->offset;
		d->size = p->size;
		d->rdev = d->node != NULL ? rdev_of (d->node) : 0;
		d->fs = fsid_read (fd, p->offset, p->container ? 0 : p->size);
		g_ptr_array_add (w->devs, d);
	}
 out:
	if (fd >= 0)
		close (fd);
	g_free (raw);
}

static gint
by_name (gconstpointer a, gconstpointer b)
{
	return strcmp (*(char *const *) a, *(char *const *) b);
}

/* Names of whole disks, cXtYdZ */
static GPtrArray *
list_disks (void)
{
	GPtrArray *names = g_ptr_array_new_with_free_func (g_free);
	GDir *dir = g_dir_open ("/dev/rdsk", 0, NULL);
	const char *f;

	while (dir != NULL && (f = g_dir_read_name (dir)) != NULL)
		if (*f == 'c' && g_str_has_suffix (f, "p0"))
			g_ptr_array_add (names, g_strndup (f, strlen (f) - 2));
	if (dir != NULL)
		g_dir_close (dir);
	g_ptr_array_sort (names, by_name);
	return names;
}

/* ---- finding ---- */

Dev *
world_find (World *w, const char *id)
{
	for (guint i = 0; i < w->devs->len; i++)
		if (strcmp (((Dev *) w->devs->pdata[i])->id, id) == 0)
			return w->devs->pdata[i];
	return NULL;
}

Pool *
world_find_pool (World *w, guint64 guid)
{
	for (guint i = 0; i < w->pools->len; i++)
		if (guid != 0 && ((Pool *) w->pools->pdata[i])->guid == guid)
			return w->pools->pdata[i];
	return NULL;
}

static gboolean
is_solaris (Part *p)
{
	return strcmp (p->type, "0xbf") == 0 || strcmp (p->type, "0x82") == 0;
}

Dev *
world_find_special (World *w, const char *special)
{
	const char *s = strrchr (special, '/');
	Dev *whole = NULL, *ret = NULL;
	char *base, *rest = NULL, kind = '\0';
	int n = 0;

	if (!g_str_has_prefix (special, "/dev/dsk/") && !g_str_has_prefix (special, "/dev/rdsk/"))
		return NULL;
	base = g_strdup (s + 1);
	/* cXtYdZ, then s or p and a number, then :1 or :c */
	for (char *c = base + strlen (base) - 1; c > base; c--)
		if (*c == 'd')
			break;
		else if (*c == 's' || *c == 'p') {
			kind = *c;
			n = strtol (c + 1, &rest, 10);
			*c = '\0';
			break;
		}
	whole = world_find (w, base);
	if (whole == NULL || whole->drive == NULL)
		goto out;
	if (whole->drive->table->type == NULL) {
		ret = whole;
		goto out;
	}
	for (guint i = 0, fat = 0; ret == NULL && i < w->devs->len; i++) {
		Dev *d = w->devs->pdata[i];

		if (d->drive != whole->drive || d->part == NULL)
			continue;
		if (*whole->drive->table->type == 'g') {
			if (kind == 's' && (int) d->part->number == n + 1)
				ret = d;
		} else if (kind == 's') {
			if (is_solaris (d->part))
				ret = d;
		} else if (kind == 'p' && n > 0) {
			if ((int) d->part->number == n)
				ret = d;
		}
		if (ret == NULL && kind == 'p' && n == 0 && rest != NULL && *rest == ':' && strcmp (d->fs->type, "vfat") == 0) {
			int want = g_ascii_isdigit (rest[1]) ? atoi (rest + 1) : rest[1] - 'c' + 1;

			if ((int) ++fat == want)
				ret = d;
		}
	}
	if (ret == NULL)
		ret = whole;
 out:
	g_free (base);
	return ret;
}

/* ---- pools ---- */

typedef struct {
	World *w;
	libzfs_handle_t *zfs;
} Walk;

static const char *
level_name (const char *type, guint64 parity)
{
	if (strcmp (type, VDEV_TYPE_MIRROR) == 0)
		return "raid1";
	if (g_str_has_prefix (type, VDEV_TYPE_RAIDZ))
		return parity == 1 ? "raid5" : parity == 2 ? "raid6" : "raid7";
	return "raid0";
}

static void
add_leaves (Pool *p, nvlist_t *nv, gboolean spare)
{
	nvlist_t **kids;
	uint_t n;
	char *s;

	if (nvlist_lookup_nvlist_array (nv, ZPOOL_CONFIG_CHILDREN, &kids, &n) == 0) {
		for (uint_t i = 0; i < n; i++)
			add_leaves (p, kids[i], spare);
		return;
	}
	if (nvlist_lookup_string (nv, ZPOOL_CONFIG_PATH, &s) == 0) {
		Leaf *l = g_new0 (Leaf, 1);
		uint64_t *v, guid = 0;

		l->path = g_strdup (s);
		l->spare = spare;
		(void) nvlist_lookup_uint64 (nv, ZPOOL_CONFIG_GUID, &guid);
		l->guid = guid;
		l->state = spare ? "spare" : "in_sync";
		if (nvlist_lookup_uint64_array (nv, ZPOOL_CONFIG_VDEV_STATS, &v, &n) == 0) {
			vdev_stat_t *vs = (vdev_stat_t *) v;

			l->errors = vs->vs_read_errors + vs->vs_write_errors + vs->vs_checksum_errors;
			if (vs->vs_state < VDEV_STATE_DEGRADED)
				l->state = "faulty";
		}
		l->slot = spare ? -1 : (int) p->devices;
		if (!spare) {
			p->devices++;
			p->degraded += strcmp (l->state, "faulty") == 0;
		}
		g_ptr_array_add (p->leaves, l);
	}
}

static int
add_pool (zpool_handle_t *zhp, void *data)
{
	Walk *walk = data;
	Pool *p = g_new0 (Pool, 1);
	nvlist_t *config, *tree, **kids;
	uint64_t guid = 0, *v;
	uint_t n;
	Dev *d;

	p->name = g_strdup (zpool_get_name (zhp));
	p->imported = TRUE;
	p->action = "idle";
	p->leaves = g_ptr_array_new_with_free_func (leaf_free);
	config = zpool_get_config (zhp, NULL);
	if (config != NULL && nvlist_lookup_uint64 (config, ZPOOL_CONFIG_POOL_GUID, &guid) == 0)
		p->guid = guid;
	if (config != NULL && nvlist_lookup_nvlist (config, ZPOOL_CONFIG_VDEV_TREE, &tree) == 0) {
		if (nvlist_lookup_nvlist_array (tree, ZPOOL_CONFIG_CHILDREN, &kids, &n) == 0 && n > 0) {
			uint64_t parity = 0;
			char *type = "";

			(void) nvlist_lookup_string (kids[0], ZPOOL_CONFIG_TYPE, &type);
			(void) nvlist_lookup_uint64 (kids[0], ZPOOL_CONFIG_NPARITY, &parity);
			p->level = g_strdup (level_name (type, parity));
		}
		add_leaves (p, tree, FALSE);
		if (nvlist_lookup_nvlist_array (tree, ZPOOL_CONFIG_SPARES, &kids, &n) == 0)
			for (uint_t i = 0; i < n; i++)
				add_leaves (p, kids[i], TRUE);
		if (nvlist_lookup_uint64_array (tree, ZPOOL_CONFIG_VDEV_STATS, &v, &n) == 0)
			p->size = ((vdev_stat_t *) v)->vs_space;
		if (nvlist_lookup_uint64_array (tree, ZPOOL_CONFIG_SCAN_STATS, &v, &n) == 0) {
			pool_scan_stat_t *ps = (pool_scan_stat_t *) v;

			if (ps->pss_state == DSS_SCANNING) {
				gint64 secs = g_get_real_time () / G_USEC_PER_SEC - ps->pss_pass_start;

				p->action = ps->pss_func == POOL_SCAN_RESILVER ? "resync" : "check";
				p->done = ps->pss_to_examine > 0 ? CLAMP ((double) ps->pss_examined / ps->pss_to_examine, 0, 1) : 0;
				p->rate = secs > 0 ? ps->pss_pass_exam / secs : 0;
			}
		}
	}
	if (p->level == NULL)
		p->level = g_strdup ("raid0");
	zpool_close (zhp);
	if (p->guid == 0) {
		pool_free (p);
		return 0;
	}
	g_ptr_array_add (walk->w->pools, p);

	/* Its file systems, as one */
	d = g_new0 (Dev, 1);
	d->id = g_strconcat ("zpool_", p->name, NULL);
	d->pool = p;
	d->size = p->size;
	d->fs = g_new0 (FsId, 1);
	d->fs->usage = "filesystem";
	d->fs->type = "zfs";
	d->fs->version = g_strdup ("");
	d->fs->label = g_strdup (p->name);
	d->fs->uuid = g_strdup_printf ("%" G_GUINT64_FORMAT, p->guid);
	g_ptr_array_add (walk->w->devs, d);
	return 0;
}

/* Pools that are not imported, from what is written on their disks */
static void
add_other_pools (World *w)
{
	for (guint i = 0; i < w->devs->len; i++) {
		Dev *d = w->devs->pdata[i];
		Leaf *l;
		Pool *p;

		if (d->fs->pool == 0 || d->pool != NULL)
			continue;
		p = world_find_pool (w, d->fs->pool);
		if (p != NULL && p->imported) {
			/* Its disk has been taken out of the pool since, unless the pool names it */
			for (guint j = 0; j < p->leaves->len; j++)
				if (((Leaf *) p->leaves->pdata[j])->guid == d->fs->vdev)
					d->member_of = p->guid;
			continue;
		}
		if (p == NULL) {
			gboolean raidz = d->fs->level != NULL && g_str_has_prefix (d->fs->level, "raidz");

			p = g_new0 (Pool, 1);
			p->name = g_strdup (d->fs->label);
			p->guid = d->fs->pool;
			p->action = "idle";
			p->level = g_strdup (level_name (d->fs->level != NULL ? d->fs->level : "", raidz ? atoi (d->fs->level + 5) : 0));
			p->devices = MAX (d->fs->pool_devices, 1) * MAX (d->fs->pool_vdevs, 1);
			p->leaves = g_ptr_array_new_with_free_func (leaf_free);
			g_ptr_array_add (w->pools, p);
		}
		d->member_of = p->guid;
		l = g_new0 (Leaf, 1);
		l->path = g_strconcat ("/dev/dsk/", d->node != NULL ? d->node : d->id, NULL);
		l->state = "in_sync";
		l->guid = d->fs->vdev;
		l->slot = p->leaves->len;
		p->size += d->size;
		g_ptr_array_add (p->leaves, l);
	}
}

/* ---- mounted file systems ---- */

static void
add_mount (Dev *d, const char *where)
{
	guint n = d->mounts != NULL ? g_strv_length (d->mounts) : 0;

	d->mounts = g_renew (char *, d->mounts, n + 2);
	d->mounts[n] = g_strdup (where);
	d->mounts[n + 1] = NULL;
}

static void
add_mounts (World *w)
{
	FILE *f = fopen (MNTTAB, "r");
	struct mnttab m;

	while (f != NULL && getmntent (f, &m) == 0) {
		Dev *d = NULL;

		if (m.mnt_special == NULL || m.mnt_mountp == NULL || m.mnt_fstype == NULL)
			continue;
		if (strcmp (m.mnt_fstype, "zfs") == 0) {
			gsize n = strcspn (m.mnt_special, "/");
			char *pool = g_strndup (m.mnt_special, n), *id = g_strconcat ("zpool_", pool, NULL);

			/* The pool's own one, and the running system */
			if (m.mnt_special[n] == '\0' || strcmp (m.mnt_mountp, "/") == 0)
				d = world_find (w, id);
			g_free (id);
			g_free (pool);
		} else {
			d = world_find_special (w, m.mnt_special);
		}
		if (d != NULL)
			add_mount (d, m.mnt_mountp);
	}
	if (f != NULL)
		fclose (f);
	for (guint i = 0; i < w->devs->len; i++) {
		Dev *d = w->devs->pdata[i];

		if (d->mounts == NULL)
			d->mounts = g_new0 (char *, 1);
	}
}

/* ---- all of it ---- */

World *
world_new (void)
{
	World *w = g_new0 (World, 1);
	GPtrArray *names = list_disks ();
	Walk walk = { w, libzfs_init () };

	w->drives = g_ptr_array_new_with_free_func (drive_free);
	w->devs = g_ptr_array_new_with_free_func (dev_free);
	w->pools = g_ptr_array_new_with_free_func (pool_free);
	for (guint i = 0; i < names->len; i++)
		add_disk (w, names->pdata[i]);
	g_ptr_array_unref (names);
	if (walk.zfs != NULL) {
		(void) zpool_iter (walk.zfs, add_pool, &walk);
		libzfs_fini (walk.zfs);
	}
	/* The pool's own list says which disks are in use, even without a readable label */
	for (guint i = 0; i < w->pools->len; i++) {
		Pool *p = w->pools->pdata[i];

		for (guint j = 0; j < p->leaves->len; j++) {
			Dev *d = world_find_special (w, ((Leaf *) p->leaves->pdata[j])->path);

			if (d != NULL)
				d->member_of = p->guid;
		}
	}
	add_other_pools (w);
	add_mounts (w);
	return w;
}

void
world_free (World *w)
{
	if (w == NULL)
		return;
	g_ptr_array_unref (w->devs);
	g_ptr_array_unref (w->pools);
	g_ptr_array_unref (w->drives);
	g_free (w);
}

char *
world_fingerprint (World *w)
{
	static const char *const files[] = { MNTTAB, "/dev/rdsk", "/etc/zfs/zpool.cache" };
	GString *s = g_string_new (NULL);
	struct stat st;

	for (guint i = 0; i < G_N_ELEMENTS (files); i++)
		if (stat (files[i], &st) == 0)
			g_string_append_printf (s, "%ld.%ld ", (long) st.st_mtim.tv_sec, (long) st.st_mtim.tv_nsec);
	for (guint i = 0; i < w->drives->len; i++) {
		Drive *v = w->drives->pdata[i];
		struct dk_minfo info;
		char *raw;
		int fd;

		if (!v->removable)
			continue;
		raw = g_strdup_printf ("/dev/rdsk/%sp0", v->name);
		fd = open (raw, O_RDONLY | O_NDELAY | O_CLOEXEC);
		g_string_append_printf (s, "%s:%" G_GUINT64_FORMAT " ", v->name,
		    fd >= 0 && ioctl (fd, DKIOCGMEDIAINFO, &info) == 0 ? (guint64) info.dki_capacity : 0);
		if (fd >= 0)
			close (fd);
		g_free (raw);
	}
	return g_string_free (s, FALSE);
}
