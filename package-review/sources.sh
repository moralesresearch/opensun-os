#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2027 Abdon Morales
# Prints the document viewer's TIFF and comics code for a review.
set -e
mkdir s; cd s
curl -fsSL --retry 3 https://download.gnome.org/sources/evince/2.32/evince-2.32.0.tar.bz2 | tar xjf -
cd evince-2.32.0
echo "@@@@ tiff-document.c"; cat backend/tiff/tiff-document.c
echo "@@@@ cbt"; grep -rn "x-cbt\|x-tar" . --include=* | grep -v "^./po/\|ChangeLog" | cut -c1-200
echo "@@@@ raw comics"; base64 -w 200 backend/comics/comics-document.c
echo "@@@@ raw tiff"; base64 -w 200 backend/tiff/tiff-document.c
echo "@@@@ end"
