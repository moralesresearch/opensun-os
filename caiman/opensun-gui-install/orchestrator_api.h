/*
 * SPDX-License-Identifier: CDDL-1.0
 * Copyright 2026 Abdon Morales
 *
 * On illumos the installer's windows use Caiman's own engine. This adds the
 * few names that OpenSun OS 1.x's copy of the windows has and the engine does
 * not.
 */
#ifndef OPENSUN_ORCHESTRATOR_API_H
#define	OPENSUN_ORCHESTRATOR_API_H

#include <sys/types.h>
#include <libnvpair.h>
#include <caiman/orchestrator_api.h>

/* Kinds of disk that the engine reports as "unknown". */
#define	OM_DTYPE_NVME		100
#define	OM_DTYPE_VIRTIO		101
#define	OM_DTYPE_MMC		102

/* 1.x's optional software and keyboard; the engine ignores them. */
#define	OM_ATTR_KEYMAP		"keymap"
#define	OM_ATTR_SCIENCE		"science"
#define	OM_ATTR_ENGINEERING	"engineering"

#endif
