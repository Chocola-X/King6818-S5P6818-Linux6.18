#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
export LC_ALL=C
usage() {
    echo "Usage: sudo $0 /dev/sdX --sd|--emmc [--resolution 720p|1080p] [--overclock]" >&2
    exit 2
}
(( $# >= 2 )) || usage
if [[ $1 == --sd || $1 == --emmc ]]; then
    mode=$1 device=$2
else
    device=$1 mode=$2
fi
[[ $mode == --sd || $mode == --emmc ]] || usage
shift 2
resolution=
overclock=0
while (( $# )); do
    case $1 in
        --resolution)
            [[ -z $resolution && ( ${2:-} == 720p || ${2:-} == 1080p ) ]] || usage
            resolution=$2
            shift 2 ;;
        --overclock)
            [[ $overclock == 0 ]] || usage
            overclock=1
            shift ;;
        *) usage ;;
    esac
done
resolution=${resolution:-1080p}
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
if [[ $overclock == 1 ]]; then
    echo "WARNING: Installed system will request experimental 1.5 GHz CPU boost."
else
    echo "Installed system CPU boost: off (1.4 GHz maximum)"
fi
echo "WARNING: This will erase the entire SD card $dev."
if [[ $mode == --emmc ]]; then
    echo 'WARNING: EVERY boot from this card ERASES BOARD eMMC unless cancelled by key within 10 seconds!'
fi
read -r -p "Type ERASE $dev $mode to proceed: " answer </dev/tty
[[ $answer == "ERASE $dev $mode" ]] || die 'Cancelled'
write_system
echo "SD ready ($mode). Change both public passwords immediately."
