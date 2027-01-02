/* SPDX-License-Identifier: CDDL-1.0
 * Copyright 2026 Abdon Morales
 *
 * The disk service of OpenSun OS. It speaks the D-Bus interface of udisks 2,
 * which Linux desktops use, so that Disks and the file manager work with it,
 * and does what they ask for with illumos's own means. ZFS pools take the
 * place of RAID arrays: "raid0" is a pool without redundancy, "raid1" a
 * mirror, "raid5" to "raid7" are raidz1 to raidz3.
 *
 * It runs as root. Everything that changes something asks polkit first.
 */
#include <sys/types.h>
#include <sys/dkio.h>
#include <sys/stat.h>
#include <errno.h>
#include <fcntl.h>
#include <libsysevent.h>
#include <pwd.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <stropts.h>
#include <sys/sysevent/dev.h>
#include <sys/sysevent/eventdefs.h>
#include <unistd.h>
#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <polkit/polkit.h>
#include <udisks/udisks.h>
#include "probe.h"

#define ROOT "/org/freedesktop/UDisks2"
#define MEDIA "/media"
/* In two pieces, since SunPort turns whole paths of this kind into ours */
#define SBIN "/" "usr/sbin/"
#define SYSTEM_PATH "/" "usr/sbin:/" "usr/bin:/sbin"
#define MIB (1024 * 1024)
#define GPT_FAT "ebd0a0a2-b9e5-4433-87c0-68b6b72699c7"
#define GPT_ZFS "6a898cc3-1dd2-11b2-99a6-080020736631"

static GDBusObjectManagerServer *manager;
static GDBusConnection *bus;
static PolkitAuthority *authority;

/* Held while the disks are looked at or changed. WORLD is only replaced under it. */
static GMutex lock;
static World *world;
static GHashTable *objects;		/* object path to UDisksObjectSkeleton */
static GHashTable *mounted_by;		/* mount point to uid */
static GCond wake;
static gboolean look_again;

static void refresh (void);

/* Sets ERROR, which every function here that can fail has, and is FALSE */
#define FAIL(...) fail_with (error, __VA_ARGS__)

static gboolean G_GNUC_PRINTF (3, 4)
fail_with (GError **error, int code, const char *text, ...)
{
	va_list ap;

	va_start (ap, text);
	if (error != NULL)
		*error = g_error_new_valist (UDISKS_ERROR, code, text, ap);
	va_end (ap);
	return FALSE;
}

/* ---- running the system's own programs ---- */

static gboolean
run (GError **error, const char *input, const char *program, ...)
{
	GPtrArray *argv = g_ptr_array_new ();
	GSubprocessLauncher *l = g_subprocess_launcher_new (G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
	static const char *const env[] = { "PATH=" SYSTEM_PATH, "LC_ALL=C", NULL };
	GSubprocess *p;
	char *out = NULL, *err = NULL;
	gboolean ok = FALSE;
	va_list ap;

	va_start (ap, program);
	for (const char *a = program; a != NULL; a = va_arg (ap, const char *))
		g_ptr_array_add (argv, (char *) a);
	va_end (ap);
	g_ptr_array_add (argv, NULL);
	g_subprocess_launcher_set_environ (l, (char **) env);
	p = g_subprocess_launcher_spawnv (l, (const char *const *) argv->pdata, error);
	if (p != NULL && g_subprocess_communicate_utf8 (p, input != NULL ? input : "", NULL, &out, &err, error)) {
		ok = g_subprocess_get_if_exited (p) && g_subprocess_get_exit_status (p) == 0;
		if (!ok) {
			const char *what = err != NULL && *g_strstrip (err) != '\0' ? err : out != NULL ? g_strstrip (out) : "";

			FAIL (UDISKS_ERROR_FAILED, "%s: %s", program, *what != '\0' ? what : "failed");
		}
	}
	g_clear_object (&p);
	g_object_unref (l);
	g_ptr_array_unref (argv);
	g_free (out);
	g_free (err);
	return ok;
}

/* ---- what the objects show ---- */

static char *
block_path (Dev *d)
{
	GString *s = g_string_new (ROOT "/block_devices/");

	for (const char *c = d->id; *c != '\0'; c++)
		if (g_ascii_isalnum (*c) || *c == '_')
			g_string_append_c (s, *c);
		else
			g_string_append_printf (s, "_%02x", (guchar) *c);
	return g_string_free (s, FALSE);
}

static char *
drive_path (Drive *v)
{
	/* With the serial number, so that another disk in the same place is another object */
	char *s = g_strconcat (v->name, "_", v->serial != NULL ? v->serial : "", NULL), *ret;

	g_strcanon (s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789", '_');
	ret = g_strconcat (ROOT "/drives/", s, NULL);
	g_free (s);
	return ret;
}

static char *
pool_path (guint64 guid)
{
	return guid != 0 ? g_strdup_printf (ROOT "/mdraid/%" G_GINT64_MODIFIER "x", guid) : g_strdup ("/");
}

static gboolean
is_running_system (World *w, Pool *p)
{
	char *id = g_strconcat ("zpool_", p->name, NULL);
	Dev *d = world_find (w, id);

	g_free (id);
	return d != NULL && d->mounts != NULL && g_strv_contains ((const char *const *) d->mounts, "/");
}

/* Has the running system any of its disks here? */
static gboolean
has_running_system (World *w, Drive *v)
{
	for (guint i = 0; i < w->devs->len; i++) {
		Dev *d = w->devs->pdata[i];
		Pool *p = d->drive == v ? world_find_pool (w, d->member_of) : NULL;

		if (p != NULL && p->imported && is_running_system (w, p))
			return TRUE;
	}
	return FALSE;
}

/* Does the running system start from this partition? Nothing has it open, so nothing else would protect it. */
static gboolean
starts_system (World *w, Dev *d)
{
	static const char *const types[] = {
		"c12a7328-f81f-11d2-ba4b-00a0c93ec93b",		/* EFI System */
		"21686148-6449-6e6f-744e-656564454649",		/* BIOS boot */
		"6a82cb45-1dd2-11b2-99a6-080020736631",		/* Solaris boot */
		"6a945a3b-1dd2-11b2-99a6-080020736631",		/* Solaris reserved */
	};

	for (guint i = 0; d->part != NULL && i < G_N_ELEMENTS (types); i++)
		if (g_ascii_strcasecmp (d->part->type, types[i]) == 0)
			return has_running_system (w, d->drive);
	return FALSE;
}

/* Partitions that are there for the machine, not for people's files */
static gboolean
is_for_machine (Dev *d)
{
	static const char *const types[] = {
		"c12a7328-f81f-11d2-ba4b-00a0c93ec93b", "21686148-6449-6e6f-744e-656564454649",
		"6a82cb45-1dd2-11b2-99a6-080020736631", "6a945a3b-1dd2-11b2-99a6-080020736631",
		"e3c9e316-0b5c-4db8-817d-f92df00215ae",		/* Microsoft reserved */
		"de94bba4-06d1-4d40-a16a-bfd50179d6ac",		/* Windows recovery */
		"0xef",
	};

	for (guint i = 0; d->part != NULL && i < G_N_ELEMENTS (types); i++)
		if (g_ascii_strcasecmp (d->part->type, types[i]) == 0)
			return TRUE;
	return FALSE;
}

/* Only what people plug in is not part of the system. The kernel's
 * "hotpluggable" says nothing here: disks in the machine have it too. */
static gboolean
is_external (Drive *v)
{
	return v->removable || strcmp (v->bus, "usb") == 0 || strcmp (v->bus, "ieee1394") == 0;
}

static gboolean
is_system (World *w, Dev *d)
{
	return d->pool != NULL || !is_external (d->drive) || has_running_system (w, d->drive);
}

static Dev *
whole_of (World *w, Dev *d)
{
	return d->drive != NULL ? world_find (w, d->drive->name) : d;
}

static const char *
str (const char *s)
{
	return s != NULL ? s : "";
}

static void
show_drive (UDisksDrive *i, Drive *v)
{
	const char *const none[] = { NULL }, *const disc[] = { "optical_cd", "optical_dvd", NULL };
	char *id = g_strconcat (str (v->vendor), *str (v->vendor) ? "-" : "", *str (v->model) ? v->model : v->name,
	    *str (v->serial) ? "-" : "", str (v->serial), NULL);

	udisks_drive_set_vendor (i, str (v->vendor));
	udisks_drive_set_model (i, *str (v->model) ? v->model : v->name);
	udisks_drive_set_revision (i, str (v->revision));
	udisks_drive_set_serial (i, str (v->serial));
	udisks_drive_set_wwn (i, "");
	udisks_drive_set_id (i, id);
	udisks_drive_set_size (i, v->size);
	udisks_drive_set_removable (i, is_external (v));
	udisks_drive_set_media_removable (i, v->removable);
	udisks_drive_set_media_available (i, v->media);
	udisks_drive_set_media_change_detected (i, TRUE);
	udisks_drive_set_ejectable (i, v->removable);
	udisks_drive_set_optical (i, v->optical && v->media);
	udisks_drive_set_media_compatibility (i, v->optical ? disc : none);
	udisks_drive_set_media (i, v->optical && v->media ? "optical_cd" : "");
	udisks_drive_set_rotation_rate (i, v->ssd || strcmp (v->bus, "nvme") == 0 || strcmp (v->bus, "virtio") == 0 ? 0 : -1);
	/* udisks leaves other buses out */
	udisks_drive_set_connection_bus (i, strcmp (v->bus, "usb") == 0 ? "usb" : "");
	udisks_drive_set_seat (i, "seat0");
	udisks_drive_set_sort_key (i, v->name);
	udisks_drive_set_can_power_off (i, FALSE);
	g_free (id);
}

static void
show_block (UDisksBlock *i, World *w, Dev *d)
{
	const char *const none[] = { NULL };
	char *file = d->pool != NULL ? g_strdup (d->pool->name) :
	    g_strconcat ("/dev/dsk/", d->node != NULL ? d->node : d->id, NULL);
	char *nice = d->pool == NULL && d->part == NULL ? g_strconcat ("/dev/dsk/", d->drive->name, NULL) : g_strdup (file);
	char *drive = d->drive != NULL ? drive_path (d->drive) : g_strdup ("/");
	char *member = pool_path (d->member_of), *raid = pool_path (d->pool != NULL ? d->pool->guid : 0);
	gboolean system = is_system (w, d);

	udisks_block_set_device (i, file);
	udisks_block_set_preferred_device (i, nice);
	udisks_block_set_symlinks (i, none);
	udisks_block_set_device_number (i, d->rdev);
	udisks_block_set_id (i, d->pool != NULL ? "" : d->id);
	udisks_block_set_size (i, d->size);
	udisks_block_set_read_only (i, d->drive != NULL && d->drive->readonly);
	udisks_block_set_drive (i, drive);
	udisks_block_set_mdraid (i, raid);
	udisks_block_set_mdraid_member (i, member);
	udisks_block_set_crypto_backing_device (i, "/");
	udisks_block_set_id_usage (i, d->fs->usage);
	udisks_block_set_id_type (i, d->fs->type);
	udisks_block_set_id_version (i, d->fs->version);
	udisks_block_set_id_label (i, d->fs->label);
	udisks_block_set_id_uuid (i, d->fs->uuid);
	udisks_block_set_configuration (i, g_variant_new ("a(sa{sv})", NULL));
	udisks_block_set_hint_partitionable (i, d->part == NULL && d->pool == NULL && !(d->drive != NULL && d->drive->optical));
	udisks_block_set_hint_system (i, system);
	udisks_block_set_hint_auto (i, !system);
	udisks_block_set_hint_ignore (i, is_for_machine (d));
	udisks_block_set_hint_name (i, "");
	udisks_block_set_hint_icon_name (i, "");
	udisks_block_set_hint_symbolic_icon_name (i, "");
	udisks_block_set_userspace_mount_options (i, none);
	g_free (file);
	g_free (nice);
	g_free (drive);
	g_free (member);
	g_free (raid);
}

static void
show_pool (UDisksMDRaid *i, World *w, Pool *p)
{
	GVariantBuilder b;
	char *id = g_strdup_printf ("%" G_GINT64_MODIFIER "x", p->guid);

	udisks_mdraid_set_uuid (i, id);
	udisks_mdraid_set_name (i, p->name);
	udisks_mdraid_set_level (i, p->level);
	udisks_mdraid_set_num_devices (i, p->devices);
	udisks_mdraid_set_size (i, p->size);
	udisks_mdraid_set_sync_action (i, p->action);
	udisks_mdraid_set_sync_completed (i, p->done);
	udisks_mdraid_set_sync_rate (i, p->rate);
	udisks_mdraid_set_sync_remaining_time (i, 0);
	udisks_mdraid_set_degraded (i, p->degraded);
	udisks_mdraid_set_bitmap_location (i, "");
	udisks_mdraid_set_chunk_size (i, 0);
	udisks_mdraid_set_child_configuration (i, g_variant_new ("a(sa{sv})", NULL));
	udisks_mdraid_set_running (i, p->imported);
	g_variant_builder_init (&b, G_VARIANT_TYPE ("a(oiasta{sv})"));
	for (guint n = 0; n < p->leaves->len; n++) {
		Leaf *l = p->leaves->pdata[n];
		const char *const state[] = { l->state, NULL };
		Dev *d = world_find_special (w, l->path);
		char *path;

		if (d == NULL)
			continue;
		path = block_path (d);
		g_variant_builder_add (&b, "(oi^ast@a{sv})", path, l->slot, state, l->errors, g_variant_new ("a{sv}", NULL));
		g_free (path);
	}
	udisks_mdraid_set_active_devices (i, g_variant_builder_end (&b));
	g_free (id);
}

static void connect_block (UDisksBlock *);
static void connect_drive (UDisksDrive *);
static void connect_filesystem (UDisksFilesystem *);
static void connect_partition (UDisksPartition *);
static void connect_table (UDisksPartitionTable *);
static void connect_mdraid (UDisksMDRaid *);

static void
in_thread (gpointer i)
{
	g_dbus_interface_skeleton_set_flags (G_DBUS_INTERFACE_SKELETON (i), G_DBUS_INTERFACE_SKELETON_FLAGS_HANDLE_METHOD_INVOCATIONS_IN_THREAD);
}

/* The interface NAME of object O, made if WANTED and removed if not */
#define IFACE(name, o, wanted) ({ \
	gpointer _i = udisks_object_get_##name (UDISKS_OBJECT (o)); \
	if (_i == NULL && (wanted)) { \
		_i = udisks_##name##_skeleton_new (); \
		in_thread (_i); \
		connect_##name (_i); \
		fresh = g_slist_prepend (fresh, g_object_ref (_i)); \
	} else if (_i != NULL && !(wanted)) { \
		udisks_object_skeleton_set_##name (o, NULL); \
		g_clear_object (&_i); \
	} \
	_i; })
