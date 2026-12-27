#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
here=$(dirname "$(realpath "$0")")
case "$DISTRO" in
    debian13) base=debian:13-slim ;;
    debian12) base=debian:12-slim ;;
    alpine325) base=alpine:3.25 ;;
    alma9) base=almalinux:9 ;;
    *) exit 2 ;;
esac
[[ $PROFILE == minimal || $PROFILE == desktop ]]
docker pull --platform linux/arm64 "$base"
docker image inspect --format '{{index .RepoDigests 0}}' "$base" >base.version
if [[ $PROFILE == desktop && ( $DISTRO == debian1[23] || $DISTRO == alma9 ) ]]; then
    bash "$here/fetch-chocola.sh"
fi
if [[ $DISTRO == alma9 ]]; then
    # The EL9 linux-firmware RPM alone is over 700 MB. Only ship the board files.
    curl -fLsS --retry 3 https://deb.debian.org/debian/pool/non-free-firmware/f/firmware-nonfree/firmware-realtek_20250410-2_all.deb -o rtl.deb
    echo '925755a9b0891c7dc39bbb73d28ab8f7193d37303b5022e8bc9d458b9b4aaa4e  rtl.deb' | sha256sum -c -
    dpkg-deb -x rtl.deb rtl
    mkdir -p stage/realtek/{rtlwifi,rtl_bt}
    cp rtl/usr/lib/firmware/rtl_bt/rtl8723b_fw.bin stage/realtek/rtl_bt/
    cp rtl/usr/lib/firmware/rtlwifi/rtl8723bu*.bin stage/realtek/rtlwifi/
    cp rtl/usr/share/doc/firmware-realtek/copyright stage/realtek/
    echo 'firmware-realtek=20250410-2' >>base.version
    if [[ $PROFILE == desktop ]]; then
        # Bookworm's arm64 SQLite supports STRICT tables and EL9's glibc 2.34.
        sqlite=3.40.1-2+deb12u2
        curl -fLsS --retry 3 "https://deb.debian.org/debian/pool/main/s/sqlite3/libsqlite3-0_${sqlite}_arm64.deb" -o sqlite.deb
        echo 'a690f7f2aa6435bd1fd7cbbd2216acb9acbb8c48c9721f2c195766375439eb13  sqlite.deb' | sha256sum -c -
        dpkg-deb -x sqlite.deb sqlite
        mkdir -p stage/notifyd
        cp -L sqlite/usr/lib/aarch64-linux-gnu/libsqlite3.so.0 stage/notifyd/
        cp sqlite/usr/share/doc/libsqlite3-0/copyright stage/notifyd/
        echo "notifyd-libsqlite3=$sqlite" >>base.version
    fi
fi
id=$(docker create --platform linux/arm64 -e DISTRO -e PROFILE \
    -v "$here:/king:ro" -v "$PWD/stage:/board:ro" -v "$PWD/coda.bin:/coda.bin:ro" \
    "$base" /bin/sh /king/provision.sh)
trap 'docker rm -v "$id" >/dev/null' EXIT
docker start -a "$id"
test "$(docker inspect --format '{{.State.ExitCode}}' "$id")" = 0
sudo mkdir tree
docker export "$id" | sudo tar --numeric-owner --xattrs -xpf - -C tree
# Never propagate container detection markers into the bootable filesystem.
for marker in tree/.dockerenv tree/run/.containerenv tree/coda.bin; do
    if sudo test -f "$marker"; then sudo unlink "$marker"; fi
done
for stub in tree/board tree/king; do
    if sudo test -d "$stub"; then sudo rmdir "$stub"; fi
done
sudo tee tree/etc/hosts >/dev/null <<'END'
127.0.0.1 localhost
127.0.1.1 king6818
::1 localhost ip6-localhost ip6-loopback
END
echo king6818 | sudo tee tree/etc/hostname >/dev/null
if [[ -L tree/etc/resolv.conf ]]; then sudo unlink tree/etc/resolv.conf; fi
sudo truncate -s0 tree/etc/resolv.conf
if [[ $PROFILE == desktop ]]; then
    for home in etc/skel home/neko; do
        sudo cmp "$here/system/terminalrc" "tree/$home/.config/xfce4/terminal/terminalrc"
    done
    sudo cmp "$here/system/king-desktop" tree/usr/local/sbin/king-desktop
    sudo cmp "$here/art/background.jpeg" tree/usr/share/backgrounds/king6818.jpeg
fi
# Reserve inode/metadata space and room for the first boot. The writer grows it.
mib=$(sudo du -sm tree | cut -f1)
size=$(( (mib*12/10 + 384 + 63) / 64 * 64 ))
truncate -s "${size}M" root.ext4
sudo mkfs.ext4 -q -F -m 1 -L KINGROOT -d tree root.ext4
sudo find tree -xdev -depth -delete
e2fsck -fn root.ext4
