#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
# Why can OpenIndiana's "entire" not be installed into a new image?
echo "--- start"; PY=/usr/bin/python3.13
for f in /usr/lib/python3*/vendor-packages/pkg/catalog.py; do $PY live/pkg_signature.py $f; done
I=/var/tmp/im; p() { pkg -R $I "$@"; }
pkg image-create -F -p openindiana.org=https://pkg.openindiana.org/hipster $I
p variant; p facet | head; p list -af consolidation/userland/userland-incorporation 2>&1 | head -5
p contents -r -H -t depend -o type,fmri,variant.arch entire 2>&1 | sort | head -40
try() { echo; echo "== try $*"; p install -nv --no-index --accept "$@" > /var/tmp/o 2>&1; echo "= $?"; grep -v '^  pkg://\|^  *None\|->' /var/tmp/o | head -45; }
try entire
try consolidation/userland/userland-incorporation
try minimal_install
try x11/server/xorg
try minimal_install x11/server/xorg x11/server/xorg/driver/xorg-input-keyboard x11/server/xorg/driver/xorg-input-mouse x11/server/xorg/driver/xorg-video-vesa x11/server/xorg/driver/xorg-video-illumosfb
