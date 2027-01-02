#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
# Fills a disk image as a computer's disk is before the installation, on
# Linux, or looks at what became of it.
#   disks.sh beside|keep fill|check DISK
set -e
way=$1 do=$2 disk=$3; m=$(mktemp -d)
if [ $do = fill ]; then
    if [ $way = beside ]; then
        # As Windows and Linux together may leave it, with free space at the end
        sgdisk -n1:1M:+260M -t1:EF00 -c1:"EFI system partition" -n2:0:+16M -t2:0C01 -n3:0:+4G -t3:8300 -c3:other "$disk" >/dev/null
    else
        sgdisk -n1:1M:+1G -t1:EF00 -c1:VOLTOS_EFI -n2:0:0 -t2:BF00 -c2:VOLTOS_ZFS "$disk" >/dev/null
    fi
fi
L=$(losetup -Pf --show "$disk"); trap 'losetup -d $L' 0; sleep 1
boot=/usr/lib/grub/x86_64-efi/monolithic/grubx64.efi
if [ $do = check ]; then
    sgdisk -p $L | sed -n '/^Number/,$p'; mount -o ro ${L}p1 $m; (cd $m; find . -type f | sort | xargs cksum); umount $m
    [ $way = keep ] || { e2fsck -fn ${L}p3 && mount -o ro ${L}p3 $m && (cd $m && sha256sum -c sums) && echo "OTHER SYSTEM: as it was"; umount $m; }
    exit
fi
mkfs.vfat -F32 ${L}p1 >/dev/null; mount ${L}p1 $m
if [ $way = beside ]; then
    # GRUB stands in for the other system: it shows its prompt when started
    mkdir -p $m/EFI/Microsoft/Boot $m/EFI/Boot; cp $boot $m/EFI/Microsoft/Boot/bootmgfw.efi; cp $boot $m/EFI/Boot/bootx64.efi; umount $m
    mkfs.ext4 -q ${L}p3; mount ${L}p3 $m; mkdir $m/home; head -c 300M /dev/urandom > $m/home/photos; (cd $m; sha256sum home/photos > sums); umount $m
else
    mkdir -p $m/EFI/BOOT $m/EFI/zbm; cp $boot $m/EFI/BOOT/BOOTX64.EFI; cp $boot $m/EFI/zbm/zfsbootmenu.EFI; umount $m
    modprobe zfs
    # As packages/opensun-installer/voltos-install makes it
    zpool create -f -o ashift=12 -o autotrim=on -o compatibility=zol-0.8 -O acltype=posixacl -O xattr=sa -O dnodesize=auto \
        -O compression=lz4 -O normalization=formD -O relatime=on -O canmount=off -O mountpoint=none -R $m zroot ${L}p2
    zfs create -o mountpoint=none zroot/ROOT; zfs create -o mountpoint=/ -o canmount=noauto zroot/ROOT/voltos; zfs mount zroot/ROOT/voltos
    zfs create -o mountpoint=/home zroot/home; zpool set bootfs=zroot/ROOT/voltos zroot; zfs set org.zfsbootmenu:commandline=quiet zroot/ROOT
    mkdir -p $m/etc $m/home/abdon/Documents; echo old > $m/etc/hostname; echo 'my own' > $m/home/abdon/.profile
    head -c 50M /dev/urandom > $m/home/abdon/Documents/thesis; (cd $m/home/abdon; cksum Documents/thesis .profile > sums); chown -R 1000:1000 $m/home/abdon; chmod 700 $m/home/abdon
    zpool export zroot
fi
