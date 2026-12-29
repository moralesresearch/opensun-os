/* SPDX-License-Identifier: CDDL-1.0
 * Copyright 2026 Abdon Morales
 *
 * What illumos knows about disks, ZFS pools and mounted file systems.
 */
#ifndef PROBE_H
#define PROBE_H
#include "fsid.h"
#include "table.h"

typedef struct Drive Drive;
typedef struct Pool Pool;

/* A whole disk, a partition of one, or the file systems of a pool */
typedef struct {
	char *id;		/* c2t0d0, c2t0d0s0, zpool_tank */
	char *node;		/* what comes after /dev/dsk/, NULL if there is none */
	Drive *drive;		/* NULL for a pool */
	Part *part;		/* NULL for a whole disk or a pool */
	Pool *pool;		/* the pool this is */
	FsId *fs;
	guint64 offset, size;
	char **mounts;
	guint64 member_of;	/* pool, 0 if none */
	guint64 rdev;
} Dev;

struct Drive {
	char *name;		/* c2t0d0 */
	char *vendor, *model, *revision, *serial;
	const char *bus;	/* "usb", "nvme"... */
	gboolean removable, hotplug, optical, media, readonly, ssd;
	guint32 lbs;
	guint64 size;
	Table *table;
};

typedef struct {
	char *path;		/* of its device */
	const char *state;	/* "in_sync", "spare", "faulty" */
	guint64 guid, errors;
	int slot;
	gboolean spare;
} Leaf;

struct Pool {
	char *name;
	guint64 guid, size;
	gboolean imported;
	char *level;		/* "raid0", "raid1", "raid5", "raid6", "raid7": udisks's names */
	guint devices, degraded;
	GPtrArray *leaves;
	const char *action;	/* "idle", "check", "resync" */
	double done;		/* 0 to 1 */
	guint64 rate;		/* bytes a second */
};

typedef struct {
	GPtrArray *drives, *devs, *pools;
} World;

World *world_new (void);
void world_free (World *);
Dev *world_find (World *, const char *id);
Pool *world_find_pool (World *, guint64 guid);
/* The disk or partition behind a name in /dev/dsk */
Dev *world_find_special (World *, const char *special);

/* Opens a whole disk. disk_close() has the driver look at a changed table. */
gboolean disk_open (Disk *, Drive *, gboolean writable, GError **);
void disk_close (Disk *);
/* Changes when disks come and go, media are changed or something is mounted */
char *world_fingerprint (World *);
#endif
