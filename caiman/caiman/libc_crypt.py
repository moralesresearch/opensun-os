# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
"""The system's crypt(3C), which Python no longer has a module for."""
import ctypes

_libc = ctypes.CDLL('libc.so.1')
_libc.crypt.restype = ctypes.c_char_p
_libc.crypt.argtypes = [ctypes.c_char_p, ctypes.c_char_p]


def crypt(word, salt):
    """The hash of word, made with the method and salt that salt names."""
    out = _libc.crypt(word.encode(), salt.encode())
    if out is None:
        raise OSError('crypt: unknown method in "%s"' % salt[:4])
    return out.decode()
