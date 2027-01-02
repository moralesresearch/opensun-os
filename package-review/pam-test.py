#!/usr/bin/python3
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2027 Abdon Morales
"""pam-test.py SERVICE USER PASSWORD: can this process check USER's password?"""
import ctypes, os, sys
libpam, libc = ctypes.CDLL('libpam.so.1'), ctypes.CDLL('libc.so.1')
libc.calloc.restype = ctypes.c_void_p; libc.strdup.restype = ctypes.c_void_p
libpam.pam_strerror.restype = ctypes.c_char_p
class Response(ctypes.Structure): _fields_ = [('resp', ctypes.c_void_p), ('code', ctypes.c_int)]
CONV = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_int, ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p), ctypes.c_void_p)
class Conv(ctypes.Structure): _fields_ = [('conv', CONV), ('data', ctypes.c_void_p)]
service, user, password = (a.encode() for a in sys.argv[1:])
def answer(n, msgs, out, data):
    p = libc.calloc(n, ctypes.sizeof(Response))
    for r in ctypes.cast(p, ctypes.POINTER(Response * n)).contents: r.resp = libc.strdup(password)
    out[0] = p
    return 0
conv, h = Conv(CONV(answer), None), ctypes.c_void_p()
libpam.pam_start(service, user, ctypes.byref(conv), ctypes.byref(h))
for f in ('pam_authenticate', 'pam_acct_mgmt'):
    rc = getattr(libpam, f)(h, 0)
    print(f'uid {os.geteuid()} {service.decode()} {password.decode()!r} {f}: {rc} {libpam.pam_strerror(h, rc).decode()}', flush=True)
    if rc: break
