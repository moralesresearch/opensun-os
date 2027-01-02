#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
# One-off questions for the OmniOS machine.
pkgin -y install nodejs > /dev/null 2>&1
t() { echo "--- $*"; "$@" 2>&1 | tail -8; echo "= ${PIPESTATUS[0]}"; }
t node --version
t node -e 'console.log(1)'
t node --jitless -e 'console.log(1)'
t node --max-old-space-size=2048 -e 'console.log(1)'
t node --v8-pool-size=0 -e 'console.log(1)'
t node --no-node-snapshot -e 'console.log(1)'
t env UV_THREADPOOL_SIZE=1 node -e 'console.log(1)'
truss -f -o /tmp/t node -e 'console.log(1)' > /dev/null 2>&1; tail -60 /tmp/t
cd /tmp; coreadm -p /tmp/core.%p; node -e 1; mdb -e '::stack' /tmp/core.* | head -40; pstack /tmp/core.* | head -60
ulimit -a; swap -lh; swap -sh; psrinfo | wc -l
