/* SPDX-License-Identifier: CDDL-1.0
 * Copyright 2026 Abdon Morales
 *
 * Partition tables: reading and changing MBR and GPT.
 */
#ifndef TABLE_H
#define TABLE_H
#include <glib.h>

typedef struct {
	guint number;		/* 1.. as people count them */
	guint64 offset, size;	/* bytes */
	char type[40];		/* "0x83", or a GUID in lower case */
	char *name, *uuid;
	guint64 flags;
	gboolean container, contained;	/* extended, and logical in one */
} Part;

typedef struct {
	const char *type;	/* NULL, "dos" or "gpt" */
	GPtrArray *parts;	/* of Part, by offset */
	guint64 first, last;	/* bytes that partitions may use: [first, last) */
} Table;

typedef struct Disk Disk;
struct Disk {
	int fd;			/* the whole disk */
	guint32 lbs;		/* logical block size */
	guint64 size;		/* bytes */
	/* Writes blocks of a table so that the driver notices. 0 or errno. */
	int (*write) (Disk *, guint64 lba, const void *buf, gsize len);
};

#define TABLE_ERROR (g_quark_from_static_string ("table-error"))
enum { TABLE_FAILED, TABLE_UNSUPPORTED };

Table *table_read (Disk *);
void table_free (Table *);
Part *table_find (Table *, guint number);

gboolean table_create (Disk *, const char *type, GError **);	/* "dos", "gpt" */
gboolean table_wipe (Disk *, GError **);
/* Size 0 is all that is free after OFFSET. Returns the number. */
guint part_create (Disk *, guint64 offset, guint64 size, const char *type, const char *name, GError **);
gboolean part_delete (Disk *, guint number, GError **);
/* NULL leaves TYPE or NAME as it is; so does set_flags FALSE */
gboolean part_modify (Disk *, guint number, const char *type, const char *name, gboolean set_flags, guint64 flags, GError **);
#endif
