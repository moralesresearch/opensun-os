#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
# Does pkg accept OpenIndiana's package list with live/pkg_signature.py, and
# still refuse one that was changed?
echo "--- start"
for f in /usr/lib/python3*/vendor-packages/pkg/catalog.py; do python3.13 live/pkg_signature.py $f || /usr/bin/python3.13 live/pkg_signature.py $f; grep -c _file_signatures $f; done
U=https://pkg.openindiana.org/hipster
pkg image-create -F -p openindiana.org=$U /var/tmp/im; echo "= OpenIndiana's list: $?"
pkg -R /var/tmp/im list -af entire 2>&1 | head -3
pkg -R /var/tmp/im list -af driver/graphics/drm system/kernel x11/server/xorg 2>&1 | grep -v IPS | awk '!s[$1]++'
for f in catalog.attrs catalog.summary.C; do curl -sS $U/openindiana.org/catalog/1/$f > /var/tmp/$f; done
/usr/bin/python3.13 - <<'E'
import json, os, pkg.catalog as c, pkg.client.api_errors as e
d = '/var/tmp/t'; os.makedirs(d, exist_ok=True)
raw = open('/var/tmp/catalog.summary.C', 'rb').read()
want = {'sha-1': json.load(open('/var/tmp/catalog.attrs'))['parts']['catalog.summary.C']['signature-sha-1']}
k = raw.index(b'pkg.summary value=') + 21
fake = raw.replace(want['sha-1'].encode(), b'0' * 40)
def check(name, data, sig, ok):
    open(d + '/catalog.summary.C', 'wb').write(data)
    try: c.CatalogPart('catalog.summary.C', meta_root=d).validate(signatures=sig); got = True
    except (e.BadCatalogSignatures, e.InvalidCatalogFile): got = False
    print('= ' + ('ok' if got == ok else 'NOT OK'), name, '->', 'accepted' if got else 'refused')
check('the list as it is', raw, want, True)
check('one letter changed', raw[:k] + bytes([raw[k] ^ 1]) + raw[k+1:], want, False)
check('another list asked for', raw, {'sha-1': 'a' * 40}, False)
check('a line added after it', raw + b'{}\n', want, False)
E
