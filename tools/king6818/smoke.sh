#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Run the packaged writer in an isolated VM. No host block devices or sudo.
set -euo pipefail
cd "$1"
distro=${2:?distro}
profile=${3:?profile}
name=king6818-$distro-$profile-arm64
(cd dist; sha256sum -c SHA256SUMS)
check=$(mktemp -d check.XXXXXX)
tar xzf "dist/$name.tar.gz" -C "$check"
cd "$check"
(cd "$name"; sha256sum -c SHA256SUMS)
printf '%s\n' '#!/bin/sh' 'echo www.nekopara.uk' >askpass
chmod 700 askpass
export SSH_ASKPASS=$PWD/askpass SSH_ASKPASS_REQUIRE=force DISPLAY=:0
root_bytes=$(xz --robot -l "$name/root.ext4.xz" | awk '$1 == "totals" {print $5}')

truncate -s "$((root_bytes+67108864))" system
sfdisk system <<END
label: dos
label-id: 0x68181301
start=8192, size=65536, type=83
start=73728, type=83
END
xz -dc "$name/root.ext4.xz" | dd of=system bs=1M seek=36 conv=notrunc,sparse status=none
xz -dc "$name/sd.boot.xz" | dd of=system bs=1M seek=4 conv=notrunc,sparse status=none
# Exercise the common destructive writer on both Debian minimal images on virtual devices only.
if [[ $distro-$profile == debian1[23]-minimal ]]; then
    mkfs.ext4 -q -F -d "$name" payload 2304M
    truncate -s "$((root_bytes+3221225472))" target
