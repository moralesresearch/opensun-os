#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
# Tries Caiman on virtual disks. Runs in SunPort's after.sh place.
say() { echo "caiman: $*"; }
ls -l /usr/include/{libbe,ima,instzones_api,libzonecfg,libzoneinfo,libfdisk,libdiskmgt}.h /usr/lib/lib{be,ima,instzones,diskmgt,zonecfg,zoneinfo}.so 2>&1 | sed 's/^/caiman: /'
ls -l /usr/lib/64/lib{be,ima,instzones,diskmgt,zonecfg,zoneinfo}.so* 2>&1 | sed 's/^/caiman: /'
P=/opt/opensun/lib/caiman; for l in $P/*.so.1; do ldd -r $l 2>&1 | grep -E 'not found' && say "$l"; done; ls -l $P
# Disks made of files: they appear as cXtYdZ like real ones.
for i in 1 2; do mkfile -n 40g /var/tmp/disk$i; lofiadm -l -a /var/tmp/disk$i; done; devfsadm
say "disks: $(lofiadm)"; echo | format 2>&1 | grep -A1 '^ *[0-9]\.'
$P/test_td 2>&1 | head -20
$P/test_td -d 2>&1 | tail -60
python3.13 - "$P" <<'PY' 2>&1 | tail -30
import sys
sys.path.insert(0, sys.argv[1])
import osol_install.liblogsvc, osol_install.libti, osol_install.libzoneinfo, osol_install.libtransfer
import osol_install.ict, osol_install.transfer_mod, osol_install.tgt as tgt
from osol_install.install_utils import crypt
print('crypt', crypt.crypt('word', '$5$saltsalt$')[:12])
for d in tgt.discover_target_data():
    print('disk', d)
import osol_install.text_install.disk_selection
print('caiman: modules load')
PY
ls -l /usr/lib/python3*/vendor-packages/libbe_py* /usr/bin/{mkisofs,etdump,7z,7za,mktemp} /usr/gnu/bin/diff /usr/sbin/lofiadm /usr/xpg4/bin/grep; pkg list -a cdrtools p7zip gnu-diffutils '*xorg*' '*loader*' entire 2>&1 | head -30
/opt/opensun/bin/text-install --help 2>&1 | head -20
pkgin -y install xwd >/dev/null 2>&1
export DISPLAY=:99 XDG_DATA_DIRS=/opt/opensun/share:/opt/local/share
W=/opt/opensun/bin/gui-install; ldd -r $W | grep -E 'not found|/caiman/'
$W > results/logs/gui-install.txt 2>&1 & g=$!
sleep 25; /opt/local/bin/xwd -root -silent > /var/tmp/w.xwd && python3.13 xwd2png.py /var/tmp/w.xwd results/gui-welcome.png; kill $g; head -40 results/logs/gui-install.txt
mv results/logs/gui-install.txt results/logs/gui-install.log; cat /tmp/install_log 2>/dev/null | head -40
# What the image is made with loads
cd /var/tmp && PYTHONPATH=/opt/opensun/lib/caiman python3.13 -W ignore -c 'import osol_install.ti_defs, osol_install.transfer_defs, osol_install.finalizer, osol_install.ManifestServ; print("caiman: image modules load")'
# ... and makes file systems: names have to come through from Python as they are
zfs list -H -o name rpool >/dev/null && PYTHONPATH=/opt/opensun/lib/caiman python3.13 -W ignore - <<'PY' && zfs list rpool/dc && echo "caiman: makes file systems"; zfs destroy rpool/dc
import osol_install.libti as ti
from osol_install.ti_defs import *
for names in (['dc'], ['dc/build_data']):
    r = ti.ti_create_target({TI_ATTR_TARGET_TYPE: TI_TARGET_TYPE_ZFS_FS, TI_ATTR_ZFS_FS_POOL_NAME: 'rpool', TI_ATTR_ZFS_FS_NUM: 1, TI_ATTR_ZFS_FS_NAMES: names})
    print('ti_create_target', names, r)
PY
