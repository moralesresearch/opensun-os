#!/bin/bash
# Checks what gets rebuilt, with three toy packages (c needs b, b needs a, d
# stands alone). Runs on Linux too, as root: test_build.sh
set -e
here=$(cd "$(dirname "$0")" && pwd); t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
mkdir -p "$t"/{bin,recipes,ours}
for x in tar sed patch make; do command -v g$x >/dev/null || ln -s "$(command -v $x)" "$t/bin/g$x"; done
for x in pkgin pkg_info; do command -v $x >/dev/null || { printf '#!/bin/sh\nexit 0\n' > "$t/bin/$x"; chmod +x "$t/bin/$x"; }; done
export PATH="$t/bin:$PATH"
recipe() {
    mkdir -p "$t/recipes/$1"
    printf 'pkgname=%s\npkgver=1\npkgrel=1\npkgdesc=toy\nurl=x\nlicense=(MIT)\narch=(any)\ndepends=(%s)\nprepare() { mkdir -p "$srcdir/s"; echo one > "$srcdir/s/f"; }\npackage() { install -D "$srcdir/s/f" "$pkgdir/usr/share/toy/%s"; }\n' "$1" "$2" "$1" > "$t/recipes/$1/PKGBUILD"
}
recipe toy-a ''; recipe toy-b toy-a; recipe toy-c toy-b; recipe toy-d ''
expect() {  # what a run must build; the rest must come from the store
    python3 "$here/sunport.py" --recipes "$t/recipes" --ours "$t/ours" --out "$t/out" --store "$t/store" --cache toy-c toy-d > "$t/log" 2>&1 || { cat "$t/log"; exit 1; }
    got=$(python3 -c "import json;print(*[r['name'][-1] for r in json.load(open('$t/out/results.json')) if not r.get('cached') and r['status'] in ('untouched','auto','patched')])")
    [ "$got" = "$1" ] || { cat "$t/log"; echo "$2: built '$got', expected '$1'"; exit 1; }
    echo "ok: $2"
}
expect 'a b c d' 'first run builds everything, in order'
expect '' 'nothing changed, nothing built'
sed -i 's/pkgrel=1/pkgrel=2/' "$t/recipes/toy-b/PKGBUILD"
expect 'b c' 'a changed package and what needs it'
mkdir -p "$t/ours/toy-a/patches"; printf '# file: f\ns/one/two/\n' > "$t/ours/toy-a/patches/1.sed"
expect 'a b c' 'a new patch'
[ "$(tar xzOf "$t"/store/toy-a-*.tgz ./opt/opensun/share/toy/toy-a)" = two ] || { echo 'patch not in the package'; exit 1; }
mkdir -p "$t/ours/toy-d"; sed 's/pkgver=1/pkgver=2/' "$t/recipes/toy-d/PKGBUILD" > "$t/ours/toy-d/PKGBUILD"
expect 'd' 'our recipe replaces the imported one'
printf 'package() { false; }\n' >> "$t/recipes/toy-a/PKGBUILD"
expect 'b c' 'what needs a broken package is tried without it'
python3 - "$t/store/index.json" <<'P'
import json, sys
names = [p['name'] for p in json.load(open(sys.argv[1]))]
assert names == ['toy-d'], names
print('ok: only complete packages are handed over')
P
rm -rf /opt/opensun/share/toy
