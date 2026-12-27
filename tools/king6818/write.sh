#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Shared by the Linux workstation and the one-shot installer. Callers check identity.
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
set_resolution() {
    local ini=$1
    [[ $resolution == 720p || $resolution == 1080p ]] || die 'Bad HDMI mode'
    sed -i "s/^resolution=.*/resolution=$resolution/" "$ini"
    [[ $(sed -n 's/^resolution=//p' "$ini") == "$resolution" ]] || die 'Bad boot.ini'
}
preflight() {
    [[ $resolution == 720p || $resolution == 1080p ]] || die 'Bad HDMI mode'
    local tool size
    for tool in du cut awk stat grep lsblk blockdev sfdisk xz sha256sum cmp dd blkid e2fsck tune2fs resize2fs mount umount mountpoint mktemp install sed sync; do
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
write_system() {
    local id part boot root i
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
    progress "[2/6] Creating partitions on $dev"
    sfdisk --wipe always --wipe-partitions always "$dev" <<END
label: dos
label-id: 0x$id
unit: sectors

start=8192, size=65536, type=83
start=73728, type=83
END
    if command -v udevadm >/dev/null; then udevadm settle; fi
    for i in {1..20}; do [[ -b $boot && -b $root ]] && break; sleep 1; done
    [[ -b $boot && -b $root && $(blkid -p -s PTUUID -o value "$dev") == "$id" ]]
    test "$(cat /sys/class/block/${boot##*/}/start)" = 8192
    test "$(blockdev --getsz "$boot")" = 65536
    test "$(cat /sys/class/block/${root##*/}/start)" = 73728
    (( $(blockdev --getsz "$root") >= root_bytes/512 ))
    idle
    progress "[3/6] Writing U-Boot and Linux boot partition"
    dd if="$target.fw" of="$dev" bs=512 seek=1 conv=notrunc,fsync status=none
    xz -dc "$target.boot.xz" >"$boot"
    progress "[4/6] Writing root filesystem. Keep power connected."
    root_stream Write >"$root"
    sync
    blockdev --flushbufs "$boot"
    blockdev --flushbufs "$root"
    blockdev --flushbufs "$dev"
    progress "[5/6] Reading back firmware and partitions"
    cmp -i 0:512 -n 4193792 "$target.fw" "$dev"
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
    set_resolution "$dir/boot.ini"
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
        (cd "$dst"; sha256sum -c SHA256SUMS)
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
    sync
}
