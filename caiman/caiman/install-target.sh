#!/bin/sh
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
#
# Installing into a pool that OpenSun OS 1 made, with its files kept, and
# starting the system beside another one on the same disk. The installer's
# engine runs this as root from the live session.
#
#   list               the pools of OpenSun OS 1, one a line:
#                      ID NAME DISK[,DISK] FREE-MIB LOGIN[,LOGIN]|-
#   take ID MIB [LOGIN]   imports pool ID as "rpool" and makes room in it for
#                      the new system, if MIB are free. Says whose files LOGIN
#                      gets: "home new", "home dataset UID" or "home folder UID"
#   undo               puts the pool back as it was
#   done               the system is installed
#   boot-before        before the boot loader goes on the disk
#   boot-after ROOT    after it; ROOT is where the new system is mounted
#   boot-undo          puts the old boot files back (undo does, too)
#
# What changes in the pool (and is put back by undo):
#   zroot/ROOT   -> rpool/opensun-1      the old system, whole
#   zroot/home   -> rpool/export/home    the files, seen at /export/home
# "usr" stands alone because SunPort turns the usual spelling of system paths
# into /opt/opensun.
_u=usr
PATH=/$_u/sbin:/$_u/bin:/sbin
export PATH
LC_ALL=C
export LC_ALL
umask 022

me=install-target
pool=${INSTALL_TARGET_POOL:-rpool}   # another name only in tests
was=org.opensun:install-was             # NAME BOOTFS of the pool before "take"
ours=org.opensun:install-made           # on what the installer made
state=/var/run/opensun-install-target   # the old boot files

log() { echo "$me: $*" >&2; }
die() { log "$*"; exit 1; }
# Runs a command that has to work, and notes it.
must() { log "+ $*"; "$@" >&2 || die "failed: $*"; }
try() { log "+ $*"; "$@" >&2; }
get() { zfs get -H -p -o value "$1" "$2" 2>/dev/null; }
has() { zfs list -H -o name "$1" >/dev/null 2>&1; }

# ID NAME STATE DISK[,DISK] of the pools that are not in use
found() {
    zpool import 2>/dev/null | nawk '
        function out() { if (id != "") print id, name, state, (d == "" ? "-" : d) }
        $1 == "pool:" { out(); name = $2; id = ""; d = ""; c = 0 }
        $1 == "id:" { id = $2 }
        $1 == "state:" { state = $2 }
        $1 == "config:" { c = 1 }
        c && $1 ~ /^c[0-9].*d[0-9]/ { x = $1; sub(/[sp][0-9]+$/, "", x); d = d (d == "" ? "" : ",") x }
        END { out() }'
}