#define DONE(name, o, i) G_STMT_START { \
	if (i != NULL) { \
		if (g_slist_find (fresh, i) != NULL) \
			udisks_object_skeleton_set_##name (o, (gpointer) i); \
		g_dbus_interface_skeleton_flush (G_DBUS_INTERFACE_SKELETON (i)); \
		g_object_unref (i); \
	} } G_STMT_END
#define connect_partition_table connect_table

static void
show_dev (UDisksObjectSkeleton *o, World *w, Dev *d)
{
	GSList *fresh = NULL;
	gboolean has_table = d->drive != NULL && d->part == NULL && d->drive->table->type != NULL;
	gboolean has_fs = strcmp (d->fs->usage, "filesystem") == 0;
	UDisksBlock *b = IFACE (block, o, TRUE);
	UDisksPartition *p = IFACE (partition, o, d->part != NULL);
	UDisksPartitionTable *t = IFACE (partition_table, o, has_table);
	UDisksFilesystem *f = IFACE (filesystem, o, has_fs);
	Dev *whole = whole_of (w, d);

	show_block (b, w, d);
	if (p != NULL) {
		char *path = block_path (whole);

		udisks_partition_set_number (p, d->part->number);
		udisks_partition_set_type_ (p, d->part->type);
		udisks_partition_set_flags (p, d->part->flags);
		udisks_partition_set_offset (p, d->part->offset);
		udisks_partition_set_size (p, d->part->size);
		udisks_partition_set_name (p, d->part->name);
		udisks_partition_set_uuid (p, d->part->uuid);
		udisks_partition_set_table (p, path);
		udisks_partition_set_is_container (p, d->part->container);
		udisks_partition_set_is_contained (p, d->part->contained);
		g_free (path);
	}
	if (t != NULL) {
		GPtrArray *list = g_ptr_array_new_with_free_func (g_free);

		for (guint i = 0; i < w->devs->len; i++) {
			Dev *q = w->devs->pdata[i];

			if (q->drive == d->drive && q->part != NULL)
				g_ptr_array_add (list, block_path (q));
		}
		g_ptr_array_add (list, NULL);
		udisks_partition_table_set_type_ (t, d->drive->table->type);
		udisks_partition_table_set_partitions (t, (const char *const *) list->pdata);
		g_ptr_array_unref (list);
	}
	if (f != NULL) {
		udisks_filesystem_set_mount_points (f, (const char *const *) d->mounts);
		udisks_filesystem_set_size (f, 0);
	}
	DONE (block, o, b);
	DONE (partition, o, p);
	DONE (partition_table, o, t);
	DONE (filesystem, o, f);
	g_slist_free_full (fresh, g_object_unref);
}

static UDisksObjectSkeleton *
object_for (GHashTable *keep, char *path)
{
	UDisksObjectSkeleton *o = g_hash_table_lookup (objects, path);

	g_hash_table_add (keep, g_strdup (path));
	if (o != NULL) {
		g_free (path);
		return o;
	}
	o = udisks_object_skeleton_new (path);
	g_hash_table_insert (objects, path, o);
	return o;
}

static void
export (UDisksObjectSkeleton *o)
{
	if (!g_dbus_object_manager_server_is_exported (manager, G_DBUS_OBJECT_SKELETON (o)))
		g_dbus_object_manager_server_export (manager, G_DBUS_OBJECT_SKELETON (o));
}

