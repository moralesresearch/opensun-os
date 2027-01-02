#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
# Makes the live image with Caiman's distro_const. Runs in SunPort's after.sh
# place: our packages are in cache/ and installed here.
here=$(cd "$(dirname "$0")" && pwd); top=$(dirname "$here"); cd "$top"
say() { echo; echo "live: ##### $(date +%T) $*"; }
die() { echo "live: FAILED: $*"; exit 1; }
W=/var/tmp/live; mkdir -p $W out
P=/opt/opensun/lib/caiman; S=$P/image-tools; [ -d "$S/cmd/distro_const" ] || die "Caiman's image tools"

say "repository"
cp live/actions/*.p5m packages/ips/actions/
pkgin -y install gtar-base $(python3.13 - <<'X'
import glob, json
print(*sorted({d['name'] for f in glob.glob('sunport/cache/*-*.json') for d in json.load(open(f))['runtime']['pkgsrc']}))
X
) dejavu-ttf gnome-icon-theme fontconfig > $W/pkgin.log 2>&1 || { tail $W/pkgin.log; die pkgin; }
PY=/usr/bin/python3.13
"$PY" live/publish.py packages --repo $W/repo --work $W/work --unreviewed --extra dejavu-ttf gnome-icon-theme fontconfig -- sunport/cache > out/publish.log 2>&1 || { tail -40 out/publish.log; die publish; }
grep -v '^  pkgsrc/' out/publish.log | tail -20
rm -rf $W/work; du -sh $W/repo; df -h / | tail -1

say "distro_const"
pkg install -q media/cdrtools || die cdrtools
D=/usr/share/distro_const; mkdir -p $D/text_install $D/loader
C=$S/cmd/distro_const
cp $C/*.xml $C/*.rng $C/finalizer_*.py $C/utils/* $D/; cp $C/text_install/* $D/text_install/; cp $C/loader/*.local $D/loader/
mkdir -p /usr/share/lib/xml/rng; cp $S/lib/install_utils/*.rng /usr/share/lib/xml/rng/ || die "schema"
cp live/opensun_image_mod $D/
# OpenIndiana's programs and libraries do not run on this system's kernel.
sed -i -e 's|^SVCCFG_CMD=.*|SVCCFG_CMD=/usr/sbin/svccfg|' -e '/^export LD_LIBRARY_PATH=/d' $D/boot_archive_configure
sed -i -e 's|LD_LIBRARY_PATH=${PKG_IMG_PATH}/usr/lib ||' -e 's|\$TIME ${PKG_IMG_PATH}/*${LOFIADM}|$TIME ${LOFIADM}|' $D/post_boot_archive_pkg_image_mod
! grep LD_LIBRARY_PATH $D/boot_archive_configure $D/post_boot_archive_pkg_image_mod && [ $(grep -cF '$TIME ${LOFIADM}' $D/post_boot_archive_pkg_image_mod) = 2 ] || die "the image's own programs"
# What the steps call: 7za as "a -tgzip -mx=9 OUT IN", and etdump for USB sticks.
[ -x /usr/bin/7za ] || { printf '#!/bin/sh\nexec /usr/bin/gzip -9 -c "$5" > "$4"\n' > /usr/bin/7za; chmod 755 /usr/bin/7za; }
[ -x /usr/bin/etdump ] || pkg install -q $(pkg search -Ho pkg.name path:/usr/bin/etdump | head -1)
for t in digest fiocompress:sbin etdump mkisofs uuidgen ed; do f=/usr/${t#*:}/${t%:*}; [ $t != ${t%:*} ] || f=/usr/bin/$t; [ -x $f ] || echo "live: no $f"; done
mkdir -p $P/osol_install/distro_const; cp $C/{__init__,dc_checkpoint,dc_defs,dc_ti,dc_utils,ValidatorModule,DefaultsModule}.py $P/osol_install/distro_const/
for t in ManifestRead ManifestServ; do cp $S/cmd/install-tools/$t.py /usr/bin/$t; done
cp $C/distro_const.py /usr/bin/distro_const; cp $S/cmd/install-tools/usb{gen,copy} /usr/bin/
# Python: our modules' folder, and nothing that 3.13 no longer has.
for f in $(grep -lE '^#! ?/.*python' $D/* $P/osol_install/distro_const/* /usr/bin/distro_const /usr/bin/Manifest{Read,Serv}); do
    grep -q "$P" $f && sed -i '1s|.*|#!/opt/local/bin/python3.13|' $f ||
        sed -i "1c\\
#!/opt/local/bin/python3.13\\
import sys\\
sys.path.insert(0, '$P')" $f
done
sed -i -e '/^import six$/d' -e 's/six\.itervalues(\([^)]*\))/\1.values()/' $D/*.py $P/osol_install/distro_const/*.py $P/osol_install/*.py
sed -i 's/^import crypt$/from osol_install import libc_crypt as crypt/' $D/*.py $P/osol_install/distro_const/*.py
chmod 755 $D/*.py $D/opensun_image_mod /usr/bin/{distro_const,ManifestRead,ManifestServ,usbgen,usbcopy}; for f in $C/utils/*; do chmod 755 $D/$(basename $f); done
"$PY" - $C/slim_cd/slimcd_live.xml > $D/opensun_live.xml <<'X'
import re, sys
s = open(sys.argv[1]).read()
for n in ('application/graphical-login/gdm', 'application/opengl/ogl-select'):
    s = re.sub(rf"  <service name='{n}'.*?</service>\n", '', s, flags=re.S)
s = s.replace('</service_bundle>', """  <!-- Its lists are on the image already. -->
  <service name='application/opensun/desktop-cache' version='1' type='service'>
    <instance name='default' enabled='false'/>
  </service>
</service_bundle>""")
print(s)
X
"$PY" live/make_manifest.py $C/text_install/text_mode_x86_minimal.xml file://$W/repo $(pkgrepo -s $W/repo list -H | awk '{print $2}' | sort -u | grep -v '^pkgsrc/') > out/opensun.xml || die manifest
grep '<pkg name' out/opensun.xml | wc -l
export PATH=/usr/bin:/usr/sbin:/sbin
say "build"
for f in /usr/lib/python3*/vendor-packages/pkg/catalog.py; do "$PY" live/pkg_signature.py $f || die "pkg's signature check"; done
# While OpenIndiana publishes, the parts of its package list can be of
# different ages for some minutes.
for i in 1 2 3 4 5 6; do
    rm -rf $W/try; pkg image-create -F -p openindiana.org=https://pkg.openindiana.org/hipster $W/try && break
    [ $i != 6 ] || die "OpenIndiana's package list"; sleep 300
done; rm -rf $W/try
distro_const build out/opensun.xml > out/dc.log 2>&1; rc=$?; echo "distro_const: $rc"
tail -60 out/dc.log
cp /rpool/dc/logs/* out/ 2>/dev/null; ls -l /rpool/dc /rpool/dc/media /rpool/dc/build_data 2>&1 | head -40; df -h / | tail -1
[ $rc = 0 ] || { for l in out/detail*; do echo "== $l"; tail -80 $l; done; exit 0; }
cp /rpool/dc/media/*.iso out/opensun.iso && say "IMAGE MADE: $(ls -l out/opensun.iso)"