# Is pool $1 one of OpenSun OS 1? Prints "ROOT HOME", its two parts.
parts() {
    if has "$1/ROOT" && has "$1/home" && [ "$(get canmount "$1/home")" = on ]; then
        case $(zpool get -H -o value bootfs "$1") in
            "$1"/ROOT/*) echo "$1/ROOT $1/home"; return 0 ;;
        esac
    fi
    # an installation that stopped half way
    case $(get $was "$1") in
        ''|-) return 1 ;;
    esac
    set -- "$1" "$1/opensun-1" "$1/export/home"
    has "$2" || set -- "$1" "$1/ROOT" "$3"
    has "$3" || set -- "$1" "$2" "$1/home"
    has "$2" && has "$3" && echo "$2 $3"
}

list() {
    found | while read id name st disks; do
        case $st in ONLINE|DEGRADED) ;; *) continue ;; esac
        [ "$disks" != - ] || continue
        dir=$(mktemp -d /tmp/opensun-pool.XXXXXX) || exit 1
        t=opensun-look-$$
        # Reading only: nothing on the disk changes, not even the pool's name.
        if zpool import -f -N -o readonly=on -R "$dir" "$id" $t 2>/dev/null; then
            p=$(parts $t) && {
                home=${p#* }
                who=
                at=$(get mountpoint "$home")
                if zfs mount "$home" 2>/dev/null; then
                    for h in "$at"/*/; do
                        h=${h%/}; h=${h##*/}
                        case $h in '*'|lost+found|*[!a-z0-9_-]*) ;; *) who=$who${who:+,}$h ;; esac
                    done
                fi
                echo "$id $name $disks $(($(get available $t) / 1048576)) ${who:--}"
            }
            zpool export -f $t
        fi
        rmdir "$dir"/* "$dir" 2>/dev/null
    done
}

# Each file system below $1 that has a mount point of its own under /home
own_homes() {
    zfs get -H -r -t filesystem -s local -o name,value mountpoint "$1" | sed 1d
}

restore() {
    set -- $(get $was $pool)
    [ $# = 2 ] || die "$pool is not a pool that this installer took"
    bootfs=$2
    nawk -v p=$pool '$3 == "zfs" && ($1 == p || index($1, p "/") == 1) { print $2 }' /etc/mnttab | sort -r |
        while read dir; do try umount -f "$dir"; done
    for v in swap dump; do
        # With the mark there, the old system's own are inside opensun-1.
        [ "$(get $ours $pool/opensun-1)" = 1 ] && has $pool/$v || continue
        [ $v != swap ] || swap -d /dev/zvol/dsk/$pool/swap 2>/dev/null
        [ $v != dump ] || dumpadm -d none >/dev/null 2>&1
        must zfs destroy $pool/$v
    done
    if has $pool/opensun-1; then
        # Only what "take" made is removed: the mark is not inherited here.
        if has $pool/ROOT; then
            [ "$(zfs get -H -o source $ours $pool/ROOT)" = local ] || die "$pool/ROOT is not the installer's"
            must zfs destroy -r -f $pool/ROOT
        fi
        for v in swap dump; do
            ! has $pool/opensun-1/$v || must zfs rename $pool/opensun-1/$v $pool/$v
        done
        must zfs inherit $ours $pool/opensun-1
        must zfs rename $pool/opensun-1 $pool/ROOT
    fi
    if has $pool/export/home; then
        must zfs set mountpoint=/home $pool/export/home
        own_homes $pool/export/home | while read fs at; do
            case $at in */export/home/*) must zfs set mountpoint=/home/${at#*/export/home/} "$fs" ;; esac
        done || exit 1
        must zfs rename $pool/export/home $pool/home
    fi
    if has $pool/export && [ "$(zfs get -H -o source $ours $pool/export)" = local ]; then
        must zfs destroy $pool/export
    fi
    must zfs set mountpoint=none $pool
    must zfs set canmount=off $pool
    must zpool set bootfs="$bootfs" $pool
}