/* Looks at everything and tells the clients. With the lock held. */
static void
refresh (void)
{
	World *w = world_new ();
	GHashTable *keep = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
	GHashTableIter iter;
	gpointer key;

	for (guint i = 0; i < w->drives->len; i++) {
		UDisksObjectSkeleton *o = object_for (keep, drive_path (w->drives->pdata[i]));
		GSList *fresh = NULL;
		UDisksDrive *v = IFACE (drive, o, TRUE);

		show_drive (v, w->drives->pdata[i]);
		DONE (drive, o, v);
		g_slist_free_full (fresh, g_object_unref);
		export (o);
	}
	for (guint i = 0; i < w->pools->len; i++) {
		Pool *p = w->pools->pdata[i];
		UDisksObjectSkeleton *o = object_for (keep, pool_path (p->guid));
		GSList *fresh = NULL;
		UDisksMDRaid *m = IFACE (mdraid, o, TRUE);

		show_pool (m, w, p);
		DONE (mdraid, o, m);
		g_slist_free_full (fresh, g_object_unref);
		export (o);
	}
	for (guint i = 0; i < w->devs->len; i++) {
		UDisksObjectSkeleton *o = object_for (keep, block_path (w->devs->pdata[i]));

		show_dev (o, w, w->devs->pdata[i]);
		export (o);
	}
	g_hash_table_iter_init (&iter, objects);
	while (g_hash_table_iter_next (&iter, &key, NULL))
		if (!g_hash_table_contains (keep, key)) {
			g_dbus_object_manager_server_unexport (manager, key);
			g_hash_table_iter_remove (&iter);
		}
	g_hash_table_unref (keep);
	world_free (world);
	world = w;
}

/* ---- who may do what ---- */

static uid_t
caller_uid (GDBusMethodInvocation *inv)
{
	GVariant *r = g_dbus_connection_call_sync (bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
	    "GetConnectionUnixUser", g_variant_new ("(s)", g_dbus_method_invocation_get_sender (inv)), G_VARIANT_TYPE ("(u)"), 0, -1, NULL, NULL);
	guint32 uid = (guint32) -1;

	if (r != NULL) {
		g_variant_get (r, "(u)", &uid);
		g_variant_unref (r);
	}
	return uid;
}

static gboolean
flag (GVariant *options, const char *name)
{
	gboolean v = FALSE;

	return options != NULL && g_variant_lookup (options, name, "b", &v) && v;
}

static gboolean
allowed (GDBusMethodInvocation *inv, const char *action, const char *suffix, GVariant *options, const char *what, GError **error)
{
	PolkitSubject *subject = polkit_system_bus_name_new (g_dbus_method_invocation_get_sender (inv));
	PolkitDetails *details = polkit_details_new ();
	char *id = g_strconcat ("org.freedesktop.udisks2.", action, suffix, NULL);
	PolkitAuthorizationResult *r;
	gboolean ok = FALSE;

	/* The descriptions of the actions name it */
	polkit_details_insert (details, "drive", what);
	polkit_details_insert (details, "device", what);
	r = polkit_authority_check_authorization_sync (authority, subject, id, details,
	    flag (options, "auth.no_user_interaction") ? POLKIT_CHECK_AUTHORIZATION_FLAGS_NONE :
	    POLKIT_CHECK_AUTHORIZATION_FLAGS_ALLOW_USER_INTERACTION, NULL, error);
	if (r != NULL) {
		ok = polkit_authorization_result_get_is_authorized (r);
		if (!ok)
			g_set_error_literal (error, UDISKS_ERROR, polkit_authorization_result_get_dismissed (r) ? UDISKS_ERROR_NOT_AUTHORIZED_DISMISSED :
			    polkit_authorization_result_get_is_challenge (r) ? UDISKS_ERROR_NOT_AUTHORIZED_CAN_OBTAIN : UDISKS_ERROR_NOT_AUTHORIZED,
			    "Not authorized to perform operation");
		g_object_unref (r);
	}
	g_free (id);
	g_object_unref (details);
	g_object_unref (subject);
	return ok;
}

/* ---- operations ---- */

typedef struct {
	GDBusMethodInvocation *inv;
	GVariant *options;
	Dev *d;			/* one of WORLD's, which stays while the lock is held */
	Pool *p;
	char *path;
	UDisksObjectSkeleton *job;
} Op;

/* Something that says two looks saw the same thing in the same place */
static char *
identity (Dev *d)
{
	return g_strdup_printf ("%s|%s|%" G_GUINT64_FORMAT "|%" G_GUINT64_FORMAT "|%s|%" G_GUINT64_FORMAT, d->id, d->drive != NULL ? str (d->drive->serial) : "",
	    d->offset, d->size, d->part != NULL ? d->part->uuid : "", d->pool != NULL ? d->pool->guid : 0);
}

static Dev *
dev_at (const char *path)
{
	for (guint i = 0; i < world->devs->len; i++) {
		char *p = block_path (world->devs->pdata[i]);
		gboolean same = strcmp (p, path) == 0;

		g_free (p);
		if (same)
			return world->devs->pdata[i];
	}
	return NULL;
}

static Pool *
pool_at (const char *path)
{
	for (guint i = 0; i < world->pools->len; i++) {
		char *p = pool_path (((Pool *) world->pools->pdata[i])->guid);
		gboolean same = strcmp (p, path) == 0;

		g_free (p);
		if (same)
			return world->pools->pdata[i];
	}
	return NULL;
}

static gboolean
gone (GError **error)
{
	return FAIL (UDISKS_ERROR_FAILED, "The device is no longer there, or it has changed");
}

static void
show_job (Op *op, const char *operation, uid_t uid)
{
	static gint next;
	char *path = g_strdup_printf (ROOT "/jobs/%d", g_atomic_int_add (&next, 1) + 1);
	const char *const on[] = { op->path, NULL };
	UDisksJob *j = udisks_job_skeleton_new ();

	op->job = udisks_object_skeleton_new (path);
	udisks_job_set_operation (j, operation);
	udisks_job_set_progress_valid (j, FALSE);
	udisks_job_set_objects (j, on);
	udisks_job_set_start_time (j, g_get_real_time ());
	udisks_job_set_started_by_uid (j, uid);
	udisks_job_set_cancelable (j, FALSE);
	udisks_object_skeleton_set_job (op->job, j);
	g_dbus_object_manager_server_export (manager, G_DBUS_OBJECT_SKELETON (op->job));
	g_object_unref (j);
	g_free (path);
}

/* Every operation begins with this: may the caller do ACTION to the object? Then the lock is held until op_end(). */
static gboolean
op_begin (Op *op, gpointer iface, GDBusMethodInvocation *inv, GVariant *options, const char *action, const char *job, GError **error)
{
	char *before = NULL, *what = NULL;
	gboolean system = TRUE, ok;

	(void) iface;
	memset (op, 0, sizeof *op);
	op->inv = inv;
	op->options = options;
	op->path = g_strdup (g_dbus_method_invocation_get_object_path (inv));

	g_mutex_lock (&lock);
	op->d = dev_at (op->path);
	op->p = pool_at (op->path);
	if (op->d == NULL)		/* a drive's operations are about its disk */
		for (guint i = 0; i < world->devs->len; i++) {
			Dev *d = world->devs->pdata[i];
			char *path = d->drive != NULL && d->part == NULL ? drive_path (d->drive) : NULL;

			if (g_strcmp0 (path, op->path) == 0)
				op->d = d;
			g_free (path);
		}
	if (op->d != NULL) {
		before = identity (op->d);
		system = is_system (world, op->d);
		what = op->d->pool != NULL ? g_strdup (op->d->pool->name) :
		    g_strstrip (g_strdup_printf ("%s %s", str (op->d->drive->vendor), *str (op->d->drive->model) ? op->d->drive->model : op->d->drive->name));
	} else if (op->p != NULL) {
		what = g_strdup (op->p->name);
	}
	g_mutex_unlock (&lock);

	if (what == NULL && strcmp (op->path, ROOT "/Manager") != 0)
		return gone (error);
	/* Without the lock: this can wait for a person to type a password */
	ok = strcmp (action, "manage-md-raid") == 0 || strcmp (action, "filesystem-unmount-others") == 0 ?
	    allowed (inv, action, NULL, options, str (what), error) : allowed (inv, action, system ? "-system" : NULL, options, str (what), error);
	g_free (what);
	if (!ok) {
		g_free (before);
		return FALSE;
	}

	if (job != NULL)
		show_job (op, job, caller_uid (inv));
	g_mutex_lock (&lock);
	refresh ();
	if (op->d != NULL) {
		char *now = NULL;
		char *id = g_strndup (before, strcspn (before, "|"));

		op->d = world_find (world, id);
		if (op->d != NULL)
			now = identity (op->d);
		ok = g_strcmp0 (now, before) == 0;
		g_free (id);
		g_free (now);
	}
	if (op->p != NULL) {
		op->p = pool_at (op->path);
		ok = ok && op->p != NULL;
	}
	g_free (before);
	if (!ok) {
		g_mutex_unlock (&lock);
		return gone (error);
	}
	return TRUE;
}

static void
op_free (Op *op)
{
	if (op->job != NULL) {
		g_dbus_object_manager_server_unexport (manager, g_dbus_object_get_object_path (G_DBUS_OBJECT (op->job)));
		g_object_unref (op->job);
	}
	g_free (op->path);
}

/* After op_begin() was successful: has everyone see what has changed */
static void
op_end (Op *op)
{
	refresh ();
	g_mutex_unlock (&lock);
	op_free (op);
}

