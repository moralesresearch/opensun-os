#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
# One-off questions for the OmniOS machine.
pkgin -y install nodejs > /dev/null 2>&1
cat > /tmp/node <<'N'
#!/bin/sh
LD_PRELOAD_64=libumem.so.1 UMEM_OPTIONS=backend=mmap exec /opt/local/bin/node "$@"
N
chmod +x /tmp/node
for n in 1 2 3 4 5 6 7 8 9 10; do /tmp/node -e 'console.log(1)' 2>&1 | tail -1; done
cat > /tmp/a.js <<'N'
const o = {}; for (let i = 0; i < 3e6; i++) o['k' + i % 5e5] = new Array(20).fill(i);
const m = new WebAssembly.Module(new Uint8Array([0, 97, 115, 109, 1, 0, 0, 0]));
const r = require('child_process').execFileSync(process.execPath, ['-e', 'console.log(2)']).toString();
console.log('big, wasm and a child:', Object.keys(o).length, r);
N
/tmp/node /tmp/a.js 2>&1 | tail -5
