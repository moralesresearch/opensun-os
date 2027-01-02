#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
# Is OpenIndiana's package list whole, and why does OmniOS's pkg refuse it?
echo "--- start"; cat /usr/lib/python3*/vendor-packages/pkg/json_wrapper.py | grep -v '^#'
U=https://pkg.openindiana.org/hipster/openindiana.org/catalog/1
for f in catalog.attrs catalog.summary.C catalog.base.C; do curl -sS $U/$f > /var/tmp/$f; done
P=$(ls /usr/bin/python3.1? | tail -1); $P - <<'E'
import hashlib, json, re
at = json.load(open('/var/tmp/catalog.attrs'))['parts']
for f in 'catalog.summary.C', 'catalog.base.C':
    raw = open('/var/tmp/' + f, 'rb').read()
    i = raw.rindex(b',"_SIGNATURE":'); body = raw[:i] + b'}\n'
    said = json.loads(b'{' + raw[i+1:])['_SIGNATURE']['sha-1']
    print('=', f, 'in the file', said, 'in the index', at[f].get('signature-sha-1'), 'of the bytes', hashlib.sha1(body).hexdigest())
    d = json.loads(body)
    import pkg.json_wrapper as w, io
    o = io.BytesIO(); 
    try: w.dump(obj=d, stream=o, indent=None, ensure_ascii=True, sort_keys=True)
    except TypeError: o = io.StringIO(); w.dump(obj=d, stream=o, indent=None, ensure_ascii=True, sort_keys=True)
    b = o.getvalue(); b = b if isinstance(b, bytes) else b.encode(); b += b'\n'
    print('  again', hashlib.sha1(b).hexdigest(), len(b), len(body))
    n = 0; q = next((k for k in range(min(len(b), len(body))) if b[k] != body[k]), None)
    if q is not None: print('  first difference at', q, body[q-80:q+80], b[q-80:q+80])
    print('  escapes:', sorted(set(re.findall(rb'\\u[0-9a-fA-F]{4}', body)))[:20], sorted(set(re.findall(rb'\\u[0-9a-fA-F]{4}', b)))[:20], 'raw non-ASCII', sum(c > 127 for c in body))
E
