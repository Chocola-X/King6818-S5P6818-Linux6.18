#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
export LC_ALL=C
cd /opt/king-install
[[ $(cat armed) == KING6818-EMMC ]]
# Keep armed on SD. Only the per-boot lock lives in volatile storage.
mkdir /run/king-install-started
for log in install kernel; do
    if [[ -f $log.log ]]; then mv -f "$log.log" "$log.previous.log"; fi
done
rm -f complete cancelled
sync
exec > >(tee install.log) 2>&1
source ./write.sh
messages=()
policy=/sys/devices/system/cpu/cpufreq/policy0
snapshot() {
    local sensor
    printf 'uptime=%s' "$(cut -d' ' -f1 /proc/uptime)"
    for sensor in "$policy"/scaling_{cur,max}_freq /sys/class/thermal/thermal_zone*/temp; do
        if [[ -r $sensor ]]; then
            printf ' %s=%s' "${sensor#/sys/}" "$(cat "$sensor" 2>/dev/null || echo unavailable)"
        fi
    done
    echo
}
install_log() {
    snapshot
    echo "$1"
    messages+=("$1")
    ./install-ui show "${messages[@]}"
    sync -d install.log || :
}
finish() {
    local result=$?
    trap - EXIT
    set +e
    if [[ -n ${sampler:-} ]]; then kill "$sampler" 2>/dev/null; fi
    if [[ -n ${logger:-} ]]; then kill "$logger" 2>/dev/null; fi
    if (( result )); then
        echo "INSTALL FAILED (exit $result)"
        snapshot
        lsblk -o NAME,MAJ:MIN,SIZE,RO,TYPE,MOUNTPOINTS
        dmesg | tail -80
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
echo "Boot $(cat /proc/sys/kernel/random/boot_id)"
cat VERSIONS
dmesg --follow >kernel.log 2>&1 &
logger=$!
# Bound the amount of diagnostic output lost on a sudden reset.
(
    while sleep 5; do
        snapshot
        sync -d install.log kernel.log || :
    done
) &
sampler=$!
[[ $(tr -d '\0' </sys/firmware/devicetree/base/model) == KING6818 ]]
grep -Fxq king,king6818 < <(tr '\0' '\n' </sys/firmware/devicetree/base/compatible)
[[ $(findmnt -nro SOURCE /) == /dev/mmcblk0p2 && $(findmnt -nro PARTUUID /) == 68181301-02 ]]
[[ $(findmnt -nro SOURCE /boot/king) == /dev/mmcblk0p1 && $(findmnt -nro PARTUUID /boot/king) == 68181301-01 ]]
[[ $(cat /sys/block/mmcblk0/device/type) == SD ]]
[[ $(cat /sys/block/mmcblk1/device/type) == MMC && $(cat /sys/block/mmcblk1/removable) == 0 ]]
resolution=$(sed -n 's/^resolution=//p' /boot/king/boot.ini)
overclock=$(cat overclock)
target=emmc
dev=/dev/mmcblk1
modprobe s5p6818 || :
if command -v udevadm >/dev/null; then udevadm settle --timeout=10 || :; fi
xz -dc install.bgra.xz >/run/king-install.bgra
variant=$(sed -n 's/^variant=//p' VERSIONS)
messages=("KING6818  |  SD -> eMMC  |  $variant  |  $resolution"
          "Target: $dev   $(( $(blockdev --getsize64 "$dev") / 1048576 )) MiB   OS overclock=$overclock"
          "WARNING: EVERY BOOT FROM THIS SD WILL ERASE ALL eMMC DATA.")
printf '%s\n' "${messages[@]}"
if ./install-ui wait "${messages[@]}"; then
    # Keep heavy decompression and readback off the overclocked OPP.
    # This sysfs setting lasts only for the installer boot.
    modprobe king6818-cpufreq max_mhz=1200 || :
    if [[ -w $policy/scaling_max_freq && $(cat "$policy/scaling_max_freq") -gt 1200000 ]]; then
        echo 1200000 >"$policy/scaling_max_freq"
    fi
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
echo "Installer requesting poweroff"
sync
if command -v systemctl >/dev/null; then systemctl --no-block poweroff; else poweroff; fi
