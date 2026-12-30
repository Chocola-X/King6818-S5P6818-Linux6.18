#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Runs inside a disposable arm64 container with read-only build inputs.
set -eu
test "$(uname -m)" = aarch64
set -- $(cat "/king/packages/$DISTRO")
if [ "$PROFILE" = desktop ]; then
    set -- "$@" $(cat /king/packages/desktop "/king/packages/$DISTRO.desktop")
fi
case "$DISTRO" in
debian12|debian13)
    export DEBIAN_FRONTEND=noninteractive
    sed -i 's/^Components: main$/Components: main non-free-firmware/' /etc/apt/sources.list.d/debian.sources
    cat >/etc/apt/preferences.d/king6818 <<'PIN'
Package: linux-image-* linux-headers-* linux-kbuild-* linux-modules-*
Pin: version *
Pin-Priority: -1
PIN
    apt-get update
    apt-get install -y --no-install-recommends "$@"
    apt-get clean
    find /var/lib/apt/lists -type f -delete
    unlink /usr/sbin/policy-rc.d || :
    admin=sudo
    ssh=ssh
    ;;
alma9)
    echo 'excludepkgs=kernel kernel-core kernel-modules* kernel-devel* kernel-debug* kernel-rt*' >>/etc/dnf/dnf.conf
    if [ "$PROFILE" = desktop ]; then
        dnf -y install epel-release dnf-plugins-core
        dnf config-manager --set-enabled crb
    fi
    dnf -y --setopt=install_weak_deps=False --setopt=tsflags=nodocs install "$@"
    dnf clean all
    mkdir -p /lib/firmware /usr/share/licenses/king6818-realtek
    cp -r /board/realtek/rtl* /lib/firmware/
    cp /board/realtek/copyright /usr/share/licenses/king6818-realtek/
    mkdir -p /etc/selinux
    printf 'SELINUX=disabled\nSELINUXTYPE=targeted\n' >/etc/selinux/config
    admin=wheel
    ssh=sshd
    ;;
alpine325)
    apk add --no-cache "$@" '!linux-lts' '!linux-virt' '!linux-stable' '!linux-rpi' '!linux-lts6.18' '!linux-virt6.18'
    admin=wheel
    ;;
*) exit 2 ;;
esac
for tool in bash sshd ssh-keygen sudo useradd chpasswd mountpoint sfdisk blockdev findmnt blkid lsblk e2fsck tune2fs resize2fs xz cmp; do
    command -v "$tool" >/dev/null || { echo "Missing: $tool"; exit 1; }
done
mkdir -p /boot/king /usr/local/sbin /lib/firmware/nexell /lib/modules /etc/sudoers.d /etc/NetworkManager/conf.d
cp -a /board/lib/modules/. /lib/modules/
chown -R root:root /lib/modules
mkdir -p /etc/fastfetch
install -m644 /king/system/fastfetch.jsonc /etc/fastfetch/config.jsonc
install -m644 /coda.bin /lib/firmware/nexell/s5p6818-coda960.bin
install -m644 /king/system/fstab /etc/fstab
install -m600 /king/system/sshd_config /etc/ssh/sshd_config
for key in /etc/ssh/ssh_host_*; do if [ -f "$key" ]; then unlink "$key"; fi; done
printf '[main]\ndns=default\nrc-manager=file\n' >/etc/NetworkManager/conf.d/king.conf
for tool in king-start king-online king-status king-pll-stop king-zram; do
    install -m755 "/king/system/$tool" /usr/local/sbin/
done
echo 'neko ALL=(ALL:ALL) ALL' >/etc/sudoers.d/king6818
chmod 440 /etc/sudoers.d/king6818
useradd -m -s /bin/bash -G "$admin" neko
for group in video render audio input plugdev netdev; do
    if grep -q "^$group:" /etc/group; then usermod -aG "$group" neko; fi
