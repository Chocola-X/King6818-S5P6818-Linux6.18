#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
mkdir -p /etc/lightdm/lightdm.conf.d /etc/X11/xorg.conf.d /usr/share/backgrounds \
    /var/lib/lightdm /etc/xdg/autostart /etc/profile.d
install -m644 /king/art/background.jpeg /usr/share/backgrounds/king6818.jpeg
install -m755 /king/system/xorg-prepare /king/system/king-desktop /usr/local/sbin/
# Reuse the distro's button artwork and recolor its symbolic XPM palette.
theme=/usr/share/themes/King-Sakura/xfwm4
if [[ -f /usr/share/themes/Default/xfwm4/themerc ]]; then
    mkdir -p "$theme"
    cp -r /usr/share/themes/Default/xfwm4/. "$theme/"
    sed -i '/^\(in\)\?active_text_color=/d' "$theme/themerc"
    cat >>"$theme/themerc" <<'END'

active_color_2=#e7daf6
active_mid_2=#c8b6e2
active_hilight_2=#fff8fc
active_text_color=#49365f
inactive_color_2=#fff8fc
inactive_mid_2=#eee5f4
inactive_text_color=#685d76
END
fi
for home in /etc/skel /home/neko /var/lib/lightdm; do
    install -Dm644 /king/art/gtk.css "$home/.config/gtk-3.0/gtk.css"
done
# Pre-1.1 terminals use terminalrc instead of the Xfconf channel.
if ! grep -aq 'xfconf_channel_get' /usr/bin/xfce4-terminal; then
    mkdir -p /etc/skel/.config/xfce4/terminal /home/neko/.config/xfce4/terminal
    cat >/etc/skel/.config/xfce4/terminal/terminalrc <<'END'
[Configuration]
ColorUseTheme=FALSE
ColorBackground=#302340
ColorForeground=#fff2fa
BackgroundMode=TERMINAL_BACKGROUND_TRANSPARENT
BackgroundDarkness=0.85
END
    cp /etc/skel/.config/xfce4/terminal/terminalrc /home/neko/.config/xfce4/terminal/
fi
chown -R neko: /home/neko/.config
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
