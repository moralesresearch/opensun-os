#!/usr/bin/env python3
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
"""Lets the build machine's pkg check OpenIndiana's package list.

A list is signed with the SHA-1 of its text. pkg does not take the SHA-1 of the
file that it got: it writes the list out again and takes the SHA-1 of that. OpenIndiana's server
writes \\u00A0 where OmniOS's pkg writes \\u00a0, so OmniOS refuses a list that
is whole. With this, a list also passes when the file itself, without its
signature, has exactly the SHA-1 that is asked for. Nothing else passes.
pkg_signature.py CATALOG.PY"""
import sys
p = sys.argv[1]
s = open(p).read()
new = '''def _file_signatures(pathname):
    """The SHA-1 of the file's own text, as its writer signed it."""
    try:
        with open(pathname, "rb") as f:
            raw = f.read()
    except (OSError, TypeError):
        return None
    at = raw.rfind(b',"_SIGNATURE":')
    if at < 0 or not raw.endswith(b"}\\n") or raw.count(b"\\n") != 1:
        return None
    return {"sha-1": hashlib.sha1(raw[:at] + b"}\\n").hexdigest()}


'''
if new not in s:
    for a, b, n in (('class _JSONWriter(object):', new + 'class _JSONWriter(object):', 1),
                    ('if new_signatures != signatures:',
                     'if signatures not in (new_signatures, _file_signatures(self.pathname)):', 3)):
        assert s.count(a) == n, a
        s = s.replace(a, b)
    open(p, 'w').write(s)
