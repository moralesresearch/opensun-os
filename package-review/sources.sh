#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2027 Abdon Morales
# Prints the code that runs as root, or checks passwords, in the packages to review.
set -e
mkdir s; cd s
G=https://download.gnome.org/sources
get() { curl -fsSL --retry 3 "$1" | tar "x$2f" -; }
get $G/gnome-screensaver/2.30/gnome-screensaver-2.30.2.tar.bz2 j
get https://www.freedesktop.org/software/cups-pk-helper/releases/cups-pk-helper-0.2.7.tar.xz J
git clone -q https://gitlab.gnome.org/Archive/gconf.git && git -C gconf checkout -q 07808097
for f in gnome-screensaver-2.30.2/{src/gs-auth-pam.c,src/setuid.c,src/gnome-screensaver-dialog.c} gconf/defaults/gconf-defaults.c cups-pk-helper-0.2.7/src/{cups-pk-helper-mechanism.c,main.c,cups.c}; do
    echo "@@@@ $f"; cat "$f"
done
ls gnome-screensaver-2.30.2/src | tr '\n' ' '
