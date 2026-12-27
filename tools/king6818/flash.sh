#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
export LC_ALL=C
usage() {
    echo "Usage: sudo $0 /dev/sdX --sd|--emmc [--resolution 720p|1080p]" >&2
    exit 2
}
[[ $# == 2 || $# == 4 ]] || usage
if [[ $1 == --sd || $1 == --emmc ]]; then
    mode=$1 device=$2
else
    device=$1 mode=$2
fi
[[ $mode == --sd || $mode == --emmc ]] || usage
resolution=1080p
if [[ $# == 4 ]]; then
    [[ $3 == --resolution && ( $4 == 720p || $4 == 1080p ) ]] || usage
    resolution=$4
fi
[[ $EUID == 0 ]] || { echo 'Run with sudo' >&2; exit 1; }
dev=$(realpath -e "$device")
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
echo "HDMI: $resolution at 60 Hz"
echo "WARNING: This will erase the entire SD card $dev."
if [[ $mode == --emmc ]]; then
    echo 'WARNING: EVERY boot from this card ERASES BOARD eMMC unless cancelled by key within 10 seconds!'
fi
read -r -p "Type ERASE $dev $mode to proceed: " answer </dev/tty
[[ $answer == "ERASE $dev $mode" ]] || die 'Cancelled'
write_system
echo "SD ready ($mode). Change both public passwords immediately."
