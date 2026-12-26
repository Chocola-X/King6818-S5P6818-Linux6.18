#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
export LC_ALL=C
[[ $# == 2 ]] && [[ $2 == --sd || $2 == --emmc ]] || {
    echo "Usage: sudo $0 /dev/sdX --sd|--emmc" >&2
    exit 2
}
[[ $EUID == 0 ]] || { echo 'Run with sudo' >&2; exit 1; }
dev=$(realpath -e "$1")
mode=$2
cd "$(dirname "$0")"
source ./write.sh
target=sd
sys=/sys/class/block/${dev##*/}
case "${dev##*/}" in
    sd[a-z]*) [[ $(cat "$sys/removable") == 1 ]] || die 'Not removable' ;;
    mmcblk*) [[ $(cat "$sys/device/type") == SD ]] || die 'Not SD' ;;
    *) die 'Only removable SD readers are supported' ;;
esac
preflight
lsblk -o PATH,SIZE,MODEL,TYPE,MOUNTPOINTS "$dev"
echo "WARNING: This will erase the entire SD card $dev."
if [[ $mode == --emmc ]]; then
    echo 'WARNING: Booting this card will also ERASE THE BOARD eMMC automatically!'
fi
read -r -p "Type ERASE $dev $mode to proceed: " answer </dev/tty
[[ $answer == "ERASE $dev $mode" ]] || die 'Cancelled'
write_system
echo "SD ready ($mode). Change both public passwords immediately."
