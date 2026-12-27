#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Shared by the Linux workstation and the reusable installer. Callers check identity.
die() { echo "ERROR: $*" >&2; exit 1; }
idle() {
    local mounts sys node
    sys=/sys/class/block/${dev##*/}
    mounts=$(lsblk -nrpo MOUNTPOINTS "$dev")
    [[ -z ${mounts//[[:space:]]/} ]] || die "Unmount partitions and disable swap on $dev first"
    for node in "$sys" "$sys"/"${dev##*/}"*; do
        if compgen -G "$node/holders/*" >/dev/null; then die "$node has holders"; fi
    done
}
set_boot_options() {
    local ini=$1 boost=$overclock
    if [[ $target == sd && $mode == --emmc ]]; then boost=0; fi
    [[ $boost == 0 || $boost == 1 ]] || die 'Bad CPU boost selection'
    sed -i "s/^overclock=.*/overclock=$boost/" "$ini"
    [[ $(sed -n 's/^overclock=//p' "$ini") == "$boost" ]] || die 'Missing or duplicate CPU setting'
    [[ $resolution == 720p || $resolution == 1080p ]] || die 'Bad HDMI mode'
    sed -i "s/^resolution=.*/resolution=$resolution/" "$ini"
    [[ $(sed -n 's/^resolution=//p' "$ini") == "$resolution" ]] || die 'Bad boot.ini'
}
preflight() {
    [[ $overclock == 0 || $overclock == 1 ]] || die 'Bad CPU boost selection'
    [[ $resolution == 720p || $resolution == 1080p ]] || die 'Bad HDMI mode'
    local tool size
    for tool in realpath du cut awk stat grep lsblk blockdev sfdisk xz sha256sum cmp dd blkid e2fsck tune2fs resize2fs mount umount mountpoint mktemp install sed sync; do
        command -v "$tool" >/dev/null || die "Missing $tool"
    done
    [[ -b $dev && ! -e /sys/class/block/${dev##*/}/partition ]] || die 'Expected a whole disk'
    [[ $(blockdev --getss "$dev") == 512 && $(blockdev --getro "$dev") == 0 ]] || die 'Need writable 512-byte sectors'
    size=$(blockdev --getsz "$dev")
    (( size >= 4194304 && size <= 4294967295 )) || die 'Capacity must be at least 2 GiB and under 2 TiB'
    idle
    sha256sum -c SHA256SUMS
    test "$(stat -c%s "$target.fw")" = 4193792
    test "$(xz --robot -l "$target.boot.xz" | awk '$1 == "totals" { print $5 }')" = 33554432
    root_bytes=$(xz --robot -l root.ext4.xz | awk '$1 == "totals" { print $5 }')
    [[ $root_bytes =~ ^[0-9]+$ ]] && (( root_bytes >= 268435456 && root_bytes % 4096 == 0 )) || die 'Bad root size'
    local required=$((73728 + root_bytes/512 + 2048))
    if [[ $target == sd && $mode == --emmc ]]; then
        required=$((required + $(du -sk . | cut -f1)*2 + 262144))
    fi
    (( size >= required )) || die "Need at least $required sectors for this package"
    xz -t "$target.boot.xz" root.ext4.xz
}
# Only the board-side installer defines install_log and opens the framebuffer.
progress() {
    if declare -F install_log >/dev/null; then install_log "$1"; else echo "$1"; fi
}
root_stream() {
    if declare -F install_log >/dev/null; then
        xz -dc root.ext4.xz | ./install-ui stream "$1" "$root_bytes" "${messages[@]}"
    else
        xz -dc root.ext4.xz
    fi
}
# The nodes can exist while a partition rescan is still in flight. Require
# two successful opens of the exact layout before writing any filesystem.
layout_ready() {
    local node sys
    [[ -b $boot && -b $root ]] || return 1
    [[ $(blkid -p -s PTUUID -o value "$dev") == "$id" ]] || return 1
    for node in "$boot" "$root"; do
        sys=/sys/class/block/${node##*/}
        [[ $(realpath -e "$sys/..") == "$(realpath -e "/sys/class/block/${dev##*/}")" ]] || return 1
        dd if="$node" of=/dev/null bs=512 count=1 status=none || return 1
        # Check write access without creating, truncating or writing a file.
        dd if=/dev/null of="$node" conv=nocreat,notrunc status=none || return 1
    done
    [[ $(cat "/sys/class/block/${boot##*/}/start") == 8192 &&
       $(blockdev --getsz "$boot") == 65536 &&
       $(cat "/sys/class/block/${root##*/}/start") == 73728 &&
       $(blockdev --getsz "$root") == "$((disk_sectors - 73728))" ]]
}
wait_layout() {
    local i ok=0
    if command -v udevadm >/dev/null; then udevadm settle --timeout=15 || :; fi
    for i in {1..15}; do
        if layout_ready; then
            if (( ok )); then return 0; fi
            ok=1
        else
            ok=0
            echo "Waiting for $dev partitions ($i/15)" >&2
            if (( i == 5 )); then
                idle
                blockdev --rereadpt "$dev" || :
            fi
        fi
        sleep 1
    done
    die "Partitions unavailable or unexpected geometry on $dev"
}
write_system() {
    local id part boot root disk_sectors
    case "$target" in
        sd) id=68181301 ;;
        emmc) id=68181302 ;;
        *) die 'Bad target' ;;
    esac
    part=$dev
    [[ $dev != *[0-9] ]] || part=${dev}p
    boot=${part}1
    root=${part}2
    idle
    disk_sectors=$(blockdev --getsz "$dev")
    (( disk_sectors >= 73728 + root_bytes/512 + 2048 ))
    progress "[2/6] Creating partitions on $dev"
    sfdisk --wipe always --wipe-partitions always "$dev" <<END
label: dos
label-id: 0x$id
unit: sectors

start=8192, size=65536, type=83
start=73728, size=$((disk_sectors - 73728)), type=83
END
    wait_layout
    idle
    progress "[3/6] Writing Linux boot partition"
    xz -dc "$target.boot.xz" | dd of="$boot" bs=1M conv=nocreat,notrunc,fsync status=none
    progress "[4/6] Writing root filesystem. Keep power connected."
    root_stream Write | dd of="$root" bs=1M conv=nocreat,notrunc,fsync status=none
    blockdev --flushbufs "$boot"
    blockdev --flushbufs "$root"
    progress "[5/6] Reading back boot and root partitions"
    xz -dc "$target.boot.xz" | cmp -n 33554432 - "$boot"
    root_stream Verify | cmp -n "$root_bytes" - "$root"
    e2fsck -fn "$boot"
    e2fsck -fn "$root"
    progress "[6/6] Expanding root filesystem and checking mounts"
    tune2fs -U random "$root"
    resize2fs "$root"
    # The EXIT trap must still see this path after unwinding the function.
    dir=$(mktemp -d)
    trap 'if mountpoint -q "$dir"; then umount "$dir"; fi; rmdir "$dir"' EXIT
    mount -t ext4 -o nodev,nosuid,noexec "$boot" "$dir"
    set_boot_options "$dir/boot.ini"
    umount "$dir"
    e2fsck -fn "$boot"
    mount -t ext4 -o nodev,nosuid,noexec "$root" "$dir"
    if [[ $target == emmc ]]; then
        sed -i 's/68181301-/68181302-/g' "$dir/etc/fstab"
    fi
    if [[ $target == sd && $mode == --emmc ]]; then
        local dst=$dir/opt/king-install
        install -d -m700 "$dst"
        # Modify the SD copy only. The compressed eMMC payload stays pristine.
        if [[ -d $dir/etc/systemd/system && ! -d $dir/etc/runlevels/default ]]; then
            local units=$dir/etc/systemd/system unit
            ln -sfn /usr/lib/systemd/system/multi-user.target "$units/default.target"
            for unit in lightdm display-manager king-status king-xorg getty@tty1 plymouth-start; do
                ln -sfn /dev/null "$units/$unit.service"
            done
        elif [[ -d $dir/etc/runlevels/default ]]; then
            rm -f "$dir/etc/runlevels/default/lightdm"
            sed -i '/^tty1::/d' "$dir/etc/inittab"
        else
            die 'Unknown installer init system'
        fi
        cp install-ui install.bgra.xz VERSIONS write.sh install-emmc.sh emmc.fw emmc.boot.xz root.ext4.xz "$dst/"
        chmod 755 "$dst/install-ui"
        grep -E '  (install-ui|install.bgra.xz|VERSIONS|write.sh|install-emmc.sh|emmc.fw|emmc.boot.xz|root.ext4.xz)$' SHA256SUMS >"$dst/SHA256SUMS"
        echo "$overclock" >"$dst/overclock"
        (cd "$dst"; sha256sum overclock >>SHA256SUMS; sha256sum -c SHA256SUMS)
        sync
        echo KING6818-EMMC >"$dst/armed"
    fi
    sync
    umount "$dir"
    mount -t ext4 -o ro,nodev,nosuid,noexec "$root" "$dir"
    grep -q "^PARTUUID=$id-02 / " "$dir/etc/fstab"
    grep -q "^PARTUUID=$id-01 /boot/king " "$dir/etc/fstab"
    umount "$dir"
    rmdir "$dir"
    trap - EXIT
    e2fsck -fn "$root"
    # Do not mix whole-device writes with subsequent partition I/O. Firmware
    # occupies sectors 1..8191 and is committed only after both filesystems pass.
    progress "[6/6] Writing and verifying U-Boot"
    idle
    layout_ready || die "Layout changed before firmware write"
    dd if="$target.fw" of="$dev" bs=512 seek=1 conv=nocreat,notrunc,fsync status=none
    blockdev --flushbufs "$dev"
    cmp -i 0:512 -n 4193792 "$target.fw" "$dev"
    sync
}
