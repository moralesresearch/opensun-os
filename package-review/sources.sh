#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2027 Abdon Morales
# Prints how the screen locker can have a separate program check passwords.
set -e
mkdir s; cd s
curl -fsSL --retry 3 https://download.gnome.org/sources/gnome-screensaver/2.30/gnome-screensaver-2.30.2.tar.bz2 | tar xjf -
cd gnome-screensaver-2.30.2
echo "@@@@ gs-auth-helper.c"; cat src/gs-auth-helper.c; echo "@@@@ gs-auth-pwent.c.skip"
grep -n -i "helper\|authentication.scheme\|PAM_SERVICE\|need_setuid\|NEED_SETUID" configure.ac src/Makefile.am
