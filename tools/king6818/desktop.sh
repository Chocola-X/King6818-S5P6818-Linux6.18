#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
mkdir -p /etc/lightdm/lightdm.conf.d /etc/X11/xorg.conf.d /usr/share/backgrounds \
    /var/lib/lightdm /etc/xdg/autostart /etc/profile.d
install -m644 /king/art/background.jpeg /usr/share/backgrounds/king6818.jpeg
install -m755 /king/system/xorg-prepare /king/system/king-desktop /usr/local/sbin/
greeter=$(find /usr/share/xgreeters -name '*gtk*.desktop' -print -quit)
session=$(find /usr/share/xsessions -iname 'xfce*.desktop' -print -quit)
test -n "$greeter" && test -n "$session" || exit 1
cat >/etc/lightdm/lightdm.conf <<END
[Seat:*]
greeter-session=$(basename "$greeter" .desktop)
user-session=$(basename "$session" .desktop)
greeter-hide-users=false
allow-guest=false
END
cat >/etc/lightdm/lightdm-gtk-greeter.conf <<'END'
[greeter]
background=/usr/share/backgrounds/king6818.jpeg
user-background=false
theme-name=Adwaita
icon-theme-name=Adwaita
END

mkdir -p /var/lib/lightdm/.cache/lightdm-gtk-greeter
printf '[greeter]\nlast-user=neko\n' >/var/lib/lightdm/.cache/lightdm-gtk-greeter/state
chown -R lightdm: /var/lib/lightdm
cat >/etc/xdg/autostart/king-desktop.desktop <<'END'
[Desktop Entry]
Type=Application
Name=KING6818 desktop defaults
OnlyShowIn=XFCE;
Exec=/usr/local/sbin/king-desktop
END
cat >/etc/profile.d/king-input.sh <<'END'
export GTK_IM_MODULE=ibus QT_IM_MODULE=ibus XMODIFIERS=@im=ibus
END
for program in startxfce4 xfconf-query lightdm ibus-daemon; do command -v "$program"; done
