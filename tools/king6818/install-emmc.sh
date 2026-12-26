#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
export LC_ALL=C
cd /opt/king-install
[[ $(cat armed) == KING6818-EMMC ]]
exec > >(tee -a install.log) 2>&1
trap 'echo "INSTALL FAILED at line $LINENO. Review /opt/king-install/install.log"; sync' ERR
source ./write.sh
[[ $(tr -d '\0' </sys/firmware/devicetree/base/model) == KING6818 ]]
grep -Fxq king,king6818 < <(tr '\0' '\n' </sys/firmware/devicetree/base/compatible)
[[ $(findmnt -nro SOURCE /) == /dev/mmcblk0p2 && $(findmnt -nro PARTUUID /) == 68181301-02 ]]
[[ $(findmnt -nro SOURCE /boot/king) == /dev/mmcblk0p1 && $(findmnt -nro PARTUUID /boot/king) == 68181301-01 ]]
[[ $(cat /sys/block/mmcblk0/device/type) == SD ]]
[[ $(cat /sys/block/mmcblk1/device/type) == MMC && $(cat /sys/block/mmcblk1/removable) == 0 ]]
resolution=$(sed -n 's/^resolution=//p' /boot/king/boot.ini)
target=emmc
dev=/dev/mmcblk1
preflight
# Consume the request durably before the first write, even if power is lost.
mv armed consumed
sync
echo 'Writing KING6818 eMMC. Do not disconnect power.'
write_system
echo 'eMMC verified. Power off, remove the SD card, then power on.'
touch complete
sync
if command -v systemctl >/dev/null; then systemctl --no-block poweroff; else poweroff; fi
