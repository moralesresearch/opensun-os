#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
# Tries Caiman on virtual disks. Runs in SunPort's after.sh place.
say() { echo "caiman: $*"; }
ls -l /usr/include/{libbe,ima,instzones_api,libzonecfg,libzoneinfo,libfdisk,libdiskmgt}.h /usr/lib/lib{be,ima,instzones,diskmgt,zonecfg,zoneinfo}.so 2>&1 | sed 's/^/caiman: /'
ls -l /usr/lib/64/lib{be,ima,instzones,diskmgt,zonecfg,zoneinfo}.so* 2>&1 | sed 's/^/caiman: /'
P=/opt/opensun/lib/caiman; for l in $P/*.so.1; do ldd -r $l 2>&1 | grep -E 'not found' && say "$l"; done; ls -l $P
rmformat -l 2>&1 | head; echo | format 2>&1 | head -20; lofiadm 2>&1 | head -3; pkg list | grep -E 'pkg:|python|loader|install' | head -20
