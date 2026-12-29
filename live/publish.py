#!/usr/bin/env python3
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
"""The packages repository's ips/proto2ips.py, for a test image on OpenIndiana's
base system, which stands in until 2.0 has its own. That system names its
packages differently, so only what ours need from each other is kept, and it
has its own message bus at the paths of ours.

  publish.py PACKAGES_REPO [proto2ips's options]
"""
import re, sys
sys.path.insert(0, sys.argv.pop(1) + '/ips')
import proto2ips as p

OURS = re.compile(r'fmri=(?:pkg:/+)?(?:opensun-os/)?(?:desktop/|pkgsrc/|editor/pico|shell/bash-completion)')
manifest, add_needs = p.Package.manifest, p.Package.add_needs


def own_bus_only_in_opt(self):
    manifest(self)
    if self.name != 'desktop/dbus-daemon':
        return
    for end in ('.p5m', '.dep'):
        lines = open(self.base + end).read().splitlines(1)
        with open(self.base + end, 'w') as f:
            f.writelines(l for l in lines if not re.search(r'\bpath=(?!opt/)', l) and not re.match(r'(user|group) ', l))


def only_ours(self, known):
    add_needs(self, known)
    res = self.base + '.dep.res'
    lines = open(res).read().splitlines(1)
    with open(res, 'w') as f:
        f.writelines(l for l in lines if not l.startswith('depend ') or OURS.search(l))


p.Package.manifest, p.Package.add_needs = own_bus_only_in_opt, only_ours
p.main()
