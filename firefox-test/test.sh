#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
# Starts Firefox on a virtual screen, as an ordinary user.
say() { echo "firefox: $*"; }
P=/opt/opensun; V=/var/tmp/fx; mkdir -p $V/fb out; chmod 1777 $V $V/fb
export PATH=/opt/local/gcc13/bin:/opt/local/bin:/opt/local/sbin:/usr/bin:/usr/sbin:/sbin
pkgin -y update >/dev/null
pkgin -y install $(python3.13 -c "import glob, json; print(*sorted({d['name'] for f in glob.glob('built/*-*.json') for d in json.load(open(f))['runtime']['pkgsrc']}))") \
    modular-xorg-server modular-xorg-xvfb xdotool dejavu-ttf fontconfig dbus gcc13 > out/pkgin.log 2>&1 || tail out/pkgin.log
pkg install -q build-essential; gcc --version | head -1
for f in built/firefox-*.tgz; do gzcat $f | (cd / && gtar xf - 2>/dev/null || tar xf -); done
B=$(ls $P/lib/firefox*/firefox | head -1); say "$B $(du -sh $(dirname $B) | cut -f1)"
ldd -r $B $(dirname $B)/*.so 2>&1 | grep -E 'not found|not referenced' | awk '{print $NF, $(NF-1)}' | sort | uniq -c | sort -rn | head -30
key=$(echo $P/lib/firefox/gmp-clearkey/*/libclearkey.so); old=$(/usr/bin/elfedit -r -o simple -e dyn:runpath "$key"); echo "= had: $old"
/usr/bin/elfedit -e "dyn:runpath \$ORIGIN/../..${old:+:$old}" "$key"; echo "= elfedit $?"; /usr/bin/elfdump -d $key | grep -i path; ldd $key | grep -c 'not found'
useradd -m -d $V/eva -s /bin/bash eva; u() { su - eva -c "export PATH=$P/bin:/opt/local/bin:/usr/bin DISPLAY=:7 HOME=$V/eva; $1"; }
coreadm -g /var/tmp/fx/core.%f.%p -e global -d process; coreadm | tail -3
u "firefox --version"; say "version: $?"
if [ -f firefox-test/low.c ]; then
    gcc -m64 -shared -fPIC -O2 -Wall -Ifirefox-test -o $V/low.so firefox-test/low.c && chmod 755 $V/low.so; LOW="LD_PRELOAD_64=$V/low.so "
fi
[ -z "$LOW" ] || { mv $B $B-bin; printf '#!/bin/sh\n%sexec %s-bin "$@"\n' "$LOW" "$B" > $B; chmod 755 $B; chmod 755 $V; }
