#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
# Starts Firefox on a virtual screen, as an ordinary user.
say() { echo "firefox: $*"; }
P=/opt/opensun; V=/var/tmp/fx; mkdir -p $V/fb out; chmod 1777 $V $V/fb
export PATH=/opt/local/bin:/opt/local/sbin:/usr/bin:/usr/sbin:/sbin
pkgin -y update >/dev/null
pkgin -y install $(python3.13 -c "import glob, json; print(*sorted({d['name'] for f in glob.glob('built/*-*.json') for d in json.load(open(f))['runtime']['pkgsrc']}))") \
    modular-xorg-server modular-xorg-xvfb xdotool dejavu-ttf fontconfig dbus > out/pkgin.log 2>&1 || tail out/pkgin.log
for f in built/firefox-*.tgz; do gzcat $f | (cd / && gtar xf - 2>/dev/null || tar xf -); done
B=$(ls $P/lib/firefox*/firefox | head -1); say "$B $(du -sh $(dirname $B) | cut -f1)"
ldd -r $B $(dirname $B)/*.so 2>&1 | grep -E 'not found|not referenced' | awk '{print $NF, $(NF-1)}' | sort | uniq -c | sort -rn | head -30
useradd -m -d $V/eva -s /bin/bash eva; u() { su - eva -c "export PATH=$P/bin:/opt/local/bin:/usr/bin DISPLAY=:7 HOME=$V/eva; $1"; }
coreadm -g /var/tmp/fx/core.%f.%p -e global -d process; coreadm | tail -3
u "firefox --version"; say "version: $?"
Xvfb :7 -screen 0 1280x900x24 -fbdir $V/fb > out/xvfb.log 2>&1 & X=$!
sleep 4
cat > $V/page.html <<'H'
<!doctype html><meta charset=utf-8><title>waiting</title><h1>OpenSun OS</h1><canvas id=c width=300 height=80></canvas><p id=p>no script</p><script>
let r = [];
const wasm = new Uint8Array([0,97,115,109,1,0,0,0,1,7,1,96,2,127,127,1,127,3,2,1,0,7,7,1,3,97,100,100,0,0,10,9,1,7,0,32,0,32,1,106,11]);
(async () => {
  let n = 0; for (let i = 0; i < 2e8; i++) n = (n + i) | 0; r.push('loop ' + n);
  r.push('wasm ' + (await WebAssembly.instantiate(wasm)).instance.exports.add(40, 2));
  let g = c.getContext('2d'); g.fillStyle = 'purple'; g.fillRect(0, 0, 300, 80); r.push('canvas ' + g.getImageData(1, 1, 1, 1).data);
  let w = new Worker(URL.createObjectURL(new Blob(['postMessage("worker ok")']))); r.push(await new Promise(f => w.onmessage = e => f(e.data)));
  let a = new AudioContext(); r.push('audio ' + a.state); let o = new OfflineAudioContext(1, 100, 44100); r.push('offline audio ' + (await o.startRendering()).length);
  await new Promise(f => { let q = indexedDB.open('x'); q.onsuccess = f; q.onerror = f }); r.push('storage');
  let x = await fetch('/tell?' + encodeURIComponent(r.join('; '))); p.textContent = r.join('; ');
})().catch(e => fetch('/tell?' + encodeURIComponent('ERROR ' + e + ' after ' + r.join('; '))));
</script>
H
(cd $V && python3.13 -m http.server 8077 --bind 127.0.0.1) > out/server.log 2>&1 & S=$!
u "firefox --no-remote --profile $V/eva/p http://127.0.0.1:8077/page.html" > out/firefox.log 2>&1 &
(mkdir -p $V/eva/p; chown eva $V/eva/p)
sleep 75; python3.13 sunport/xwd2png.py $V/fb/Xvfb_screen0 out/firefox-page.png
ps -u eva -o pid,vsz,rss,args | cut -c1-160
grep tell out/server.log | head -3; grep -q 'tell?loop.*storage' out/server.log && say "ok: the page ran" || say "NOT OK: the page"
w=$(DISPLAY=:7 xdotool search --onlyvisible --class firefox | tail -1); DISPLAY=:7 xdotool key ctrl+l; sleep 1; DISPLAY=:7 xdotool type 'https://example.com'; DISPLAY=:7 xdotool key Return; sleep 20
python3.13 sunport/xwd2png.py $V/fb/Xvfb_screen0 out/firefox-https.png
pkill -u eva -TERM -f firefox; sleep 8; pgrep -u eva -fl firefox && say "NOT OK: it does not stop"; tail -40 out/firefox.log
for c in $V/core.*; do [ -f $c ] && { echo "--- $c"; pargs $c | head -8; pstack $c | cut -c1-400 > out/$(basename $c).log
    u=$(pstack $c | sed -n 's/.*call_user_handler (b, [0-9a-f]*, \([0-9a-f]*\)).*/\1/p' | head -1); echo "context $u"
    printf '%s::print ucontext_t uc_mcontext.gregs | =K\n%s+40,1c/nap\n' $u $u | mdb $c 2>&1 | head -60
    F=_ZN2js20NewFunctionWithProtoEP9JSContextPFbS1_jPN2JS5ValueEEjNS_13FunctionFlagsENS2_6HandleIP8JSObjectEENS8_IP6JSAtomEESB_NS_2gc9AllocKindENS_13NewObjectKindE
    printf '%s::dis\n' $F | mdb $c 2>&1 | sed "s/libxul.so.$F//" | cut -c1-200; }; done; kill $S $X
