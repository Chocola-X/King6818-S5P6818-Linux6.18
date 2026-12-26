#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Run the packaged writer in an isolated VM. No host block devices or sudo.
set -euo pipefail
cd "$1"
name=king6818-debian13-minimal-arm64
(cd dist; sha256sum -c SHA256SUMS)
check=$(mktemp -d check.XXXXXX)
tar xzf "dist/$name.tar.gz" -C "$check"
cd "$check"
(cd "$name"; sha256sum -c SHA256SUMS)
printf '%s\n' '#!/bin/sh' 'echo www.nekopara.uk' >askpass
chmod 700 askpass
export SSH_ASKPASS=$PWD/askpass SSH_ASKPASS_REQUIRE=force DISPLAY=:0
xz -dc "$name/root.ext4.xz" >seed

truncate -s 2G system
sfdisk system <<END
label: dos
label-id: 0x68181301
start=8192, size=65536, type=83
start=73728, type=83
END
dd if=seed of=system bs=1M seek=36 conv=notrunc,sparse status=none
xz -dc "$name/sd.boot.xz" | dd of=system bs=1M seek=4 conv=notrunc,sparse status=none
mkfs.ext4 -q -F -d "$name" payload 768M
truncate -s 3G target
port=${PORT:-16939}
run() {
    local id=$1
    boot=$2
    shift 2
    # Exercise the kernel actually stored in each virtual boot partition.
    dd if="$boot" of=boot.ext4 bs=1M skip=4 count=32 status=none
    debugfs -R 'cat /Image.gz' boot.ext4 | gzip -dc >Image
    cmp Image ../linux/arch/arm64/boot/Image
    qemu-system-aarch64 -machine virt,gic-version=2 -cpu cortex-a53 -smp 8 -m 1956 -nographic -no-reboot \
        -kernel Image \
        -append "console=ttyAMA0 root=PARTUUID=$id-02 rootwait ro maxcpus=1 net.ifnames=0 panic=5" \
        -drive file="$boot",if=none,format=raw,id=os -device virtio-blk-device,drive=os \
        -netdev user,id=net,hostfwd=tcp:127.0.0.1:$port-:22 -device virtio-net-device,netdev=net \
        -device virtio-rng-device "$@" >"$boot.log" 2>&1 </dev/null &
    pid=$!
    trap 'kill "$pid" 2>/dev/null || :; wait "$pid" || :; tail -35 "$boot.log"' EXIT
    for i in {1..120}; do
        kill -0 "$pid"
        if remote true 2>ssh.err; then break; fi
        sleep 1
    done
    user=neko remote 'echo www.nekopara.uk | sudo -S true'
    remote 'set -e
        uname -r
        grep "^13[.]" /etc/debian_version
        test "$(cat /sys/devices/system/cpu/online)" = 0-7
        mountpoint /boot/king
        test ! -e /opt/king-install/armed
        id -nG neko | grep -w sudo
        test ! -e /etc/king-accounts.init
        passwd -S root | grep " P "
        test -e /lib/modules/$(uname -r)/king6818-cpufreq.ko'
}
remote() {
    ssh -F /dev/null -o PubkeyAuthentication=no -o PreferredAuthentications=password -o NumberOfPasswordPrompts=1 -o ConnectTimeout=5 -o UserKnownHostsFile=/dev/null \
        -o StrictHostKeyChecking=no -p "$port" "${user:-root}@127.0.0.1" "$@"
}
stop() {
    remote 'sync; systemctl --no-block poweroff' || :
    for i in {1..60}; do kill -0 "$pid" 2>/dev/null || break; sleep 1; done
    if kill -0 "$pid" 2>/dev/null; then return 1; fi
    wait "$pid"
    trap - EXIT
}
run 68181301 system -drive file=target,if=none,format=raw,id=dest -device virtio-blk-device,drive=dest,serial=kingdest \
    -drive file=payload,if=none,format=raw,readonly=on,id=src -device virtio-blk-device,drive=src,serial=kingsrc
remote 'bash -se' <<'END'
set -euo pipefail
mount -o ro /dev/disk/by-id/virtio-kingsrc /mnt
cd /mnt
source write.sh
dev=$(realpath -e /dev/disk/by-id/virtio-kingdest)
target=sd
mode=--emmc
preflight
write_system
mount -o ro "${dev}2" /media
test -s /media/opt/king-install/armed
test "$(df -B1 --output=size /media | tail -1)" -gt 2200000000
(cd /media/opt/king-install; sha256sum -c SHA256SUMS)
umount /media
target=emmc
preflight
write_system
END
stop
run 68181302 target
stop