static gboolean
sorry (GDBusMethodInvocation *inv, GError *error)
{
	if (error == NULL)
		error = g_error_new (UDISKS_ERROR, UDISKS_ERROR_FAILED, "Unknown error");
	if (error->domain == G_IO_ERROR || error->domain == G_SPAWN_ERROR) {
		error->domain = UDISKS_ERROR;
		error->code = UDISKS_ERROR_FAILED;
	}
	if (error->domain == TABLE_ERROR) {
		int code = error->code == TABLE_UNSUPPORTED ? UDISKS_ERROR_NOT_SUPPORTED : UDISKS_ERROR_FAILED;

		error->domain = UDISKS_ERROR;
		error->code = code;
	}
	g_dbus_method_invocation_take_error (inv, error);
	return TRUE;
}

#define BEGIN(action, job) \
	Op op; \
	GError *e = NULL, **error = &e; \
	gboolean ok = FALSE; \
	if (!op_begin (&op, i, inv, options, action, job, error)) { \
		op_free (&op); \
		return sorry (inv, e); \
	}
#define END(reply) \
	op_end (&op); \
	if (!ok) \
		return sorry (inv, e); \
	reply; \
	return TRUE

static gboolean
is_used_here (Dev *d)
{
	Pool *p = world_find_pool (world, d->member_of);

	return (d->mounts != NULL && d->mounts[0] != NULL) || (p != NULL && p->imported);
}

/* Is the device, a partition of it or the disk around it in use? */
static gboolean
check_free (Dev *d, GError **error)
{
	char *swap = NULL;
	gboolean busy = FALSE;

	if (d->pool != NULL)
		return FAIL (UDISKS_ERROR_NOT_SUPPORTED, "This can't be done to a pool");
	if (d->drive->readonly)
		return FAIL (UDISKS_ERROR_FAILED, "The disk is read-only");
	if (starts_system (world, d))
		return FAIL (UDISKS_ERROR_DEVICE_BUSY, "The running system starts from it");
	for (guint i = 0; i < world->devs->len; i++) {
		Dev *o = world->devs->pdata[i];

		if (o->drive != d->drive || !is_used_here (o))
			continue;
		if (o == d || d->part == NULL || o->part == NULL || (d->part->container && o->part->contained))
			busy = TRUE;
	}
	/* It fails when there is no swap, but it has to run */
	if (!busy) {
		char **lines;

		if (!g_spawn_command_line_sync (SBIN "swap -l", &swap, NULL, NULL, error))
			return FALSE;
		lines = g_strsplit (swap, "\n", -1);
		for (guint i = 0; lines[i] != NULL; i++) {
			char *name = g_strndup (lines[i], strcspn (lines[i], " \t"));
			Dev *o = world_find_special (world, name);

			if (o != NULL && (o == d || (o->drive == d->drive && d->part == NULL)))
				busy = TRUE;
			g_free (name);
		}
		g_strfreev (lines);
	}
	g_free (swap);
	return busy ? FAIL (UDISKS_ERROR_DEVICE_BUSY, "The device is in use") : TRUE;
}

/* A changed partition table can take a moment to show up as devices */
static void
settle (void)
{
	(void) run (NULL, NULL, SBIN "devfsadm", "-c", "disk", NULL);
}

static gboolean
change_table (Dev *d, gboolean (*change) (Disk *, gpointer, GError **), gpointer data, GError **error)
{
	Disk disk;
	gboolean ok;

	if (!disk_open (&disk, d->drive, TRUE, error))
		return FALSE;
	ok = change (&disk, data, error);
	disk_close (&disk);
	settle ();
	return ok;
}

/* Clears what names a file system at both ends of a device */
static gboolean
clear (Disk *disk, gpointer data, GError **error)
{
	Dev *d = data;
	gsize n = MIN (MIB, d->size) / disk->lbs * disk->lbs;
	guchar *z = g_malloc0 (n);
	gboolean ok;

	if (d->part == NULL) {
		ok = table_wipe (disk, error);
	} else {
		ok = pwrite (disk->fd, z, n, d->offset) == (gssize) n && pwrite (disk->fd, z, n, d->offset + d->size - n) == (gssize) n;
		if (!ok)
			FAIL (UDISKS_ERROR_FAILED, "Error writing to %s: %s", d->id, g_strerror (errno));
	}
	g_free (z);
	return ok;
}

/* mkfs leaves the serial number of a FAT at 0, and programs tell volumes
 * apart by it. FAT32 has a second copy of this block. */
static gboolean
number_fat (Disk *disk, gpointer data, GError **error)
{
	Dev *d = data;
	guchar *b = g_malloc0 (disk->lbs);
	guint32 id = g_random_int () | 1;
	gboolean ok = TRUE;

	for (guint64 block = 0, n = 0; ok && n < 2; n++) {
		guint64 at = d->offset + block * disk->lbs;
		guint x;

		ok = pread (disk->fd, b, disk->lbs, at) == (gssize) disk->lbs;
		x = memcmp (b + 82, "FAT32", 5) == 0 ? 64 : 36;
		if (!ok || b[510] != 0x55 || b[511] != 0xaa || b[x + 2] != 0x29)
			break;
		for (guint i = 0; i < 4; i++)
			b[x + 3 + i] = id >> (8 * i);
		ok = pwrite (disk->fd, b, disk->lbs, at) == (gssize) disk->lbs;
		block = b[50] | b[51] << 8;
		if (x != 64 || block == 0 || block > 32)
			break;
	}
	g_free (b);
	return ok || FAIL (UDISKS_ERROR_FAILED, "Error numbering %s: %s", d->id, g_strerror (errno));
}

static gboolean
make_table (Disk *disk, gpointer data, GError **error)
{
	return table_create (disk, data, error);
}