fi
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
        -append "console=ttyAMA0 root=PARTUUID=$id-02 rootwait ro loglevel=7 net.ifnames=0 panic=5 systemd.journald.forward_to_console=1 systemd.show_status=1" \
        -drive file="$boot",if=none,format=raw,id=os -device virtio-blk-device,drive=os \
        -netdev user,id=net,hostfwd=tcp:127.0.0.1:$port-:22 -device virtio-net-device,netdev=net \
        -device virtio-rng-device "$@" >"$boot.log" 2>&1 </dev/null &
    pid=$!
    trap 'kill "$pid" 2>/dev/null || :; wait "$pid" || :; tail -35 "$boot.log"' EXIT
    local deadline=$((SECONDS + 180))
    until remote true 2>>"ssh-$boot.log"; do
        kill -0 "$pid"
        if (( SECONDS >= deadline )); then
            echo "$distro/$profile: root SSH unavailable after 180s on $boot" >&2
            tail -12 "ssh-$boot.log" >&2
            return 1
        fi
        sleep 1
    done
    # Do not let the userspace hotplug fallback hide an SMP boot failure.
    grep -Fq 'SMP: Total of 8 processors activated.' "$boot.log"
    user=neko remote 'echo www.nekopara.uk | sudo -S true'
    remote 'set -e
        uname -r
        cat /etc/os-release
        test "$(cat /sys/devices/system/cpu/online)" = 0-7
        findmnt -n -o SOURCE,FSTYPE,OPTIONS /
        findmnt -n -o OPTIONS / | grep -Eq "(^|,)rw(,|$)"
        mountpoint /sys
        mountpoint /sys/fs/cgroup
        mountpoint /boot/king
        test ! -e /opt/king-install/armed
        id -nG neko | grep -Ew "sudo|wheel"
        test -e /lib/modules/$(uname -r)/king6818-cpufreq.ko'
    if [[ $distro == debian12 ]]; then
        remote 'set -e
            . /etc/os-release
            test "$ID" = debian
            test "$VERSION_CODENAME" = bookworm'
        if [[ $profile == desktop ]]; then
            remote 'set -e
                command -v nm-applet
                command -v light-locker
                grep -Fxq /usr/sbin/lightdm /etc/X11/default-display-manager'
        fi
    fi
    if [[ $distro == alma9 ]]; then
        remote 'set -e
            systemctl is-active --quiet systemd-logind.service
            systemctl is-active --quiet getty.target
            test "$(loginctl show-session self -p Name --value)" = root'
        if [[ $profile == desktop ]]; then
            remote 'set -e
                test ! -L /etc/systemd/system/getty.target.wants/getty@tty1.service
                lib=/usr/local/lib/king6818/notifyd
                daemon=/usr/lib64/xfce4/notifyd/xfce4-notifyd
                ld=/lib/ld-linux-aarch64.so.1
                grep -Fxq "Exec=$ld --library-path $lib $daemon" /etc/xdg/autostart/xfce4-notifyd.desktop
                "$ld" --library-path "$lib" --list "$daemon" | grep -F "$lib/libsqlite3.so.0"
                "$ld" --library-path "$lib" /usr/bin/python3 -c "import sqlite3; sqlite3.connect(\":memory:\").execute(\"CREATE TABLE t(x TEXT) STRICT\")"'
        fi
    fi
    if [[ $profile == desktop && ( $distro == debian1[23] || $distro == alma9 ) ]]; then
        remote 'set -e
            grep -Fxq Theme=chocola /etc/plymouth/plymouthd.conf
            test -s /usr/share/plymouth/themes/chocola/images/animation-00.png
            test -s /usr/share/plymouth/themes/chocola/images/progress-00.png
            test -s /etc/systemd/system/plymouth-start.service.d/king6818.conf'
    else
        remote 'test ! -e /usr/share/plymouth/themes/chocola/chocola.plymouth'
    fi
    if [[ $profile == desktop ]]; then
        remote 'set -e
            test -s /usr/share/backgrounds/king6818.jpeg
            test /usr/share/backgrounds/xfce/xfce-x.svg -ef /usr/share/backgrounds/king6818.jpeg
            grep -q king6818.jpeg /etc/xdg/xfce4/xfconf/xfce-perchannel-xml/xfce4-desktop.xml
            grep -q xpresent /home/neko/.config/xfce4/xfconf/xfce-perchannel-xml/xfwm4.xml
            grep -q xpresent /etc/skel/.config/xfce4/xfconf/xfce-perchannel-xml/xfwm4.xml
            grep -Fxq "setting xfce4-panel /panels/dark-mode bool false" /usr/local/sbin/king-desktop
            command -v startxfce4
            command -v lightdm'
    else
        remote 'test ! -e /usr/share/backgrounds/king6818.jpeg'
    fi
}
remote() {
    ssh -F /dev/null -o PubkeyAuthentication=no -o PreferredAuthentications=password -o NumberOfPasswordPrompts=1 -o ConnectTimeout=5 -o UserKnownHostsFile=/dev/null \
        -o StrictHostKeyChecking=no -p "$port" "${user:-root}@127.0.0.1" "$@"
}
stop() {
    remote 'sync; if command -v systemctl >/dev/null; then systemctl --no-block poweroff; else poweroff; fi' || :
    for i in {1..60}; do kill -0 "$pid" 2>/dev/null || break; sleep 1; done
    if kill -0 "$pid" 2>/dev/null; then return 1; fi
    wait "$pid"
    trap - EXIT
}
if [[ $distro-$profile != debian1[23]-minimal ]]; then
    run 68181301 system
    stop
    exit 0
fi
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
resolution=720p
overclock=1
preflight
write_system
mount -o ro "${dev}2" /media
test -s /media/opt/king-install/armed
overclock=$(cat /media/opt/king-install/overclock)
test "$overclock" = 1
test -x /media/opt/king-install/install-ui
test "$(readlink /media/etc/systemd/system/default.target)" = /usr/lib/systemd/system/multi-user.target
test "$(readlink /media/etc/systemd/system/getty@tty1.service)" = /dev/null
test "$(df -B1 --output=size /media | tail -1)" -gt 2200000000
(cd /media/opt/king-install; sha256sum -c SHA256SUMS)
umount /media
mount -o ro "${dev}1" /media
resolution=$(sed -n 's/^resolution=//p' /media/boot.ini)
test "$resolution" = 720p
grep -Fxq overclock=0 /media/boot.ini
umount /media
target=emmc
preflight
write_system
END
stop
run 68181302 target
remote 'grep -Fxq resolution=720p /boot/king/boot.ini && grep -Fxq overclock=1 /boot/king/boot.ini'
stop
