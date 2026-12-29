/* SPDX-License-Identifier: CDDL-1.0
 * Copyright 2026 Abdon Morales
 *
 * What is on a partition: file system, name and UUID.
 */
#ifndef FSID_H
#define FSID_H
#include <glib.h>

typedef struct {
	const char *usage;	/* "filesystem", "raid", "crypto", "other" or "" */
	const char *type;	/* as udisks names them, or "" */
	char *version, *label, *uuid;
	/* Of a disk in a ZFS pool */
	guint64 pool, vdev;
	gint64 pool_state;	/* POOL_STATE_*, 1 is exported */
	char *level;		/* of its group, "mirror"... */
	guint pool_devices;	/* in that group */
	guint64 pool_vdevs;	/* groups in the pool */
} FsId;

FsId *fsid_read (int fd, guint64 offset, guint64 size);
void fsid_free (FsId *);
#endif
