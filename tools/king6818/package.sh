#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
cd "$1"
export DISTRO=${2:?distro} PROFILE=${3:?profile}
name=king6818-$DISTRO-$PROFILE-arm64
mkdir "$name" dist
ver=$(cat linux/include/config/kernel.release)
image=linux/arch/arm64/boot/Image
grep -aFq "Linux version $ver (Chocola@Nekopara.uk)" "$image"
# Must match the staging and unpack limits of U-Boot kingload.
test "$(stat -c%s "$image.gz")" -le $((16*1024*1024))
test "$(stat -c%s "$image")" -le $((32*1024*1024))
cmp fw/{sd,emmc}/uboot.commit
for mode in sd emmc; do
    fw=fw/$mode
    (cd "$fw"; sha256sum -c SHA256SUMS)
    id=68181301; port=0
    if [[ $mode == emmc ]]; then id=68181302; port=2; fi
    grep -aq "root=PARTUUID=$id-02 " "$fw/fip-nonsecure.img"
    test "$(od -An -tu1 -j80 -N1 "$fw/bl1-king6818-2g.bin")" -eq "$port"
    grep -aFq "if kingload; then" "$fw/fip-nonsecure.img" || {
        echo "U-Boot lacks KING6818 gzip support. Update U-Boot first." >&2
        exit 1
    }
    grep -aFq 'king,hdmi-vic' "$fw/fip-nonsecure.img"
    grep -Fxq 'overclock=0' "$fw/boot/boot.ini"
    for oc in 0 1; do
        grep -aFq "king6818_cpufreq.overclock=$oc" "$fw/fip-nonsecure.img"
    done
    grep -Fxq 'resolution=1080p' "$fw/boot/boot.ini"
    boot=boot-$mode
    mkdir -p "$boot"
    cp "$image.gz" "$fw"/boot/{logo.bmp,background.bmp,boot.ini} "$boot/"
    cp "linux/arch/arm64/boot/dts/nexell/s5p6818-king6818-$mode.dtb" "$boot/king6818.dtb"
    test "$(fdtget "$boot/king6818.dtb" / model)" = KING6818
    mkfs.ext4 -q -F -L KINGBOOT -O ^64bit,^metadata_csum,^metadata_csum_seed,^orphan_file,^has_journal -b 4096 -I 256 -d "$boot" "$boot.ext4" 32M
    for file in Image.gz king6818.dtb background.bmp logo.bmp boot.ini; do
        for field in uid gid; do echo "set_inode_field /$file $field 0"; done
    done | debugfs -w "$boot.ext4" >/dev/null
    e2fsck -fn "$boot.ext4"
    debugfs -R 'cat /Image.gz' "$boot.ext4" | gzip -dc | cmp - "$image"
    # Sector zero belongs to sfdisk. Firmware covers sectors 1..8191.
    file="$name/$mode.fw"
    : >"$file"
    truncate -s $((8191*512)) "$file"
    put() {
        test "$(stat -c%s "$fw/$1")" -le "$((($3-$2)*512))"
        dd if="$fw/$1" of="$file" bs=512 seek="$(($2-1))" conv=notrunc status=none
    }
    put bl1-king6818-2g.bin 1 129
    put fip-loader.img 129 769
    put fip-secure.img 769 3841
    put fip-nonsecure.img 3841 5889
    xz -2 -T2 -c "$boot.ext4" >"$name/$mode.boot.xz"
done
"$here/rootfs.sh"
xz -6 -T2 -c root.ext4 >"$name/root.ext4.xz"
unlink root.ext4
cp install-ui install.bgra.xz "$name/"
cp "$here"/{flash.sh,write.sh,install-emmc.sh,README.md} "$name/"
{
    echo "linux=$(git -C "$here" rev-parse HEAD)"
    echo "kernel=$ver"
    echo "uboot=$(cat fw/sd/uboot.commit)"
    echo "variant=$DISTRO-$PROFILE"
    cat base.version
} >"$name/VERSIONS"
(cd "$name"; sha256sum install-ui *.sh *.fw *.xz README.md VERSIONS >SHA256SUMS)
tar --owner=0 --group=0 -cf - "$name" | gzip -1 >"dist/$name.tar.gz"
unlink "$name/root.ext4.xz"
bytes=$(stat -c%s "dist/$name.tar.gz")
echo "$name: $bytes bytes"
(( bytes <= 1900000000 )) || { echo 'Archive exceeds 1.9 GB' >&2; exit 1; }
cp "$name/VERSIONS" dist/
(cd dist; sha256sum "$name.tar.gz" VERSIONS >SHA256SUMS)
