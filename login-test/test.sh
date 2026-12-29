#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
# Signs in at the login screen on a virtual display: with the right password,
# a wrong one, and an account that has none. Runs in SunPort's after.sh place.
P=/opt/opensun; T=../login-test; L=results/logs; V=/var/tmp/login; mkdir -p $V; chmod 1777 $V
pkgin -y install xdotool consolekit dejavu-ttf xterm >/dev/null 2>&1; pkg_info -e xdotool consolekit
say() { echo "login: $*"; }

printf 'auth.debug;authpriv.debug\t/var/log/auth-test\n' >> /etc/syslog.conf; touch /var/log/auth-test /etc/pam_debug; for i in default rsyslog; do svcadm restart svc:/system/system-log:$i; done; svcs -a | grep system-log
ldd -r $P/lib/security/pam_gnome_keyring.so 2>&1 | tail -15; ls -l $P/bin/gnome-keyring-daemon $P/lib/security; fc-list | grep -c .

# What the packages' install step does on a real system.
for u in messagebus polkitd lightdm; do
    getent group $u >/dev/null || groupadd $u; getent passwd $u >/dev/null || useradd -g $u -d / -s /bin/false $u; done
usermod -d /var/lib/lightdm lightdm; mkdir -p /var/lib/lightdm /var/lib/lightdm-data /var/log/lightdm /var/cache/lightdm; chown lightdm:lightdm /var/lib/lightdm /var/lib/lightdm-data
chown root:messagebus $P/lib/dbus-daemon/dbus-daemon-launch-helper; chmod 4750 $P/lib/dbus-daemon/dbus-daemon-launch-helper
chown root:polkitd /etc/polkit-1/rules.d; chmod 750 /etc/polkit-1/rules.d
sed "s|/usr/|$P/|g; s|$P/bin:|$P/bin:/usr/bin:|" $T/lightdm-greeter-session > $P/bin/lightdm-greeter-session; chmod 755 $P/bin/lightdm-greeter-session
mkdir -p /etc/lightdm/lightdm.conf.d; sed "s|/usr/|$P/|" $T/lightdm-pam.conf > /etc/lightdm/pam.conf; cp $T/50-opensun.conf /etc/lightdm/lightdm.conf.d/
cat /etc/pam.conf 2>/dev/null | grep -v '^#' | grep other
svccfg import /lib/svc/manifest/system/dbus.xml
svccfg import /lib/svc/manifest/application/graphical-login/lightdm.xml
for m in /opt/local/lib/svc/manifest/{dbus,consolekit}.xml; do ls -l $m; done
# OmniOS has a dbus service of the same name, for its HAL.
D=svc:/system/dbus:default; svcprop -p start/exec -p start/user $D; svcadm disable -s $D; svcadm refresh $D; svcadm enable -s $D; svccfg import /lib/svc/manifest/system/polkit.xml
sleep 10; ps -ef | grep -E 'dbus-daemon|polkitd' | grep -v grep; svcs $D polkit; svcs -xv polkit 2>&1 | head -20
[ "$(svcs -H -o state polkit)" = online ] || { (timeout 5 $P/lib/polkit-1/polkitd -r 2>&1; echo "polkitd left with $?") | head -20; tail -5 /var/adm/messages; svcadm clear polkit; sleep 5; }
bus() { gdbus call --system -d org.freedesktop.DBus -o / -m "org.freedesktop.DBus.$@" 2>&1; }
say "system bus: $(bus ListNames | cut -c1-300)"
say "can start: $(bus ListActivatableNames | tr ',' '\n' | grep -iE 'polkit|consolekit' | tr '\n' ' ')"
$P/bin/pkaction 2>&1 | head -5
$P/bin/pkcheck --action-id org.freedesktop.policykit.exec --process $$; say "root may act: $?"
gdbus call --system -d org.freedesktop.ConsoleKit -o /org/freedesktop/ConsoleKit/Manager -m org.freedesktop.ConsoleKit.Manager.GetSeats 2>&1; ps -ef | grep console-kit | grep -v grep

# People: one with a password, one without.
useradd -m -d $V/alice -s /bin/bash alice; useradd -m -d $V/bob -s /bin/bash bob
h=$(openssl passwd -5 'Correct-Horse-7'); sed "s|^alice:[^:]*:|alice:$h:|; s|^bob:[^:]*:|bob::|" /etc/shadow > $V/shadow; cat $V/shadow > /etc/shadow; rm $V/shadow
grep -E '^(alice|bob)' /etc/shadow | cut -c1-12