take() {
    id=$1 need=$2 login=$3
    case $id in ''|*[!0-9]*) die "bad pool $id" ;; esac
    case $need in ''|*[!0-9]*) die "bad size $need" ;; esac
    case $login in *[!a-z0-9_-]*|-*) die "bad login name" ;; esac
    zpool list $pool >/dev/null 2>&1 && die "there is a pool $pool already"
    must zpool import -f -N "$id" $pool
    name=$(cat "$state.name")
    trap 'undo' 0
    parts $pool >/dev/null || { trap - 0; zpool export $pool; rename_back "$id" "$name"; die "this pool has no OpenSun OS 1"; }
    case $(get $was $pool) in
        ''|-) ;;
        *)
            log "an installation stopped half way here: starting again"
            name=$(get $was $pool); name=${name%% *}
            restore ;;
    esac
    free=$(($(get available $pool) / 1048576))
    b=$(zpool get -H -o value bootfs $pool)
    must zfs set $was="$name $b" $pool
    [ $free -ge $need ] || die "$free MiB are free, $need are needed"
    must zfs rename $pool/ROOT $pool/opensun-1
    for v in swap dump; do
        ! has $pool/$v || must zfs rename $pool/$v $pool/opensun-1/$v
    done
    must zfs set $ours=1 $pool/opensun-1
    zfs list -H -r -t filesystem -o name $pool/opensun-1 | while read fs; do
        [ "$(get canmount "$fs")" != on ] || [ "$(get mountpoint "$fs")" = none ] || must zfs set canmount=noauto "$fs"
    done || exit 1
    # 1.0's pool takes only names in Unicode. The system's own files may have others.
    must zfs create -o canmount=off -o mountpoint=legacy -o normalization=none -o utf8only=off \
        -o xattr=on -o $ours=1 $pool/ROOT
    must zfs set mountpoint=/$pool $pool
    must zfs set canmount=on $pool
    must zfs mount $pool
    must zfs create -o canmount=noauto -o mountpoint=/export -o $ours=1 $pool/export
    must zfs set canmount=on $pool/export
    must zfs set mountpoint=/export/home $pool/home
    own_homes $pool/home | while read fs at; do
        case $at in /home/*) must zfs set mountpoint=/export/home/${at#/home/} "$fs" ;; esac
    done || exit 1
    must zfs rename $pool/home $pool/export/home
    must zfs set xattr=on $pool/export/home
    kind=new
    if [ -n "$login" ]; then
        dir=$(mktemp -d /tmp/opensun-home.XXXXXX) || exit 1
        fs=$pool/export/home
        sub=
        if has "$fs/$login"; then fs=$fs/$login kind=dataset; else kind=folder sub=/$login; fi
        at=$(get mountpoint $fs)
        must zfs set mountpoint="$dir" $fs
        must zfs mount $fs
        if [ -d "$dir$sub" ] && [ ! -h "$dir$sub" ]; then
            uid=$(ls -dn "$dir$sub" | nawk '{ print $3 }')
            kind="$kind $uid"
        else
            kind=new
        fi
        must zfs unmount $fs
        must zfs set mountpoint="$at" $fs
        rmdir "$dir"
    fi
    trap - 0
    echo "home $kind"
}

# Importing pool $1 under name $2 is what gives it that name.
rename_back() {
    must zpool import -f -N "$1" "$2"
    must zpool export "$2"
}

undo() {
    trap - 0
    [ -n "$(get $was $pool | grep ' ')" ] || die "nothing to put back"
    boot_undo
    id=$(zpool get -H -o value guid $pool)
    name=$(get $was $pool); name=${name%% *}
    cd /
    ( restore ) || { log "the pool could not be put back whole; its files are in $pool"; zpool export -f $pool; exit 1; }
    must zfs inherit $was $pool
    must zpool export -f $pool
    rename_back "$id" "$name"
    log "the pool $name is as it was"
}

finish() {
    for x in $pool $pool/ROOT $pool/export $pool/opensun-1; do
        has $x || continue
        zfs inherit $was $x
        zfs inherit $ours $x
    done
}

# DISK SLICE of the EFI system partition that installboot uses on each disk of
# the pool: the first one
esps() {
    zpool status $pool | nawk '$1 ~ /^c[0-9].*d[0-9]+(s[0-9]+)?$/ { x = $1; sub(/s[0-9]+$/, "", x); print x }' | sort -u |
    while read d; do
        prtvtoc -h "/dev/rdsk/${d}s0" 2>/dev/null > "$state.vtoc" || prtvtoc -h "/dev/rdsk/$d" > "$state.vtoc" 2>/dev/null
        s=$(nawk '$2 == 12 { print $1; exit }' "$state.vtoc")
        [ -n "$s" ] && echo "$d $s"
    done
}

# Runs "$1 DISK SLICE FOLDER" for each, with the partition mounted on FOLDER
each_esp() {
    bad=0
    esps > "$state.esps"
    while read d s; do
        dir=$(mktemp -d /tmp/opensun-esp.XXXXXX) || return 1
        if try mount -F pcfs "/dev/dsk/${d}s$s" "$dir"; then
            # By itself: whatever happens there, the partition is let go.
            ( "$1" "$d" "$s" "$dir" ) || bad=1
            try umount "$dir"
        fi
        rmdir "$dir"
    done < "$state.esps"
    return $bad
}

# Puts file $1 in the place of $2. installboot leaves its files read-only, so
# writing over them fails.
put() {
    must cp "$1" "$2.new"
    must rm -f "$2"
    must mv "$2.new" "$2"
}

# Any spelling of a path on FAT: in_dir FOLDER EFI Boot bootx64.efi
in_dir() {
    at=$1; shift
    for w; do
        n=$(ls -a "$at" 2>/dev/null | grep -i "^$w\$" | head -1)
        [ -n "$n" ] || return 1
        at=$at/$n
    done
    echo "$at"
}

save_boot() {
    f=$(in_dir "$3" EFI Boot bootx64.efi) || return 0
    # illumos's own, from an earlier installation: nothing to keep
    grep twiddle_divisor "$f" >/dev/null && return 0
    must mkdir -p "$3/EFI/OpenSun"
    # Kept on the partition, so that it is there for a person too.
    [ -f "$3/EFI/OpenSun/other.efi" ] || put "$f" "$3/EFI/OpenSun/other.efi"
    f=$(in_dir "$3" EFI Boot bootia32.efi) || return 0
    [ -f "$3/EFI/OpenSun/other32.efi" ] || put "$f" "$3/EFI/OpenSun/other32.efi"
}

# The other system's own loader, as the firmware starts it
other_loader() {
    for w in 'Microsoft Boot bootmgfw.efi' 'ubuntu shimx64.efi' 'debian shimx64.efi' 'fedora shimx64.efi' 'opensuse shim.efi' \
        'GRUB grubx64.efi' 'arch grubx64.efi' 'systemd systemd-bootx64.efi'; do
        in_dir "$1" EFI $w && return
    done
    in_dir "$1" EFI OpenSun other.efi
}

new_boot() {
    ours_efi=$(in_dir "$3" EFI Boot bootx64.efi) || { log "no boot loader on ${1}s$2"; return 1; }
    must mkdir -p "$3/EFI/OpenSun"
    put "$ours_efi" "$3/EFI/OpenSun/loader64.efi"
    if z=$(in_dir "$3" EFI zbm zfsbootmenu.efi) && [ -n "$(get $was $pool | grep ' ')" ]; then
        # The firmware's entry for OpenSun OS 1 names this file, and illumos
        # can't change such entries. So it starts the new system from here on.
        [ -f "$3/EFI/OpenSun/opensun-1.efi" ] || put "$z" "$3/EFI/OpenSun/opensun-1.efi"
        put "$ours_efi" "$z"
        return
    fi
    other=$(other_loader "$3") || return 0
    [ -d "$root/boot/conf.d" ] || must mkdir -p "$root/boot/conf.d"
    # The loader counts partitions from 1, and the disk it came from is most
    # often its first.
    echo "chain_disk=\"disk0p$(($2 + 1)):${other#"$3"}\"" > "$root/boot/conf.d/other-system"
    log "the boot menu offers ${other#"$3"}"
}

old_boot() {
    f=$(in_dir "$3" EFI OpenSun opensun-1.efi) && z=$(in_dir "$3" EFI zbm zfsbootmenu.efi) && put "$f" "$z"
    f=$(in_dir "$3" EFI OpenSun other.efi) && z=$(in_dir "$3" EFI Boot bootx64.efi) && {
        put "$f" "$z"
        if z=$(in_dir "$3" EFI Boot bootia32.efi); then
            if f=$(in_dir "$3" EFI OpenSun other32.efi); then put "$f" "$z"; else must rm -f "$z"; fi
        fi
    }
    try rm -rf "$3/EFI/OpenSun"
}

boot_undo() { [ ! -f "$state.boot" ] || { each_esp old_boot; rm -f "$state.boot"; }; }

case $1 in
    list) list ;;
    take)
        found | nawk -v id="$2" '$1 == id { print $2 }' > "$state.name"
        [ -s "$state.name" ] || die "there is no pool $2"
        take "$2" "$3" "$4" ;;
    undo) undo ;;
    done) finish ;;
    boot-undo) boot_undo ;;
    boot-before) : > "$state.boot"; each_esp save_boot ;;
    boot-after) root=$2; [ -d "$root/boot" ] || die "no system in $root"; each_esp new_boot ;;
    *) sed -n '5,19s/^# *//p' "$0"; exit 2 ;;
esac
