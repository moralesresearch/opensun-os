#!/usr/bin/env python3
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
"""Our image's manifest for Caiman's distro_const, made from Caiman's own one
for a small text image: make_manifest.py TEXT_MODE.xml REPOSITORY PACKAGE... > opensun.xml"""
import re, sys
src, repo, ours = sys.argv[1], sys.argv[2], sys.argv[3:]
# Not OpenIndiana's "entire": it cannot be installed together with our packages.
BASE = ['minimal_install', 'x11/server/xorg', 'x11/server/xorg/driver/xorg-input-keyboard',
        'x11/server/xorg/driver/xorg-input-mouse', 'x11/server/xorg/driver/xorg-video-vesa',
        'x11/server/xorg/driver/xorg-video-illumosfb']
D = '/usr/share/distro_const/'
STEPS = [('im_pop.py', 'im-pop', ''), ('pre_boot_archive_pkg_image_mod.py', 'im-mod', ''),
         ('opensun_image_mod', 'opensun-mod', ''), ('boot_archive_initialize.py', 'ba-init', ''),
         ('boot_archive_configure', 'ba-config', '".livecd"'), ('boot_archive_archive.py', 'ba-arch', '"amd64"'),
         ('post_boot_archive_pkg_image_mod_custom', 'post-mod-custom', ''), ('loader_setup.py', 'loader-setup', '"text-install"'),
         ('post_boot_archive_pkg_image_mod', 'post-mod', '"usr_zlib_compression=gzip"'),
         ('gen_cd_content', 'gen-cd-cont', ''), ('create_iso', 'iso', '')]
s = re.sub(r'<!--.*?-->', '', open(src).read(), flags=re.S)


def put(tag, body):
    global s
    s, n = re.subn(rf'<{tag}(\s[^>]*)?>.*?</{tag}>', lambda m: f'<{tag}>\n{body}\n</{tag}>', s, count=1, flags=re.S)
    assert n == 1, tag


pkgs = lambda names: '\n'.join(f'<pkg name="{n}"/>' for n in names)
s = re.sub(r'<distribution name="[^"]*">', '<distribution name="OpenSun_OS_2">', s)
put('build_area', 'rpool/dc')
s = re.sub(r'<build_area>\s*(\S+)\s*</build_area>', r'<build_area>\1</build_area>', s)
put('finalizer', '\n'.join(f'<script name="{D}{f}"><checkpoint name="{n}" message="{n}"/>'
                           + (f'<argslist>{a}</argslist>' if a else '') + '</script>' for f, n, a in STEPS))
s = s.replace(D + 'text_install/text_live.xml', D + 'opensun_live.xml')
if '<pkg_repo_addl_authority>' not in s:
    s = s.replace('</pkg_repo_default_authority>', '</pkg_repo_default_authority>\n<pkg_repo_addl_authority>\n</pkg_repo_addl_authority>', 1)
put('pkg_repo_addl_authority', f'<main url="{repo}" authname="opensun-os"/>')
if '<post_install_repo_addl_authority>' not in s:
    s = s.replace('</post_install_repo_default_authority>', '</post_install_repo_default_authority>\n<post_install_repo_addl_authority>\n</post_install_repo_addl_authority>', 1)
put('post_install_repo_addl_authority', '<main url="https://moralesresearch.github.io/packages/" authname="opensun-os"/>')
put('packages', pkgs(['pkg:/' + b for b in BASE] + ['pkg://opensun-os/' + o for o in ours]))
# Removed from the image itself, not from the installed system: only the list.
put('post_install_remove_packages', pkgs(['pkg:/minimal_install']))
s, n = re.subn(r'(<live_img_compression type=")lzma', r'\1gzip', s); assert n == 1   # much faster to make
s = s.replace('http://pkg.openindiana.org/', 'https://pkg.openindiana.org/')
s = s.replace('type="dir">jack<', 'type="dir">liveuser<')
# A test image: the boot test signs in on the serial line.
s = re.sub(r'<rootpass.*?</rootpass>', '', s, flags=re.S)
s = s.replace('<packages>', '<rootpass is_plaintext="true">opensun-test</rootpass>\n<packages>', 1)
assert 'jack' not in s
print(s)
