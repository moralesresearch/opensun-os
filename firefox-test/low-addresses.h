/* SPDX-License-Identifier: CDDL-1.0
 * Copyright 2026 Abdon Morales
 *
 * SpiderMonkey keeps its type marks in the top 17 bits of a 64-bit value and
 * needs every address that it stores there to be below 2^47 (Mozilla bug
 * 577056). illumos gives mmap() and libraries the highest free addresses,
 * 0xfffffc7f..., which then look like marked values. This takes what is free
 * above 2^47, without memory behind it, so that all later mappings, libxul.so
 * the first of them, land below. To be called at the start of main().
 */
#ifndef OPENSUN_LOW_ADDRESSES_H
#define OPENSUN_LOW_ADDRESSES_H
#if defined(__sun) && defined(__x86_64__)
#include <stdint.h>
#include <sys/mman.h>

static inline void use_low_addresses(void)
{
	size_t size;

	for (size = (size_t)1 << 46; size >= 4096; size >>= 1) {
		for (;;) {
			void *p = mmap(0, size, PROT_NONE,
			    MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);

			if (p == MAP_FAILED)
				break;
			if (((uintptr_t)p >> 47) == 0) {
				(void) munmap((char *)p, size);
				break;
			}
		}
	}
}
#else
#define use_low_addresses() ((void)0)
#endif
#endif
