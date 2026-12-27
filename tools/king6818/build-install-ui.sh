#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Build once with the shared firmware. The SD writer installs this only on --emmc.
set -euo pipefail
here=$(dirname "$(realpath "$0")")
sed -n 's/^[[:space:]]*\(0x[[:xdigit:]]\{2\},\).*/\1/p' \
    "$here/../../lib/fonts/font_8x16.c" >king-font.inc
aarch64-linux-gnu-gcc -std=gnu11 -Wall -Wextra -Os -static -s -I. \
    "$here/install-ui.c" -o install-ui
convert fw/sd/boot/background.bmp \
    \( uboot/king6818/art/boot-logo.png -resize '470x470>' \) \
    -gravity center -compose over -composite \
    -fill 'rgba(24,15,37,0.76)' -draw 'roundrectangle 38,206 1242,670 24,24' \
    -alpha off -depth 8 BGRA:- | xz -6 >install.bgra.xz
test "$(xz --robot -l install.bgra.xz | awk '$1 == "totals" {print $5}')" = 3686400
