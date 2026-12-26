#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
cd "$1"
name=king6818-debian13-minimal-arm64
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
xz -2 -T2 -c root.ext4 >"$name/root.ext4.xz"
cp "$here"/{flash.sh,write.sh,install-emmc.sh,README.md} "$name/"
{
    echo "linux=$(git -C "$here" rev-parse HEAD)"
    echo "kernel=$ver"
    echo "uboot=$(cat fw/sd/uboot.commit)"
    echo "debian=13-genericcloud-arm64-20261217-2695"
    cat "$here/trixie.sha512"
} >"$name/VERSIONS"
(cd "$name"; sha256sum *.sh *.fw *.xz README.md VERSIONS >SHA256SUMS)
tar --owner=0 --group=0 -cf - "$name" | gzip -1 >"dist/$name.tar.gz"
cp "$name/VERSIONS" dist/
(cd dist; sha256sum "$name.tar.gz" VERSIONS >SHA256SUMS)
