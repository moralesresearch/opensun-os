#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
# The disk service on four virtual disks. Runs in SunPort's after.sh place.
P=/opt/opensun; T=../disks-test; L=results/logs; V=/var/tmp/disks; mkdir -p $V $L
say() { echo "disks: $*"; }
[ -x $P/lib/opensun-diskd ] || { say "FAIL the service was not built"; exit 1; }
pkgin -y install py313-gobject3 >/dev/null 2>&1; pkg_info -e py313-gobject3
ldd -r $P/lib/opensun-diskd | grep -E 'not found|unres'

for u in messagebus polkitd; do
    getent group $u >/dev/null || groupadd $u; getent passwd $u >/dev/null || useradd -g $u -d / -s /bin/false $u; done
useradd -m -d $V/alice -s /bin/bash alice
chown root:messagebus $P/lib/dbus-daemon/dbus-daemon-launch-helper; chmod 4750 $P/lib/dbus-daemon/dbus-daemon-launch-helper
chown root:polkitd /etc/polkit-1/rules.d; chmod 750 /etc/polkit-1/rules.d

# Four disks, each of another size so that the test can tell them apart.
for n in 0 1 2 3; do mkfile -n $((512 + n))m $V/disk$n; lofiadm -l -a $V/disk$n; done
devfsadm; lofiadm; ls /dev/dsk | tr '\n' ' '

D=svc:/system/dbus:default
svccfg import /lib/svc/manifest/system/dbus.xml; svcadm disable -s $D; svcadm refresh $D; svcadm enable -s $D
svccfg import /lib/svc/manifest/system/polkit.xml; svccfg import /lib/svc/manifest/system/opensun-diskd.xml
sleep 12; svcs $D polkit opensun-diskd; svcs -xv opensun-diskd | head -12; ps -ef | grep -E 'dbus-daemon|polkitd|diskd' | grep -v grep
[ "$(svcs -H -o state opensun-diskd)" = online ] || { G_MESSAGES_DEBUG=all timeout 10 $P/lib/opensun-diskd 2>&1 | tail -20; svcadm clear opensun-diskd; sleep 3; }

timeout 1200 /opt/local/bin/python3.13 -I $T/test.py > $L/disks.log 2>&1; echo "test.py left with $?" >> $L/disks.log
cat $L/disks.log; cp /var/svc/log/system-opensun-diskd*.log $L/diskd.log; tail -40 $L/diskd.log; ls /var/cores /core* $V/core 2>/dev/null
pstack $(pgrep opensun-diskd) > $L/pstack.txt 2>&1; grep -c "disks: ok" $L/disks.log

# The window
W=$P/bin/palimpsest; [ -x $W ] || { say "FAIL the window was not built"; exit 1; }
ldd -r $W | grep -E 'not found|unres'
pkgin -y install xwd xdotool dejavu-ttf gnome-icon-theme >/dev/null 2>&1
export DISPLAY=:99 XDG_DATA_DIRS=$P/share:/opt/local/share PATH=$P/bin:$PATH
pgrep Xvfb >/dev/null || { Xvfb :99 -screen 0 1280x800x24 >/dev/null 2>&1 & sleep 3; }
shot() { /opt/local/bin/xwd -root -silent > $V/w.xwd && python3.13 xwd2png.py $V/w.xwd results/$1.png; }
zpool create -f movies mirror $(lofiadm | awk -v d=$V 'index($0, d "/disk2") || index($0, d "/disk3") {print $1}' | sed 's|/rdsk/|/dsk/|')
zpool status movies
timeout 100 dbus-run-session $W > $L/window.log 2>&1 & 
sleep 20; shot window; xdotool search --name . getwindowname 2>/dev/null | head
# down the list of disks
for n in 1 2 3 4 5 6; do xdotool mousemove 120 $((110 + 45 * n)) click 1; sleep 3; shot window-$n; done
head -40 $L/window.log

# The file manager's view of a USB-like volume: gvfs asks the service.
cat > $V/gio.sh <<'G'
d=$(lofiadm | awk -v f=/var/tmp/disks/disk0 '$2 == f {print $1}' | sed 's|/rdsk/|/dsk/|; s/p0$//')
i=${d##*/}; o=/org/freedesktop/UDisks2/block_devices/$i
c() { gdbus call --system -d org.freedesktop.UDisks2 "$@"; }
c -o $o -m org.freedesktop.UDisks2.Block.Format dos '{}'
c -o $o -m org.freedesktop.UDisks2.PartitionTable.CreatePartition 1048576 209715200 0x0c '' '{}'; sleep 2
c -o ${o}p1 -m org.freedesktop.UDisks2.Block.Format vfat "{'label': <'STICK'>}"; sleep 3
export GIO_EXTRA_MODULES=/opt/opensun/lib/gio/modules; gio mount -li > /var/tmp/disks/gio-before 2>&1; cat /var/tmp/disks/gio-before
timeout 60 gio mount -d ${d}p1; sleep 2; gio mount -l; mount -v | grep media
echo hi > /media/STICK/hi.txt && gio list file:///media/STICK
echo gone > /var/tmp/disks/t.txt; gio trash /var/tmp/disks/t.txt; gio list trash:///
timeout 60 gio mount -u file:///media/STICK; mount -v | grep media; echo "left: $(gio mount -l | grep -c 'Mount.*STICK')"
G
timeout 300 dbus-run-session bash $V/gio.sh > $L/gio.log 2>&1; cat $L/gio.log
grep -q 'Volume.*STICK' $V/gio-before && say "ok the file manager sees the volume" || say "FAIL the file manager does not see the volume"
grep -q '^hi.txt' $L/gio.log && say "ok the file manager mounts it" || say "FAIL the file manager does not mount it"
grep -q '^left: 0' $L/gio.log && say "ok ... and unmounts it" || say "FAIL ... nor unmounts it"
! grep 'disks: FAIL' $L/disks.log
