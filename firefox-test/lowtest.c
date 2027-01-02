/* SPDX-License-Identifier: CDDL-1.0
 * Copyright 2026 Abdon Morales
 * Where memory, a library, a thread's stack and a child land after it. */
#include "low-addresses.h"
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>
static void show(const char *n, void *p)
{
	printf("low: %s %s %p\n", ((uintptr_t)p >> 47) ? "HIGH" : "ok", n, p);
}
static void *run(void *a) { int x; show("thread stack", &x); return (a); }
int main(void)
{
	pthread_t t; char c[64]; volatile char deep[4 << 20]; void *l;
	show("mmap before", mmap(0, 4096, PROT_READ, MAP_PRIVATE | MAP_ANON, -1, 0));
	use_low_addresses();
	show("mmap", mmap(0, 4096, PROT_READ, MAP_PRIVATE | MAP_ANON, -1, 0));
	show("big mmap", mmap(0, (size_t)1 << 40, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0));
	l = dlopen("libxml2.so", RTLD_NOW); if (!l) l = dlopen("/usr/lib/64/libz.so", RTLD_NOW);
	show("library", l ? dlsym(l, "xmlFree") ? dlsym(l, "xmlFree") : dlsym(l, "deflate") : (void *)-1);
	pthread_create(&t, 0, run, 0); pthread_join(t, 0);
	deep[0] = 1; printf("low: main stack still grows %d\n", deep[0]);
	if (fork() == 0) { show("in a child", mmap(0, 4096, PROT_READ, MAP_PRIVATE | MAP_ANON, -1, 0)); fflush(stdout); _exit(0); }
	wait(0);
	fflush(stdout); snprintf(c, 64, "pmap %d | wc -l; pmap %d | tail -1", (int)getpid(), (int)getpid()); return (system(c));
}
