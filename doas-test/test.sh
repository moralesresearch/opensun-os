#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
# doas on illumos: who may become root, and what is left of who asked. Runs in
# SunPort's after.sh place.
P=/opt/opensun; T=../doas-test
[ -x $P/bin/doas ] || { echo "doas: FAILED to build"; exit 1; }
chown root:root $P/bin/doas /etc/doas.conf; chmod 4555 $P/bin/doas; chmod 400 /etc/doas.conf
ls -l $P/bin/{doas,sudo} /etc/doas.conf; ldd $P/bin/doas; ldd -r $P/bin/doas | grep 'not found'; getent group sysadmin
for u in alice bob carol dave; do useradd -m -d /var/tmp/$u -s /bin/bash $u; done
usermod -G sysadmin alice; usermod -G sysadmin carol
h=$(openssl passwd -5 'Correct-Horse-7')
# illumos sed has no \| in patterns. dave has no password, like the live user.
sed "s|^alice:[^:]*:|alice:$h:|; s|^bob:[^:]*:|bob:$h:|; s|^carol:[^:]*:|carol::|; s|^dave:[^:]*:|dave:NP:|" /etc/shadow > /var/tmp/sh; cat /var/tmp/sh > /etc/shadow; rm /var/tmp/sh
printf 'auth.debug;authpriv.debug\t/var/log/auth-test\n' >> /etc/syslog.conf; touch /var/log/auth-test
for i in default rsyslog; do svcadm restart svc:/system/system-log:$i 2>/dev/null; done; sleep 2
python3.13 $T/test.py; rc=$?
sleep 1; tail -30 /var/log/auth-test
exit $rc