static gboolean
pool_name_ok (const char *s, GError **error)
{
	static const char *const taken[] = { "mirror", "raidz", "draid", "spare" };
	gsize n = strspn (s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.");
	gboolean ok = s[n] == '\0' && n < 64 && g_ascii_isalpha (*s) && strcmp (s, "log") != 0;

	for (guint i = 0; i < G_N_ELEMENTS (taken); i++)
		if (g_str_has_prefix (s, taken[i]))
			ok = FALSE;
	if (ok && *s == 'c' && g_ascii_isdigit (s[1]))
		ok = FALSE;
	return ok ? TRUE : FAIL (UDISKS_ERROR_FAILED, "“%s” can't be the name of a pool: use letters, digits, “-”, “_” and “.”, beginning with a letter, "
	    "and not a word that ZFS uses itself, such as “mirror”", s);
}

static char *
special (Dev *d, const char *dir)
{
	return d->node != NULL ? g_strconcat (dir, d->node, NULL) : NULL;
}

/* "zfs", "vfat", "ufs", "empty", "dos" or "gpt" */
static gboolean
format (Dev *d, const char *type, GVariant *options, GError **error)
{
	const char *label = "";
	char *raw = special (d, "/dev/rdsk/"), *blk = special (d, "/dev/dsk/"), *erase = NULL;
	gboolean ok = FALSE;

	g_variant_lookup (options, "label", "&s", &label);
	if (!check_free (d, error))
		goto out;
	if (g_variant_lookup (options, "erase", "s", &erase) || g_variant_lookup (options, "encrypt.passphrase", "@*", NULL)) {
		FAIL (UDISKS_ERROR_NOT_SUPPORTED, "Erasing and encrypting are not supported here");
		goto out;
	}
	if (strcmp (type, "dos") == 0 || strcmp (type, "gpt") == 0) {
		ok = d->part != NULL ? FAIL (UDISKS_ERROR_NOT_SUPPORTED, "Only a whole disk can hold partitions") :
		    change_table (d, make_table, (gpointer) type, error);
		goto out;
	}
	if (strcmp (type, "empty") == 0) {
		ok = change_table (d, clear, d, error);
		goto out;
	}
	if (raw == NULL) {
		FAIL (UDISKS_ERROR_NOT_SUPPORTED, "illumos has no device for this partition, because of its number");
		goto out;
	}
	if (strcmp (type, "zfs") == 0) {
		if (!pool_name_ok (label, error) || !change_table (d, clear, d, error))
			goto out;
		ok = run (error, NULL, SBIN "zpool", "create", "-O", "compression=on", label, blk, NULL);
	} else if (strcmp (type, "vfat") == 0) {
		/* mkfs can look up a partition in a GPT only. Else it is told where
		 * on the disk to go, which it also notes in the file system. */
		gboolean gpt = d->part != NULL && *d->drive->table->type == 'g';
		guint64 start = d->offset / d->drive->lbs, sectors = d->size / d->drive->lbs;
		char *disk = g_strconcat ("/dev/rdsk/", d->drive->name, "p0", NULL);
		GString *o = g_string_new (NULL);
		const char *fat = d->size < 512 * (guint64) MIB ? d->size < 16 * MIB ? "12" : "16" : "32";
		char name[12];

		if (!gpt)
			g_string_append_printf (o, "nofdisk,size=%" G_GUINT64_FORMAT ",hidden=%" G_GUINT64_FORMAT ",", sectors, start);
		/* mkfs takes eleven characters, and a comma ends an option */
		g_strlcpy (name, label, sizeof name);
		g_strcanon (name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 -_", '_');
		g_string_append_printf (o, "fat=%s%s%s", fat, *name != '\0' ? ",b=" : "", name);
		if (!gpt && MAX (start, sectors) > G_MAXINT)
			FAIL (UDISKS_ERROR_NOT_SUPPORTED, "illumos can't make a FAT file system this large: use a GUID partition table");
		else
			ok = change_table (d, clear, d, error) && run (error, "y\n", SBIN "mkfs", "-F", "pcfs", "-o", o->str, gpt ? raw : disk, NULL) &&
			    change_table (d, number_fat, d, error);
		g_free (disk);
		g_string_free (o, TRUE);
	} else if (strcmp (type, "ufs") == 0) {
		char *sectors = g_strdup_printf ("%" G_GUINT64_FORMAT, d->size / 512);

		ok = change_table (d, clear, d, error) && run (error, NULL, SBIN "mkfs", "-F", "ufs", raw, sectors, NULL);
		g_free (sectors);
	} else {
		FAIL (UDISKS_ERROR_NOT_SUPPORTED, "File systems of type %s can't be made on illumos", type);
	}
 out:
	g_free (erase);
	g_free (raw);
	g_free (blk);
	return ok;
}

static gboolean
on_format (UDisksBlock *i, GDBusMethodInvocation *inv, const char *type, GVariant *options)
{
	BEGIN ("modify-device", "format-mkfs");
	ok = format (op.d, type, options, error);
	END (udisks_block_complete_format (i, inv));
}

static gboolean
on_rescan (UDisksBlock *i, GDBusMethodInvocation *inv, GVariant *options)
{
	(void) options;
	g_mutex_lock (&lock);
	refresh ();
	g_mutex_unlock (&lock);
	udisks_block_complete_rescan (i, inv);
	return TRUE;
}

/* The raw device, open for the caller */
static gboolean
give_fd (UDisksBlock *i, GDBusMethodInvocation *inv, int flags, GVariant *options)
{
	GUnixFDList *list = NULL;
	BEGIN ("open-device", NULL);
	char *raw = op.d->pool == NULL ? special (op.d, "/dev/rdsk/") : NULL;

	if (raw == NULL)
		FAIL (UDISKS_ERROR_NOT_SUPPORTED, "It has no device of its own");
	else if ((flags & O_ACCMODE) == O_RDONLY || check_free (op.d, error)) {
		int fd = open (raw, flags | O_CLOEXEC);

		if (fd < 0)
			FAIL (UDISKS_ERROR_FAILED, "Error opening %s: %s", raw, g_strerror (errno));
		else {
			list = g_unix_fd_list_new_from_array (&fd, 1);
			ok = TRUE;
		}
	}
	g_free (raw);
	op_end (&op);
	if (!ok)
		return sorry (inv, e);
	/* All of these methods answer with one handle */
	(void) i;
	g_dbus_method_invocation_return_value_with_unix_fd_list (inv, g_variant_new ("(h)", 0), list);
	g_object_unref (list);
	return TRUE;
}

static gboolean
on_benchmark (UDisksBlock *i, GDBusMethodInvocation *inv, GUnixFDList *l, GVariant *options)
{
	(void) l;
	return give_fd (i, inv, flag (options, "writable") ? O_RDWR | O_EXCL : O_RDONLY, options);
}

static gboolean
on_backup (UDisksBlock *i, GDBusMethodInvocation *inv, GUnixFDList *l, GVariant *options)
{
	(void) l;
	return give_fd (i, inv, O_RDONLY, options);
}

static gboolean
on_restore (UDisksBlock *i, GDBusMethodInvocation *inv, GUnixFDList *l, GVariant *options)
{
	(void) l;
	return give_fd (i, inv, O_RDWR | O_EXCL, options);
}

static void
connect_block (UDisksBlock *i)
{
	g_signal_connect (i, "handle-format", G_CALLBACK (on_format), NULL);
	g_signal_connect (i, "handle-rescan", G_CALLBACK (on_rescan), NULL);
	g_signal_connect (i, "handle-open-for-benchmark", G_CALLBACK (on_benchmark), NULL);
	g_signal_connect (i, "handle-open-for-backup", G_CALLBACK (on_backup), NULL);
	g_signal_connect (i, "handle-open-for-restore", G_CALLBACK (on_restore), NULL);
}

/* ---- file systems ---- */

static const struct {
	const char *type, *illumos;
	gboolean check;
} filesystems[] = {
	{ "vfat", "pcfs", TRUE }, { "ufs", "ufs", TRUE }, { "iso9660", "hsfs", FALSE }, { "udf", "udfs", TRUE },
};

static int
kind_of (Dev *d)
{
	for (guint n = 0; n < G_N_ELEMENTS (filesystems); n++)
		if (strcmp (d->fs->type, filesystems[n].type) == 0)
			return n;
	return -1;
}

/* A new folder in /media, only for UID */
static char *
make_mount_point (Dev *d, uid_t uid, GError **error)
{
	struct passwd pw, *found = NULL;
	char buf[4096], *name = g_strdup (*d->fs->label != '\0' ? d->fs->label : *d->fs->uuid != '\0' ? d->fs->uuid : "disk");

	for (char *c = name; *c != '\0'; c++)
		if (*c == '/' || (guchar) *c < 32 || *c == 127)
			*c = '_';
	if (*name == '.')
		*name = '_';
	(void) getpwuid_r (uid, &pw, buf, sizeof buf, &found);
	(void) mkdir (MEDIA, 0755);
	for (int n = 0; n < 100; n++) {
		char *path = n == 0 ? g_strconcat (MEDIA "/", name, NULL) : g_strdup_printf (MEDIA "/%s-%d", name, n);
		struct stat st;

		/* One that was left behind is empty and not in use, or this does nothing */
		if (lstat (path, &st) == 0 && S_ISDIR (st.st_mode))
			(void) rmdir (path);
		if (mkdir (path, 0700) == 0) {
			(void) chown (path, uid, found != NULL ? pw.pw_gid : (gid_t) -1);
			g_free (name);
			return path;
		}
		g_free (path);
		if (errno != EEXIST)
			break;
	}
	FAIL (UDISKS_ERROR_FAILED, "Error creating a folder in " MEDIA ": %s", g_strerror (errno));
	g_free (name);
	return NULL;
}

static gboolean
on_mount (UDisksFilesystem *i, GDBusMethodInvocation *inv, GVariant *options)
{
	const char *wanted = "";
	char *where = NULL;
	uid_t uid = caller_uid (inv);
	BEGIN ("filesystem-mount", "filesystem-mount");
	Dev *d = op.d;
	int kind = kind_of (d);

	g_variant_lookup (options, "options", "&s", &wanted);
	if (*wanted != '\0' && strcmp (wanted, "ro") != 0 && strcmp (wanted, "rw") != 0)
		FAIL (UDISKS_ERROR_OPTION_NOT_PERMITTED, "The mount option “%s” is not allowed", wanted);
	else if (d->mounts[0] != NULL)
		FAIL (UDISKS_ERROR_ALREADY_MOUNTED, "It is already mounted at %s", d->mounts[0]);
	else if (d->pool != NULL) {
		ok = run (error, NULL, SBIN "zfs", "mount", d->pool->name, NULL);
		if (ok) {
			char *id = g_strdup (d->id);

			refresh ();			/* D is gone with its old world */
			d = world_find (world, id);
			g_free (id);
			where = d != NULL && d->mounts[0] != NULL ? g_strdup (d->mounts[0]) : NULL;
			ok = where != NULL || FAIL (UDISKS_ERROR_FAILED, "The pool has no mount point");
		}
	} else if (kind < 0)
		FAIL (UDISKS_ERROR_NOT_SUPPORTED, "illumos can't read file systems of type %s", d->fs->type);
	else if (d->node == NULL)
		FAIL (UDISKS_ERROR_NOT_SUPPORTED, "illumos has no device for this partition, because of its number");
	else if ((where = make_mount_point (d, uid, error)) != NULL) {
		char *blk = special (d, "/dev/dsk/");
		gboolean ro = d->drive->readonly || strcmp (wanted, "ro") == 0;

		/* nosuid also means no devices */
		ok = run (error, NULL, SBIN "mount", "-F", filesystems[kind].illumos, "-o", ro ? "ro,nosuid" : "rw,nosuid", blk, where, NULL);
		if (ok)
			g_hash_table_replace (mounted_by, g_strdup (where), GUINT_TO_POINTER (uid));
		else
			(void) rmdir (where);
		g_free (blk);
	}
	op_end (&op);
	if (ok)
		udisks_filesystem_complete_mount (i, inv, where);
	g_free (where);
	return ok ? TRUE : sorry (inv, e);
}

static gboolean
on_unmount (UDisksFilesystem *i, GDBusMethodInvocation *inv, GVariant *options)
{
	const char *path = g_dbus_method_invocation_get_object_path (inv), *action = "filesystem-unmount-others";
	uid_t uid = caller_uid (inv);
	Dev *d;

	/* What a person has mounted here that person may unmount */
	g_mutex_lock (&lock);
	d = dev_at (path);
	if (d != NULL && d->mounts[0] != NULL && d->pool == NULL) {
		gpointer by;

		if (g_hash_table_lookup_extended (mounted_by, d->mounts[0], NULL, &by) && GPOINTER_TO_UINT (by) == uid)
			action = "filesystem-mount";
	}
	g_mutex_unlock (&lock);

	BEGIN (action, "filesystem-unmount");
	d = op.d;
	if (d->mounts[0] == NULL)
		FAIL (UDISKS_ERROR_NOT_MOUNTED, "It is not mounted");
	else if (g_strv_contains ((const char *const *) d->mounts, "/"))
		FAIL (UDISKS_ERROR_DEVICE_BUSY, "The running system is on it");
	else if (d->pool != NULL)
		ok = run (error, NULL, SBIN "zfs", "unmount", d->pool->name, NULL);
	else {
		ok = TRUE;
		for (guint n = 0; ok && d->mounts[n] != NULL; n++) {
			ok = flag (options, "force") ? run (error, NULL, SBIN "umount", "-f", d->mounts[n], NULL) :
			    run (error, NULL, SBIN "umount", d->mounts[n], NULL);
			if (ok && g_str_has_prefix (d->mounts[n], MEDIA "/"))
				(void) rmdir (d->mounts[n]);
			if (ok)
				g_hash_table_remove (mounted_by, d->mounts[n]);
		}
	}
	if (!ok && e != NULL && e->domain == UDISKS_ERROR && strstr (e->message, "busy") != NULL)
		e->code = UDISKS_ERROR_DEVICE_BUSY;
	END (udisks_filesystem_complete_unmount (i, inv));
}

/* fsck, which only looks if ANSWER is "-n" */
static gboolean
fsck (Dev *d, const char *answer, gboolean *clean, GError **error)
{
	int kind = kind_of (d);
	char *raw = special (d, "/dev/rdsk/");
	GError *e = NULL;
	gboolean ok = FALSE;

	if (kind < 0 || !filesystems[kind].check || raw == NULL)
		FAIL (UDISKS_ERROR_NOT_SUPPORTED, "File systems of type %s can't be checked here", d->fs->type);
	else if (d->mounts[0] != NULL)
		FAIL (UDISKS_ERROR_DEVICE_BUSY, "Unmount it first");
	else {
		*clean = run (&e, NULL, SBIN "fsck", "-F", filesystems[kind].illumos, answer, raw, NULL);
		g_clear_error (&e);
		ok = TRUE;
	}
	g_free (raw);
	return ok;
}

static gboolean
on_check (UDisksFilesystem *i, GDBusMethodInvocation *inv, GVariant *options)
{
	gboolean clean = FALSE;
	BEGIN ("modify-device", "filesystem-check");
	ok = fsck (op.d, "-n", &clean, error);
	END (udisks_filesystem_complete_check (i, inv, clean));
}

static gboolean
on_repair (UDisksFilesystem *i, GDBusMethodInvocation *inv, GVariant *options)
{
	gboolean clean = FALSE;
	BEGIN ("modify-device", "filesystem-repair");
	ok = fsck (op.d, "-y", &clean, error);
	END (udisks_filesystem_complete_repair (i, inv, clean));
}

static gboolean
on_set_label (UDisksFilesystem *i, GDBusMethodInvocation *inv, const char *label, GVariant *options)
{
	(void) i, (void) label, (void) options;
	g_dbus_method_invocation_return_error (inv, UDISKS_ERROR, UDISKS_ERROR_NOT_SUPPORTED, "The name can't be changed on illumos");
	return TRUE;
}

static void
connect_filesystem (UDisksFilesystem *i)
{
	g_signal_connect (i, "handle-mount", G_CALLBACK (on_mount), NULL);
	g_signal_connect (i, "handle-unmount", G_CALLBACK (on_unmount), NULL);
	g_signal_connect (i, "handle-check", G_CALLBACK (on_check), NULL);
	g_signal_connect (i, "handle-repair", G_CALLBACK (on_repair), NULL);
	g_signal_connect (i, "handle-set-label", G_CALLBACK (on_set_label), NULL);
}

/* ---- partitions ---- */

typedef struct {
	guint number;
	guint64 offset, size, flags;
	const char *type, *name;
	gboolean set_flags;
} Edit;

static gboolean
do_create (Disk *disk, gpointer data, GError **error)
{
	Edit *x = data;

	x->number = part_create (disk, x->offset, x->size, x->type, x->name, error);
	return x->number != 0;
}

static gboolean
do_modify (Disk *disk, gpointer data, GError **error)
{
	Edit *x = data;

	return part_modify (disk, x->number, x->type, x->name, x->set_flags, x->flags, error);
}

static gboolean
do_delete (Disk *disk, gpointer data, GError **error)
{
	Dev *d = data;

	/* What was in it must not come back when a new partition begins there */
	return (d->part->container || clear (disk, d, error)) && part_delete (disk, d->part->number, error);
}

static gboolean
create_partition (UDisksPartitionTable *i, GDBusMethodInvocation *inv, Edit x, GVariant *options, const char *fstype, GVariant *fsoptions)
{
	char *made = NULL;
	BEGIN ("modify-device", "partition-create");
	Dev *d = op.d;

	if (d->pool != NULL || d->part != NULL)
		gone (error);
	else if (d->drive->readonly)
		FAIL (UDISKS_ERROR_FAILED, "The disk is read-only");
	else if (d->member_of != 0 && is_used_here (d))
		FAIL (UDISKS_ERROR_DEVICE_BUSY, "The device is in use");
	else {
		Drive *v = d->drive;
		char *name = g_strdup (v->name);

		/* An empty type means the one that suits the content */
		if (*x.type == '\0')
			x.type = g_strcmp0 (v->table->type, "dos") == 0 ? (g_strcmp0 (fstype, "vfat") == 0 ? "0x0c" : "0xbf") :
			    g_strcmp0 (fstype, "vfat") == 0 ? GPT_FAT : GPT_ZFS;
		ok = change_table (d, do_create, &x, error);
		refresh ();
		for (guint n = 0; ok && made == NULL && n < world->devs->len; n++) {
			Dev *q = world->devs->pdata[n];

			if (q->part != NULL && q->part->number == x.number && strcmp (q->drive->name, name) == 0) {
				/* What was there before is not what the person asked for */
				ok = change_table (q, clear, q, error);
				if (ok && fstype != NULL && *fstype != '\0' && strcmp (fstype, "empty") != 0)
					ok = format (q, fstype, fsoptions, error);
				made = block_path (q);
			}
		}
		if (ok && made == NULL)
			ok = gone (error);
		g_free (name);
	}
	op_end (&op);
	if (ok) {
		if (fstype != NULL)
			udisks_partition_table_complete_create_partition_and_format (i, inv, made);
		else
			udisks_partition_table_complete_create_partition (i, inv, made);
	}
	g_free (made);
	return ok ? TRUE : sorry (inv, e);
}

static gboolean
on_create (UDisksPartitionTable *i, GDBusMethodInvocation *inv, guint64 offset, guint64 size, const char *type, const char *name, GVariant *options)
{
	Edit x = { .offset = offset, .size = size, .type = type, .name = name };

	return create_partition (i, inv, x, options, NULL, NULL);
}

static gboolean
on_create_format (UDisksPartitionTable *i, GDBusMethodInvocation *inv, guint64 offset, guint64 size, const char *type, const char *name,
    GVariant *options, const char *fstype, GVariant *fsoptions)
{
	Edit x = { .offset = offset, .size = size, .type = type, .name = name };

	return create_partition (i, inv, x, options, fstype, fsoptions);
}

static void
connect_table (UDisksPartitionTable *i)
{
	g_signal_connect (i, "handle-create-partition", G_CALLBACK (on_create), NULL);
	g_signal_connect (i, "handle-create-partition-and-format", G_CALLBACK (on_create_format), NULL);
}

static gboolean
on_delete (UDisksPartition *i, GDBusMethodInvocation *inv, GVariant *options)
{
	BEGIN ("modify-device", "partition-delete");
	if (op.d->part == NULL)
		gone (error);
	else if (op.d->part->contained)
		FAIL (UDISKS_ERROR_NOT_SUPPORTED, "Logical partitions can't be changed here");
	else
		ok = check_free (op.d, error) && change_table (op.d, do_delete, op.d, error);
	END (udisks_partition_complete_delete (i, inv));
}

static gboolean
modify (Op *op, Edit x, GError **error)
{
	if (op->d->part == NULL)
		return gone (error);
	if (op->d->drive->readonly)
		return FAIL (UDISKS_ERROR_FAILED, "The disk is read-only");
	if (starts_system (world, op->d))
		return FAIL (UDISKS_ERROR_DEVICE_BUSY, "The running system starts from it");
	x.number = op->d->part->number;
	return change_table (op->d, do_modify, &x, error);
}

static gboolean
on_set_type (UDisksPartition *i, GDBusMethodInvocation *inv, const char *type, GVariant *options)
{
	BEGIN ("modify-device", "partition-modify");
	ok = modify (&op, (Edit) { .type = type }, error);
	END (udisks_partition_complete_set_type (i, inv));
}

static gboolean
on_set_name (UDisksPartition *i, GDBusMethodInvocation *inv, const char *name, GVariant *options)
{
	BEGIN ("modify-device", "partition-modify");
	ok = modify (&op, (Edit) { .name = name }, error);
	END (udisks_partition_complete_set_name (i, inv));
}

static gboolean
on_set_flags (UDisksPartition *i, GDBusMethodInvocation *inv, guint64 flags, GVariant *options)
{
	BEGIN ("modify-device", "partition-modify");
	ok = modify (&op, (Edit) { .flags = flags, .set_flags = TRUE }, error);
	END (udisks_partition_complete_set_flags (i, inv));
}

static void
connect_partition (UDisksPartition *i)
{
	g_signal_connect (i, "handle-delete", G_CALLBACK (on_delete), NULL);
	g_signal_connect (i, "handle-set-type", G_CALLBACK (on_set_type), NULL);
	g_signal_connect (i, "handle-set-name", G_CALLBACK (on_set_name), NULL);
	g_signal_connect (i, "handle-set-flags", G_CALLBACK (on_set_flags), NULL);
}

/* ---- drives ---- */

static gboolean
on_eject (UDisksDrive *i, GDBusMethodInvocation *inv, GVariant *options)
{
	BEGIN ("eject-media", "drive-eject");
	gboolean ro = op.d->drive->readonly;

	op.d->drive->readonly = FALSE;		/* that does not matter here */
	if (!op.d->drive->removable)
		FAIL (UDISKS_ERROR_NOT_SUPPORTED, "The disk can't be ejected");
	else if (check_free (op.d, error)) {
		Disk disk;

		if (disk_open (&disk, op.d->drive, FALSE, error)) {
			ok = ioctl (disk.fd, DKIOCEJECT, 0) == 0 || FAIL (UDISKS_ERROR_FAILED, "Error ejecting: %s", g_strerror (errno));
			close (disk.fd);
		}
	}
	op.d->drive->readonly = ro;
	END (udisks_drive_complete_eject (i, inv));
}

static void
connect_drive (UDisksDrive *i)
{
	g_signal_connect (i, "handle-eject", G_CALLBACK (on_eject), NULL);
}

/* ---- pools ---- */

static gboolean
on_start (UDisksMDRaid *i, GDBusMethodInvocation *inv, GVariant *options)
{
	BEGIN ("manage-md-raid", "md-raid-start");
	char *guid = g_strdup_printf ("%" G_GUINT64_FORMAT, op.p->guid);

	/* Without -f: a pool that another system uses stays with it */
	ok = op.p->imported || run (error, NULL, SBIN "zpool", "import", guid, NULL);
	g_free (guid);
	END (udisks_mdraid_complete_start (i, inv));
}

static gboolean
on_stop (UDisksMDRaid *i, GDBusMethodInvocation *inv, GVariant *options)
{
	BEGIN ("manage-md-raid", "md-raid-stop");
	ok = is_running_system (world, op.p) ? FAIL (UDISKS_ERROR_DEVICE_BUSY, "The running system is on it") :
	    !op.p->imported || run (error, NULL, SBIN "zpool", "export", op.p->name, NULL);
	END (udisks_mdraid_complete_stop (i, inv));
}

static gboolean
on_pool_delete (UDisksMDRaid *i, GDBusMethodInvocation *inv, GVariant *options)
{
	BEGIN ("manage-md-raid", "md-raid-delete");
	ok = is_running_system (world, op.p) ? FAIL (UDISKS_ERROR_DEVICE_BUSY, "The running system is on it") :
	    !op.p->imported ? FAIL (UDISKS_ERROR_FAILED, "Start the pool first") :
	    run (error, NULL, SBIN "zpool", "destroy", op.p->name, NULL);
	END (udisks_mdraid_complete_delete (i, inv));
}

static gboolean
on_sync_action (UDisksMDRaid *i, GDBusMethodInvocation *inv, const char *action, GVariant *options)
{
	BEGIN ("manage-md-raid", NULL);
	ok = !op.p->imported ? FAIL (UDISKS_ERROR_FAILED, "Start the pool first") :
	    strcmp (action, "idle") == 0 ? run (error, NULL, SBIN "zpool", "scrub", "-s", op.p->name, NULL) :
	    run (error, NULL, SBIN "zpool", "scrub", op.p->name, NULL);
	END (udisks_mdraid_complete_request_sync_action (i, inv));
}

/* One that is the only thing in the way if a pool is to use it: a whole disk or partition nobody uses */
static Dev *
new_member (const char *path, GError **error)
{
	Dev *d = dev_at (path);

	if (d == NULL || d->pool != NULL) {
		gone (error);
		return NULL;
	}
	if (d->node == NULL) {
		FAIL (UDISKS_ERROR_NOT_SUPPORTED, "illumos has no device for this partition, because of its number");
		return NULL;
	}
	return check_free (d, error) ? d : NULL;
}

static gboolean
on_add (UDisksMDRaid *i, GDBusMethodInvocation *inv, const char *path, GVariant *options)
{
	BEGIN ("manage-md-raid", "md-raid-add-device");
	Dev *d = op.p->imported ? new_member (path, error) : (FAIL (UDISKS_ERROR_FAILED, "Start the pool first"), NULL);
	char *blk = d != NULL ? special (d, "/dev/dsk/") : NULL, *old = NULL, *first = NULL;

	for (guint n = 0; d != NULL && n < op.p->leaves->len; n++) {
		Leaf *l = op.p->leaves->pdata[n];

		if (first == NULL)
			first = g_strdup_printf ("%" G_GUINT64_FORMAT, l->guid);
		if (strcmp (l->state, "faulty") == 0 && !l->spare && old == NULL)
			old = g_strdup_printf ("%" G_GUINT64_FORMAT, l->guid);
	}
	if (d != NULL && change_table (d, clear, d, error)) {
		if (old != NULL)		/* takes the place of a broken one */
			ok = run (error, NULL, SBIN "zpool", "replace", op.p->name, old, blk, NULL);
		else if (!flag (options, "expand"))
			ok = run (error, NULL, SBIN "zpool", "add", op.p->name, "spare", blk, NULL);
		else if (strcmp (op.p->level, "raid1") == 0)
			ok = run (error, NULL, SBIN "zpool", "attach", op.p->name, first, blk, NULL);
		else if (strcmp (op.p->level, "raid0") == 0)
			ok = run (error, NULL, SBIN "zpool", "add", op.p->name, blk, NULL);
		else
			FAIL (UDISKS_ERROR_NOT_SUPPORTED, "Disks can't be added to a raidz group");
	}
	g_free (blk);
	g_free (old);
	g_free (first);
	END (udisks_mdraid_complete_add_device (i, inv));
}

static gboolean
on_remove (UDisksMDRaid *i, GDBusMethodInvocation *inv, const char *path, GVariant *options)
{
	BEGIN ("manage-md-raid", "md-raid-remove-device");
	Dev *d = dev_at (path);
	Leaf *found = NULL;

	for (guint n = 0; d != NULL && n < op.p->leaves->len; n++)
		if (world_find_special (world, ((Leaf *) op.p->leaves->pdata[n])->path) == d)
			found = op.p->leaves->pdata[n];
	if (found == NULL || !op.p->imported)
		gone (error);
	else {
		char *guid = g_strdup_printf ("%" G_GUINT64_FORMAT, found->guid);

		if (found->spare)
			ok = run (error, NULL, SBIN "zpool", "remove", op.p->name, guid, NULL);
		else if (strcmp (op.p->level, "raid1") == 0)
			ok = run (error, NULL, SBIN "zpool", "detach", op.p->name, guid, NULL);
		else
			FAIL (UDISKS_ERROR_NOT_SUPPORTED, "Only spares and disks of a mirror can be taken out. Add a new disk to replace a broken one.");
		g_free (guid);
	}
	if (ok && flag (options, "wipe")) {
		refresh ();
		d = dev_at (path);
		if (d != NULL && check_free (d, error))
			ok = change_table (d, clear, d, error);
	}
	END (udisks_mdraid_complete_remove_device (i, inv));
}

static void
connect_mdraid (UDisksMDRaid *i)
{
	g_signal_connect (i, "handle-start", G_CALLBACK (on_start), NULL);
	g_signal_connect (i, "handle-stop", G_CALLBACK (on_stop), NULL);
	g_signal_connect (i, "handle-delete", G_CALLBACK (on_pool_delete), NULL);
	g_signal_connect (i, "handle-request-sync-action", G_CALLBACK (on_sync_action), NULL);
	g_signal_connect (i, "handle-add-device", G_CALLBACK (on_add), NULL);
	g_signal_connect (i, "handle-remove-device", G_CALLBACK (on_remove), NULL);
}

/* ---- the manager ---- */

static gboolean
create_pool (const char *const *blocks, const char *level, const char *name, GError **error)
{
	static const struct {
		const char *level, *word;
		guint least;
	} kinds[] = { { "raid0", NULL, 1 }, { "raid1", "mirror", 2 }, { "raid5", "raidz1", 3 }, { "raid6", "raidz2", 4 }, { "raid7", "raidz3", 5 } };
	GPtrArray *argv = g_ptr_array_new_with_free_func (g_free);
	char *err = NULL;
	int status = 0;
	gboolean ok = FALSE;
	guint k;

	for (k = 0; k < G_N_ELEMENTS (kinds) && strcmp (kinds[k].level, level) != 0; k++)
		;
	if (k == G_N_ELEMENTS (kinds)) {
		FAIL (UDISKS_ERROR_NOT_SUPPORTED, "ZFS has nothing like %s", level);
		goto out;
	}
	if (g_strv_length ((char **) blocks) < kinds[k].least) {
		FAIL (UDISKS_ERROR_FAILED, "This kind of pool needs %u disks or more", kinds[k].least);
		goto out;
	}
	if (!pool_name_ok (name, error))
		goto out;
	for (guint i = 0; i < world->pools->len; i++)
		if (strcmp (((Pool *) world->pools->pdata[i])->name, name) == 0) {
			FAIL (UDISKS_ERROR_FAILED, "There is a pool named “%s” already", name);
			goto out;
		}
	for (const char *const *c = (const char *const[]) { SBIN "zpool", "create", "-O", "compression=on", name, kinds[k].word, NULL }; *c != NULL; c++)
		g_ptr_array_add (argv, g_strdup (*c));
	/* First look at all of them, then change something */
	for (guint i = 0; blocks[i] != NULL; i++) {
		Dev *d = new_member (blocks[i], error);

		if (d == NULL)
			goto out;
		for (guint j = 0; j < i; j++)
			if (strcmp (blocks[i], blocks[j]) == 0) {
				FAIL (UDISKS_ERROR_FAILED, "The same disk twice");
				goto out;
			}
		g_ptr_array_add (argv, special (d, "/dev/dsk/"));
	}
	g_ptr_array_add (argv, NULL);
	for (guint i = 0; blocks[i] != NULL; i++)
		if (!change_table (dev_at (blocks[i]), clear, dev_at (blocks[i]), error))
			goto out;
	if (g_spawn_sync ("/", (char **) argv->pdata, NULL, G_SPAWN_STDOUT_TO_DEV_NULL, NULL, NULL, NULL, &err, &status, error))
		ok = g_spawn_check_wait_status (status, NULL) || FAIL (UDISKS_ERROR_FAILED, "%s", g_strstrip (err));
 out:
	g_free (err);
	g_ptr_array_unref (argv);
	return ok;
}

static gboolean
on_pool_create (UDisksManager *i, GDBusMethodInvocation *inv, const char *const *blocks, const char *level, const char *name, guint64 chunk,
    GVariant *options)
{
	char *made = NULL;
	BEGIN ("manage-md-raid", "md-raid-create");

	(void) chunk;
	ok = create_pool (blocks, level, name, error);
	if (ok) {
		refresh ();
		for (guint n = 0; n < world->pools->len; n++) {
			Pool *p = world->pools->pdata[n];

			if (p->imported && strcmp (p->name, name) == 0)
				made = pool_path (p->guid);
		}
		ok = made != NULL || gone (error);
	}
	op_end (&op);
	if (ok)
		udisks_manager_complete_mdraid_create (i, inv, made);
	g_free (made);
	return ok ? TRUE : sorry (inv, e);
}

static gboolean
on_can_format (UDisksManager *i, GDBusMethodInvocation *inv, const char *type)
{
	static const char *const can[] = { "zfs", "vfat", "ufs", "empty", "dos", "gpt", NULL };

	udisks_manager_complete_can_format (i, inv, g_variant_new ("(bs)", g_strv_contains (can, type), ""));
	return TRUE;
}

static gboolean
can_fsck (const char *type)
{
	for (guint n = 0; n < G_N_ELEMENTS (filesystems); n++)
		if (strcmp (type, filesystems[n].type) == 0)
			return filesystems[n].check;
	return FALSE;
}

static gboolean
on_can_check (UDisksManager *i, GDBusMethodInvocation *inv, const char *type)
{
	udisks_manager_complete_can_check (i, inv, g_variant_new ("(bs)", can_fsck (type), ""));
	return TRUE;
}

static gboolean
on_can_repair (UDisksManager *i, GDBusMethodInvocation *inv, const char *type)
{
	udisks_manager_complete_can_repair (i, inv, g_variant_new ("(bs)", can_fsck (type), ""));
	return TRUE;
}

static gboolean
on_can_resize (UDisksManager *i, GDBusMethodInvocation *inv, const char *type)
{
	(void) type;
	udisks_manager_complete_can_resize (i, inv, g_variant_new ("(bts)", FALSE, (guint64) 0, ""));
	return TRUE;
}

static gboolean
on_enable_module (UDisksManager *i, GDBusMethodInvocation *inv, const char *name, gboolean enable)
{
	(void) i, (void) enable;
	g_dbus_method_invocation_return_error (inv, UDISKS_ERROR, UDISKS_ERROR_NOT_SUPPORTED, "There is no module %s", name);
	return TRUE;
}

static gboolean
on_get_blocks (UDisksManager *i, GDBusMethodInvocation *inv, GVariant *options)
{
	GPtrArray *list = g_ptr_array_new_with_free_func (g_free);

	(void) options;
	g_mutex_lock (&lock);
	for (guint n = 0; n < world->devs->len; n++)
		g_ptr_array_add (list, block_path (world->devs->pdata[n]));
	g_mutex_unlock (&lock);
	g_ptr_array_add (list, NULL);
	udisks_manager_complete_get_block_devices (i, inv, (const char *const *) list->pdata);
	g_ptr_array_unref (list);
	return TRUE;
}

static void
export_manager (void)
{
	static const char *const types[] = { "zfs", "vfat", "ufs", NULL }, *const none[] = { NULL };
	UDisksObjectSkeleton *o = udisks_object_skeleton_new (ROOT "/Manager");
	UDisksManager *m = udisks_manager_skeleton_new ();

	in_thread (m);
	udisks_manager_set_version (m, "2.10.1");
	udisks_manager_set_supported_filesystems (m, types);
	udisks_manager_set_supported_encryption_types (m, none);
	udisks_manager_set_default_encryption_type (m, "");
	g_signal_connect (m, "handle-can-format", G_CALLBACK (on_can_format), NULL);
	g_signal_connect (m, "handle-can-check", G_CALLBACK (on_can_check), NULL);
	g_signal_connect (m, "handle-can-repair", G_CALLBACK (on_can_repair), NULL);
	g_signal_connect (m, "handle-can-resize", G_CALLBACK (on_can_resize), NULL);
	g_signal_connect (m, "handle-enable-module", G_CALLBACK (on_enable_module), NULL);
	g_signal_connect (m, "handle-get-block-devices", G_CALLBACK (on_get_blocks), NULL);
	g_signal_connect (m, "handle-mdraid-create", G_CALLBACK (on_pool_create), NULL);
	udisks_object_skeleton_set_manager (o, m);
	g_dbus_object_manager_server_export (manager, G_DBUS_OBJECT_SKELETON (o));
	g_object_unref (m);
	g_object_unref (o);
}

/* ---- noticing changes ---- */

static void
on_sysevent (sysevent_t *ev)
{
	(void) ev;
	g_mutex_lock (&lock);
	look_again = TRUE;
	g_cond_signal (&wake);
	g_mutex_unlock (&lock);
}

static gpointer
watch (gpointer unused)
{
	char *before = NULL;

	(void) unused;
	g_mutex_lock (&lock);
	for (;;) {
		gboolean scanning = FALSE;
		char *now;

		if (!look_again)
			g_cond_wait_until (&wake, &lock, g_get_monotonic_time () + 3 * G_USEC_PER_SEC);
		for (guint i = 0; i < world->pools->len; i++)
			scanning |= strcmp (((Pool *) world->pools->pdata[i])->action, "idle") != 0;
		now = world_fingerprint (world);
		if (look_again || scanning || g_strcmp0 (now, before) != 0) {
			look_again = FALSE;
			refresh ();
		}
		g_free (before);
		before = now;
	}
	return NULL;
}

static void
listen (void)
{
	static const struct {
		const char *class, *sub[2];
	} events[] = { { EC_DEV_ADD, { ESC_DISK, ESC_LOFI } }, { EC_DEV_REMOVE, { ESC_DISK, ESC_LOFI } } };
	sysevent_handle_t *h = sysevent_bind_handle (on_sysevent);
	const char *all = EC_SUB_ALL;

	if (h == NULL) {
		g_warning ("no system events: %s", g_strerror (errno));
		return;
	}
	for (guint i = 0; i < G_N_ELEMENTS (events); i++)
		if (sysevent_subscribe_event (h, events[i].class, (const char **) events[i].sub, 2) != 0)
			g_warning ("%s: %s", events[i].class, g_strerror (errno));
	(void) sysevent_subscribe_event (h, EC_DEV_STATUS, &all, 1);
	(void) sysevent_subscribe_event (h, EC_ZFS, &all, 1);
}

/* ---- */

static GMainLoop *loop;

static void
on_name_lost (GDBusConnection *c, const char *name, gpointer unused)
{
	(void) c, (void) unused;
	g_printerr ("lost the name %s\n", name);
	g_main_loop_quit (loop);
}

int
main (void)
{
	GError *e = NULL;

	/* Files made here are never for others to write */
	umask (022);
	(void) signal (SIGPIPE, SIG_IGN);
	(void) setenv ("PATH", SYSTEM_PATH, 1);
	loop = g_main_loop_new (NULL, FALSE);
	bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, &e);
	if (bus != NULL)
		authority = polkit_authority_get_sync (NULL, &e);
	if (e != NULL) {
		g_printerr ("%s\n", e->message);
		return 1;
	}
	objects = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_object_unref);
	mounted_by = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
	manager = g_dbus_object_manager_server_new (ROOT);
	export_manager ();
	g_mutex_lock (&lock);
	refresh ();
	g_mutex_unlock (&lock);
	g_dbus_object_manager_server_set_connection (manager, bus);
	listen ();
	g_thread_unref (g_thread_new ("watch", watch, NULL));
	g_bus_own_name_on_connection (bus, "org.freedesktop.UDisks2", G_BUS_NAME_OWNER_FLAGS_NONE, NULL, on_name_lost, NULL, NULL);
	g_main_loop_run (loop);
	return 1;
}
