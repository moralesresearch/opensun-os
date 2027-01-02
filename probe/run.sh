#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
# The installer's way into a pool of OpenSun OS 1.0, and back out of it.
echo "--- start"
export INSTALL_TARGET_POOL=newpool
T="sh $PWD/caiman/caiman/install-target.sh" P=newpool bad=0
ok() { if "${@:2}"; then echo "ok: $1"; else echo "NOT OK: $1"; bad=1; fi; }
d=$(lofiadm -l -a $PWD/probe/disk.raw); devfsadm; echo "$d"
n=$(echo "$d" | sed 's|.*/||; s/p0$//'); prtvtoc /dev/rdsk/${n}s0 | tail -4
mkdir -p /mnt/e /a
state() {   # all that matters of the pool and the boot partition
    zpool import -f -N -o readonly=on -R /mnt/z $ID look; zfs list -H -r -t all -o name look
    zfs get -H -r -o name,property,value mountpoint,canmount,utf8only,normalization look | grep -v '@'
    zpool get -H -o value bootfs look; zfs mount look/home; (cd /mnt/z/home; ls -lnR; find . -type f | sort | xargs cksum); zpool export look
    zpool import | grep pool:; mount -F pcfs /dev/dsk/${n}s0 /mnt/e; (cd /mnt/e; find . -type f | sort | xargs cksum); umount /mnt/e
}
echo "--- list"; $T list | tee /tmp/list; read ID NAME DISKS FREE WHO < /tmp/list
ok "the pool is found, with whose files it has" [ "$NAME $DISKS $WHO" = "zroot $n abdon,eva" ]
state > /tmp/s0 2>&1; cat /tmp/s0
echo "--- too little room"; $T take $ID 99999999 abdon; ok "refused" [ $? != 0 ]
state > /tmp/s1 2>&1; ok "the pool is as it was" diff /tmp/s0 /tmp/s1
caiman() {  # what Caiman does next
    zfs create -o canmount=noauto -o mountpoint=/ $P/ROOT/openindiana; zfs set mountpoint=/a $P/ROOT/openindiana; zfs mount $P/ROOT/openindiana
    [ -z "$1" ] || zfs create -o canmount=noauto -o mountpoint=/export/home/$1 $P/export/home/$1
    for f in export export/home ${1:+export/home/$1}; do zfs set mountpoint=/a/$f $P/$f; zfs mount $P/$f; done
    mkdir -p /a/boot /a/etc; zfs create -V 64m $P/swap; swap -a /dev/zvol/dsk/$P/swap
    echo new > /a/etc/system; zpool set bootfs=$P/ROOT/openindiana $P
    $T boot-before; cp -r /boot/. /a/boot/; installboot -m -f /a/boot/pmbr /a/boot/gptzfsboot /dev/rdsk/${n}s1; echo "= installboot: $?"; $T boot-after /a
    mount | grep $P; zfs get -H -o value normalization,utf8only $P/ROOT/openindiana; ls -la /a/export/home
    mount -F pcfs /dev/dsk/${n}s0 /mnt/e; (cd /mnt/e; find . -type f | sort | xargs cksum); umount /mnt/e; cat /a/boot/conf.d/other-system
}
echo "--- take, and give up"; $T take $ID 100 abdon > /tmp/take; ok "abdon's folder is known" [ "$(cat /tmp/take)" = "home folder 1000" ]
caiman; $T undo; ok "undo" [ $? = 0 ]; state > /tmp/s2 2>&1; ok "the pool is as it was" diff /tmp/s0 /tmp/s2
echo "--- stopped half way (power cut), then again, for somebody new"; $T take $ID 100 > /dev/null; caiman; mount -p | nawk '$3 ~ /^\/a/ {print $3}' | sort -r | xargs -n1 umount -f
swap -d /dev/zvol/dsk/$P/swap; zpool export -f $P; zpool import | grep pool:; $T list
$T take $ID 100 zoe > /tmp/take; ok "zoe gets a new folder" [ "$(cat /tmp/take)" = "home new" ]
caiman zoe; cd /; for f in $P/export/home/zoe $P/export/home $P/export $P/ROOT/openindiana; do umount -f /$(zfs get -H -o value mountpoint $f | cut -c2-); done
zfs set mountpoint=/export/home/zoe $P/export/home/zoe; zfs set mountpoint=/export/home $P/export/home; zfs set mountpoint=/export $P/export; zfs set mountpoint=/ $P/ROOT/openindiana
$T done; zfs get -H -r all $P | grep opensun:; ok "no marks are left" [ "$(zfs get -H -r all $P | grep -c org.opensun:)" = 0 ]
zfs list -r $P; zpool get bootfs $P; swap -d /dev/zvol/dsk/$P/swap
zfs set mountpoint=/mnt/h $P/export/home; zfs mount $P/export/home; ok "the files are there" [ "$(cat /mnt/h/abdon/Documents/h*.txt)" = hello ]; ls -lnR /mnt/h | head -30
ls -la /tmp | grep opensun; zpool export -f $P; $T list; echo "= bad: $bad"
# (run again)
