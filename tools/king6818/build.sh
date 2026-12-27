#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=$(realpath -m "${1:?provide a clean workspace outside the source tree}")
mkdir -p "$work"
cd "$here/../.."
export ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- JOBS=${JOBS:-$(nproc)}
source scripts/king6818-build.env
o=$work/linux
make O="$o" king6818_defconfig
make O="$o" -j"$JOBS" Image.gz modules nexell/s5p6818-king6818-{sd,emmc}.dtb
git init -q "$work/uboot"
git -C "$work/uboot" fetch --depth=1 https://github.com/Chocola-X/King6818-S5P6818-U-Boot.git HEAD
git -C "$work/uboot" checkout --detach FETCH_HEAD
rev=$(git -C "$work/uboot" rev-parse HEAD)
for mode in sd emmc; do
    KING_REV=$rev "$work/uboot/king6818/build.sh" "$mode" "$work/fw/$mode"
done
cd "$work"
ver=$(cat linux/include/config/kernel.release)
mods=stage/lib/modules/$ver
mkdir -p "$mods"
while read -r obj; do
    ko=linux/${obj%.o}.ko
    test "$(modinfo -F vermagic "$ko" | cut -d' ' -f1)" = "$ver"
    cp "$ko" "$mods/"
    basename "$ko"
done <linux/modules.order >"$mods/modules.order"
cp linux/modules.builtin{,.modinfo} "$mods/"
depmod -b stage "$ver"
grep -q 's5p6818_tmu' "$mods/modules.alias"
python3 "$here/../../drivers/media/platform/chips-media/coda/s5p6818-fw.py" coda.bin
bash "$here/build-install-ui.sh"
tar cf shared.tar install-ui install.bgra.xz fw/{sd,emmc} stage/lib/modules coda.bin linux/include/config/kernel.release \
    linux/arch/arm64/boot/{Image,Image.gz,dts/nexell/s5p6818-king6818-{sd,emmc}.dtb}
