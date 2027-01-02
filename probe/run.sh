#!/bin/bash
# SPDX-License-Identifier: CDDL-1.0
# Copyright 2026 Abdon Morales
# Is OpenIndiana's package list whole, and why was it refused?
echo "--- start"; pkg version; date
for u in http https; do
    rm -rf /var/tmp/im-$u; /usr/bin/pkg image-create -F -p openindiana.org=$u://pkg.openindiana.org/hipster /var/tmp/im-$u 2>&1 | tail -8; echo "= $u: ${PIPESTATUS[0]}"
done
for f in catalog.attrs catalog.summary.C; do curl -sSI https://pkg.openindiana.org/hipster/openindiana.org/catalog/1/$f; curl -sS https://pkg.openindiana.org/hipster/openindiana.org/catalog/1/$f > /var/tmp/$f; ls -l /var/tmp/$f; head -c 600 /var/tmp/$f; echo; tail -c 200 /var/tmp/$f; echo; done
digest -a sha1 /var/tmp/catalog.summary.C
pkg -R /var/tmp/im-https list -af entire 2>&1 | head -5