svcadm enable -s graphical-login/lightdm; sleep 3; svcadm disable -s graphical-login/lightdm; svcadm clear graphical-login/lightdm; svcadm disable -s graphical-login/lightdm; ls -l /etc/pam.conf; tail -14 /etc/pam.conf
gcc -m64 -o $V/pamtest $T/pamtest.c -lpam && { sleep 1; $V/pamtest alice 'Correct-Horse-7'; ps -ef | grep keyring | grep -v grep; pkill gnome-keyring
truss -f -o $V/truss -t open,openat,execve,fork1,forksys,vfork,setuid,setgid,exit,_exit,write $V/pamtest alice 'Correct-Horse-7' >/dev/null; pkill gnome-keyring; grep -vE 'locale|zoneinfo' $V/truss | tail -120 > $L/truss.log; grep -nE 'pam_gnome|execve|Err#' $V/truss | tail -30; }
tail -40 /var/log/auth-test; rm -rf $V/alice/.local/share/keyrings

cat > $V/xserver <<'X'
#!/bin/bash
# LightDM's X command, without what only a real screen takes.
a=(); while [ $# -gt 0 ]; do case $1 in -seat) shift ;; vt*|-novtswitch|-nolisten|tcp|-keeptty) ;; *) a+=("$1") ;; esac; shift; done
exec Xvfb "${a[@]}" -screen 0 1024x768x24 -fbdir /var/tmp/login/fb
X
cat > $V/session <<'X'
#!/bin/bash
eval "$(dbus-launch --sh-syntax)"; export DBUS_SESSION_BUS_ADDRESS
{ gnome-keyring-daemon --start --components=secrets,pkcs11; sleep 2
  gdbus call --session -d org.freedesktop.secrets -o /org/freedesktop/secrets/collection/login -m org.freedesktop.DBus.Properties.Get org.freedesktop.Secret.Collection Locked
  id; echo "XDG=$XDG_DATA_DIRS PATH=$PATH"; echo "keyring: $GNOME_KEYRING_CONTROL $SSH_AUTH_SOCK"
  ps -u $LOGNAME -o args | grep -i keyring | grep -v grep; ls -l $HOME/.local/share/keyrings $HOME/.gnome2/keyrings 2>&1; ck-list-sessions 2>&1 | head -12; } > /var/tmp/login/in.$LOGNAME 2>&1
xterm & sleep 25
X
mkdir -p $V/fb $P/share/xsessions; chmod 755 $V/xserver $V/session
printf '[Desktop Entry]\nName=Test\nExec=%s/session\nType=Application\n' $V > $P/share/xsessions/test.desktop || { mkdir -p $P/share/xsessions; printf '[Desktop Entry]\nName=Test\nExec=%s/session\nType=Application\n' $V > $P/share/xsessions/test.desktop; }
printf '[LightDM]\nlogind-check-graphical=false\n[Seat:*]\nxserver-command=%s/xserver\nuser-session=test\ngreeter-hide-users=true\nallow-guest=false\n' $V > /etc/lightdm/lightdm.conf.d/99-test.conf
export XAUTHORITY=/var/run/lightdm/root/:0 DISPLAY=:0
shot() { python3 xwd2png.py $V/fb/Xvfb_screen0 results/$1.png || ls -l $V/fb; }
start() { svcadm disable -s graphical-login/lightdm; pkill Xvfb; sleep 2; svcadm enable graphical-login/lightdm; sleep 15; }
try() {  # NAME USER PASSWORD
    start; rm -f $V/in.$2; shot $1-before
    xdotool type --delay 80 "$2"; xdotool key Return; sleep 4
    [ -z "$3" ] || xdotool type --delay 80 "$3"
    xdotool key Return; sleep 12; shot $1-after
    if [ -f $V/in.$2 ]; then say "$1: signed in"; cat $V/in.$2; else say "$1: refused"; fi; }
ls -la /var/run/lightdm 2>&1 | head
svcadm refresh $D; sleep 1; ps -ef | grep -E "dbus-daemon --sys|console-kit" | grep -v grep
pkaction | grep -i consolekit
try right-password alice 'Correct-Horse-7'
try wrong-password alice 'not-it'
try no-password bob ''
svcs -xv graphical-login/lightdm | head
cp /var/log/lightdm/*.log $L/ 2>/dev/null; cp /var/svc/log/*lightdm*.log $L/svc-lightdm.log; cp /var/svc/log/system-dbus*.log $L/svc-dbus.log; cp /var/svc/log/system-polkit*.log $L/svc-polkit.log
grep -iE 'keyring|gkr|load|open|error' /var/log/auth-test | head -60; cp /var/log/auth-test $L/; tail -30 /var/log/lightdm/lightdm.log; ls -l /var/log/lightdm; tail -20 /var/log/lightdm/seat0-greeter.log; tail -20 /var/adm/messages
svcadm disable -s graphical-login/lightdm
