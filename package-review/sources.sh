#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2027 Abdon Morales
# Prints how the document viewer and the archive manager call other programs.
set -e
mkdir s; cd s
get() { curl -fsSL --retry 3 "https://download.gnome.org/sources/$1/$2/$1-$3.tar.bz2" | tar xjf -; }
get evince 2.32 2.32.0; get file-roller 2.32 2.32.2
echo "@@@@ comics-document.c"; cat evince-2.32.0/backend/comics/comics-document.c
echo "@@@@ thumbnailer"; grep -rn "comic\|cbt\|x-cbr" evince-2.32.0/thumbnailer evince-2.32.0/data evince-2.32.0/configure.ac evince-2.32.0/backend/comics | grep -v "/po/" | head -60
echo "@@@@ fr-command-tar.c"; cat file-roller-2.32.2/src/fr-command-tar.c
echo "@@@@ sanitizing"; grep -n "\.\./\|sanitize\|is_path_trav\|\"--\"" -r file-roller-2.32.2/src --include=*.c | head -60
echo "@@@@ end"
