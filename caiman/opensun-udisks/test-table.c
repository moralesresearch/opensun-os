/* SPDX-License-Identifier: CDDL-1.0
 * Copyright 2026 Abdon Morales
 * test-table FILE BLOCKSIZE COMMAND... : tries table.c on a disk image. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "table.h"
#include "fsid.h"

static int
plain_write (Disk *d, guint64 lba, const void *buf, gsize len)
{
	return pwrite (d->fd, buf, len, lba * d->lbs) == (gssize) len ? 0 : errno;
}

int
main (int argc, char **argv)
{
	Disk d = { .write = plain_write };
	struct stat st;
	GError *e = NULL;

	d.fd = open (argv[1], O_RDWR);
	fstat (d.fd, &st);
	d.size = st.st_size;
	d.lbs = atoi (argv[2]);
	for (int i = 3; i < argc; i++) {
		char **a = g_strsplit (argv[i], ",", -1);

		if (strcmp (a[0], "table") == 0)
			table_create (&d, a[1], &e);
		else if (strcmp (a[0], "add") == 0)
			printf ("made %u\n", part_create (&d, strtoull (a[1], NULL, 0) << 20, strtoull (a[2], NULL, 0) << 20, a[3], a[4], &e));
		else if (strcmp (a[0], "del") == 0)
			part_delete (&d, atoi (a[1]), &e);
		else if (strcmp (a[0], "mod") == 0)
			part_modify (&d, atoi (a[1]), *a[2] ? a[2] : NULL, *a[3] ? a[3] : NULL, *a[4] != 0, strtoull (a[4], NULL, 0), &e);
		if (e != NULL)
			printf ("%s: %s\n", argv[i], e->message);
		g_clear_error (&e);
		g_strfreev (a);
	}
	Table *t = table_read (&d);
	printf ("table %s\n", t->type ? t->type : "none");
	for (guint i = 0; i < t->parts->len; i++) {
		Part *p = t->parts->pdata[i];
		FsId *f = fsid_read (d.fd, p->offset, p->size);

		printf ("%u %" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT " %s '%s' %s %" G_GINT64_MODIFIER "x%s%s | %s %s '%s' %s\n", p->number, p->offset,
		    p->size, p->type, p->name, p->uuid, p->flags, p->container ? " container" : "", p->contained ? " contained" : "",
		    f->usage, f->type, f->label, f->uuid);
		fsid_free (f);
	}
	if (t->type == NULL) {
		FsId *f = fsid_read (d.fd, 0, d.size);
		printf ("| %s %s '%s' %s\n", f->usage, f->type, f->label, f->uuid);
		fsid_free (f);
	}
	table_free (t);
	return 0;
}
