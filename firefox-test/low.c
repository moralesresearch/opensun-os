/* SPDX-License-Identifier: CDDL-1.0
 * Copyright 2026 Abdon Morales
 * Tries low-addresses.h on a Firefox that was built without it. */
#include "low-addresses.h"
__attribute__((constructor)) static void start(void) { use_low_addresses(); }
