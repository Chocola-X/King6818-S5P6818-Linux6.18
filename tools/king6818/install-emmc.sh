#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
export LC_ALL=C
cd /opt/king-install
[[ $(cat armed) == KING6818-EMMC ]]
# Keep armed on SD. Only the per-boot lock lives in volatile storage.
mkdir /run/king-install-started
if [[ -f install.log ]]; then mv -f install.log install.previous.log; fi
rm -f complete cancelled
sync
exec > >(tee install.log) 2>&1
source ./write.sh
messages=()
install_log() {
    echo "$1"
    messages+=("$1")
    ./install-ui show "${messages[@]}"
}
finish() {
    local result=$?
    trap - EXIT
    set +e
    if (( result )); then
        echo "INSTALL FAILED (exit $result)"
        ./install-ui show "${messages[@]}" "FAILED. Check /opt/king-install/install.log"
        sync
        sleep 10
    fi
    ./install-ui text
    exit "$result"
}
# Keep the VT open between log updates. A missing console never authorizes a write.
exec 9<>/dev/tty1
grep -E '  (install-ui|install.bgra.xz|VERSIONS)$' SHA256SUMS | sha256sum -c -
trap finish EXIT
[[ $(tr -d '\0' </sys/firmware/devicetree/base/model) == KING6818 ]]
grep -Fxq king,king6818 < <(tr '\0' '\n' </sys/firmware/devicetree/base/compatible)
[[ $(findmnt -nro SOURCE /) == /dev/mmcblk0p2 && $(findmnt -nro PARTUUID /) == 68181301-02 ]]
[[ $(findmnt -nro SOURCE /boot/king) == /dev/mmcblk0p1 && $(findmnt -nro PARTUUID /boot/king) == 68181301-01 ]]
[[ $(cat /sys/block/mmcblk0/device/type) == SD ]]
[[ $(cat /sys/block/mmcblk1/device/type) == MMC && $(cat /sys/block/mmcblk1/removable) == 0 ]]
resolution=$(sed -n 's/^resolution=//p' /boot/king/boot.ini)
target=emmc
dev=/dev/mmcblk1
modprobe s5p6818 || :
if command -v udevadm >/dev/null; then udevadm settle --timeout=10 || :; fi
xz -dc install.bgra.xz >/run/king-install.bgra
variant=$(sed -n 's/^variant=//p' VERSIONS)
messages=("KING6818  |  SD -> eMMC  |  $variant  |  $resolution"
          "Target: $dev   $(( $(blockdev --getsize64 "$dev") / 1048576 )) MiB"
          "WARNING: EVERY BOOT FROM THIS SD WILL ERASE ALL eMMC DATA.")
printf '%s\n' "${messages[@]}"
if ./install-ui wait "${messages[@]}"; then
    install_log "[1/6] Checking package, capacity and target. Do not unplug."
    preflight
    # Isolate the writer's mount cleanup trap from the console cleanup.
    ( write_system )
    touch complete
    sync
    install_log "VERIFIED. Shutting down. Remove SD after power-off, then boot."
else
    rc=$?
    [[ $rc == 2 ]] || exit 1
    touch cancelled
    sync
    install_log "CANCELLED. eMMC unchanged. Remove SD after power-off."
fi
sleep 6
if command -v systemctl >/dev/null; then systemctl --no-block poweroff; else poweroff; fi