done
printf 'root:www.nekopara.uk\nneko:www.nekopara.uk\n' | chpasswd
if [ "$PROFILE" = desktop ]; then /bin/bash /king/desktop.sh; fi
if [ "$DISTRO" = alpine325 ]; then
    sed -i '/^UsePAM/d' /etc/ssh/sshd_config
    install -m755 /king/system/king-openrc /etc/init.d/king6818
    # The exported container will boot as a full machine. OpenRC's container
    # detection can suppress sysfs, root, fsck and localmount together.
    printf '\nrc_sys=""\nrc_cgroup_mode="unified"\n' >>/etc/rc.conf
    for s in devfs dmesg procfs sysfs cgroups udev udev-trigger udev-settle; do rc-update add "$s" sysinit; done
    for s in modules sysctl hostname bootmisc syslog loopback fsck root localmount; do rc-update add "$s" boot; done
    for s in dbus networkmanager sshd bluetooth king6818; do rc-update add "$s" default; done
    for s in killprocs savecache mount-ro; do rc-update add "$s" shutdown; done
    if [ "$PROFILE" = desktop ]; then
        for s in elogind polkit lightdm; do rc-update add "$s" default; done
    fi
    if ! grep -q "openrc sysinit" /etc/inittab; then
        cat >/etc/inittab <<'INIT'
::sysinit:/sbin/openrc sysinit
::sysinit:/sbin/openrc boot
::wait:/sbin/openrc default
tty1::respawn:/sbin/getty 38400 tty1
::ctrlaltdel:/sbin/reboot
::shutdown:/sbin/openrc shutdown
INIT
    fi
    # UART0 is ttySAC0 on KING6818 and ttyAMA0 on QEMU virt.
    install -m755 /king/system/king-serial-getty /usr/local/sbin/king-serial-getty
    sed -i '/^ttyAMA0::/d; /^ttySAC0::/d; /::respawn:.*king-serial-getty$/d' /etc/inittab
    echo '::respawn:/usr/local/sbin/king-serial-getty' >>/etc/inittab
    for tty in ttySAC0 ttyAMA0; do
        grep -Fxq "$tty" /etc/securetty || echo "$tty" >>/etc/securetty
    done
else
    mkdir -p /etc/systemd/system /etc/systemd/sleep.conf.d
    install -m644 /king/system/king-sleep.conf /etc/systemd/sleep.conf.d/king6818.conf
    for unit in cpus hostkey pll status install zram; do
        install -m644 "/king/system/king-$unit.service" /etc/systemd/system/
    done
    enable() { systemctl --root=/ add-wants "$1.target" "$2.service"; }
    enable sysinit king-cpus
    enable multi-user king-hostkey
    if [ "$DISTRO" = alma9 ]; then
        # EL9's container image can omit the remount job. Both U-Boot and
        # QEMU start with ro. Let the native unit run after root fsck.
        systemctl --root=/ unmask systemd-remount-fs.service
        # Restore PAM sessions, polkit authentication and virtual consoles.
        systemctl --root=/ unmask systemd-logind.service getty.target
        if [ "$PROFILE" = desktop ]; then
            # LightDM owns tty1. Leave serial and on-demand gettys alone.
            systemctl --root=/ disable getty@tty1.service
        fi
        enable local-fs systemd-remount-fs
        test -x /usr/lib/systemd/systemd-remount-fs
        test -L /etc/systemd/system/local-fs.target.wants/systemd-remount-fs.service
        # Use the same first-boot generator as Debian. EL's template discards
        # ssh-keygen stderr and would otherwise race our generator.
        systemctl --root=/ mask sshd-keygen@.service
        mkdir -p /etc/systemd/system/sshd.service.d
        cat >/etc/systemd/system/sshd.service.d/king-hostkey.conf <<'END'
[Unit]
Requires=king-hostkey.service
After=king-hostkey.service
END
    fi
    for unit in king-pll king-status king-install king-zram "$ssh" NetworkManager bluetooth; do
        enable multi-user "$unit"
    done
    systemctl --root=/ mask NetworkManager-wait-online.service
    if [ "$PROFILE" = desktop ]; then
        install -m644 /king/system/king-xorg.service /etc/systemd/system/
        enable graphical king-xorg
        ln -sf /usr/lib/systemd/system/lightdm.service /etc/systemd/system/display-manager.service
        test -e /etc/systemd/system/display-manager.service
        case "$DISTRO" in
            debian12|debian13) echo /usr/sbin/lightdm >/etc/X11/default-display-manager ;;
        esac
        systemctl --root=/ set-default graphical.target
    else
        systemctl --root=/ set-default multi-user.target
    fi
    : >/etc/machine-id
fi
test -x /sbin/init
test -s /etc/fstab
test -s /etc/ssh/sshd_config
for file in /lib/firmware/rtlwifi/rtl8723bu_nic.bin /lib/firmware/rtl_bt/rtl8723b_fw.bin; do
    if [ ! -s "$file" ] && [ ! -s "$file.xz" ] && [ ! -s "$file.zst" ]; then
        echo "Missing board firmware: $file" >&2
        exit 1
    fi
done
