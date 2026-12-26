#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Called in the build directory. Use only relative paths in debugfs commands.
set -euo pipefail
here=$(dirname "$(realpath "$0")")
export LC_ALL=C
f=debian-13-genericcloud-arm64.tar.xz
if [[ ! -s $f ]]; then
    curl -fL --retry 3 https://cloud.debian.org/images/cloud/trixie/20261217-2695/debian-13-genericcloud-arm64-20261217-2695.tar.xz -o "$f.tmp"
    mv "$f.tmp" "$f"
fi
sha512sum -c "$here/trixie.sha512"
tar xf "$f" disk.raw
dd if=disk.raw of=root.ext4 bs=1M skip=128 count=2943 conv=sparse status=none
unlink disk.raw
e2fsck -fp root.ext4 || test "$?" = 1
resize2fs root.ext4 1280M
tune2fs -m 1 -L KINGROOT root.ext4
debugfs -R 'cat /etc/debian_version' root.ext4 | grep '^13\.'
for dir in /root/.ssh /etc/ssh; do
    entries=$(debugfs -R "ls $dir" root.ext4)
    if grep -Eq "authorized_keys|ssh_host_|id_(rsa|ecdsa|ed25519)" <<<"$entries"; then exit 1; fi
done
mkdir -p system
cp -r "$here/system/." system/
echo king6818 >system/hostname
printf '127.0.0.1 localhost\n127.0.1.1 king6818\n::1 localhost ip6-localhost ip6-loopback\n' >system/hosts
ver=$(cat linux/include/config/kernel.release)
mods=stage/lib/modules/$ver
mkdir -p "$mods"
while read -r obj; do
    ko=linux/${obj%.o}.ko
    test "$(modinfo -F vermagic "$ko" | cut -d' ' -f1)" = "$ver"
    cp "$ko" "$mods/"
    basename "$ko"
done <linux/modules.order >"$mods/modules.order"
cp linux/modules.builtin{,.modinfo} "$mods/"
depmod -b stage "$ver"
grep -q 's5p6818_tmu' "$mods/modules.alias"
python3 "$here/../../drivers/media/platform/chips-media/coda/s5p6818-fw.py" coda.bin
put() {
    printf 'write %s %s\nset_inode_field %s mode 0100%s\n' "$1" "$2" "$2" "${3:-644}"
}
{
    for d in /boot/king /etc/fastfetch /etc/systemd/sleep.conf.d /usr/lib/firmware /usr/lib/firmware/nexell "/usr/lib/modules/$ver"; do
        if ! debugfs -R "stat $d" root.ext4 2>/dev/null | grep 'Type: directory' >/dev/null; then
            printf 'mkdir %s\nset_inode_field %s mode 040755\n' "$d" "$d"
        fi
    done
    for file in fstab hosts hostname ssh/sshd_config; do
        echo "rm /etc/$file"
        put "system/${file##*/}" "/etc/$file"
    done
    put /dev/null /etc/cloud/cloud-init.disabled
    put system/king-accounts.init /etc/king-accounts.init 600
    put system/00-king.network /etc/systemd/network/00-king.network
    put system/king-sleep.conf /etc/systemd/sleep.conf.d/king6818.conf
    put system/fastfetch.jsonc /etc/fastfetch/config.jsonc
    put coda.bin /usr/lib/firmware/nexell/s5p6818-coda960.bin
    for file in "$mods"/*; do put "$file" "/usr/lib/modules/$ver/${file##*/}"; done
    for file in king-online king-start king-status king-pll-stop; do
        put "system/$file" "/usr/local/sbin/$file" 755
    done
    for file in system/*.service; do
        name=${file##*/}
        unit=/etc/systemd/system/$name
        put "$file" "$unit"
        target=multi-user
        if [[ $name == king-cpus.service ]]; then target=sysinit; fi
        echo "symlink /etc/systemd/system/$target.target.wants/$name $unit"
    done
    for name in grub-common systemd-networkd-wait-online; do
        echo "symlink /etc/systemd/system/$name.service /dev/null"
    done
} >edit
debugfs -w -f edit root.ext4 >edit.log 2>edit.err
if tail -n +2 edit.err | grep .; then exit 1; fi
e2fsck -fn root.ext4
