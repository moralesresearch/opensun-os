#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
# Can illumos use a pool that OpenSun OS 1.0's installer made?
echo "--- start"
d=$(lofiadm -l -a $PWD/probe/disk.raw); devfsadm; echo "$d"; lofiadm
n=$(echo "$d" | sed 's|.*/||; s/p0$//'); prtvtoc /dev/rdsk/${n}s0 | tail -8; fstyp /dev/rdsk/${n}s0 /dev/rdsk/${n}s1
zpool import -d /dev/dsk; echo "= import list: $?"
P=$(zpool import -d /dev/dsk | awk '$1 == "pool:" {print $2; exit}')
mkdir -p /mnt/t; zpool import -d /dev/dsk -f -N -R /mnt/t $P old; echo "= import: $?"
zpool status old; zpool get all old | grep -E 'feature@|version|bootfs' ; zfs list -r old; zfs get -r all old/home | grep -vE 'default|  -  ' | head -40
zfs mount old/home; echo "= mount home: $?"; ls -laR /mnt/t/home | head -40
cat "/mnt/t/home/abdon/Documents/hé.txt"; echo more > /mnt/t/home/abdon/new.txt; echo "= write: $?"
zfs create -o mountpoint=/mnt2 -o acltype=discard old/ROOT/opensun 2>&1; zfs create -o canmount=noauto -o mountpoint=/ old/ROOT/opensun2; echo "= new system's file system: $?"
mount -F zfs old/ROOT/voltos /a 2>&1 || { mkdir -p /a; mount -F zfs old/ROOT/voltos /a; }; echo "= mount the old system: $?"; ls -la /a | head; cat /a/etc/passwd; umount /a
zpool set bootfs=old/ROOT/opensun2 old; echo "= bootfs: $?"
zpool scrub old; sleep 5; zpool status old | head -20; zpool export old; echo "= export: $?"
