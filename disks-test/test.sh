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

timeout 1200 /opt/local/bin/python3.13 -I $T/test.py > $L/disks.txt 2>&1; echo "test.py left with $?" >> $L/disks.txt
cat $L/disks.txt; cp /var/svc/log/system-opensun-diskd*.log $L/diskd.log; tail -40 $L/diskd.log; ls /var/cores /core* $V/core 2>/dev/null
pstack $(pgrep opensun-diskd) > $L/pstack.txt 2>&1; grep -c 'disks: ok' $L/disks.txt; ! grep 'disks: FAIL' $L/disks.txt
