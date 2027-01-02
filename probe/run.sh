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
X="x11/server/xorg x11/server/xorg/driver/xorg-input-keyboard x11/server/xorg/driver/xorg-input-mouse x11/server/xorg/driver/xorg-video-vesa x11/server/xorg/driver/xorg-video-illumosfb"
short() { echo; echo "== $*"; p install -n --no-index --accept "$@" > /var/tmp/o 2>&1; echo "= $?"; grep -E 'Reject|Reason|Packages to install|No matching|conflict' /var/tmp/o | sort | uniq -c | head -30; }
short entire minimal_install
short entire x11/server/xorg
for x in $X; do short entire $x; done
V=$(p list -Haf consolidation/userland/userland-incorporation | awk 'NR==2||NR==8||NR==40{print $(NF-1)}')
for v in $V; do short entire minimal_install $X consolidation/userland/userland-incorporation@$v; done
# What does the list without "entire" take that the incorporation has otherwise?
p install -nv --no-index --accept minimal_install $X 2>&1 | awk '/^  [a-zA-Z]/{n=$1} /None ->/{print n, $3}' | sort > /var/tmp/have
p contents -r -H -t depend -o type,fmri consolidation/userland/userland-incorporation 2>/dev/null | awk '$1=="incorporate"{sub(/^pkg:\//,"",$2); sub(/@/," ",$2); print $2, $3}' | sort > /var/tmp/want
wc -l /var/tmp/have /var/tmp/want; join /var/tmp/have /var/tmp/want | awk '$2!=$3 && index($2, $3"-")!=1 && index($2, $3".")!=1' | head -40
