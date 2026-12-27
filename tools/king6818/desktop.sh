#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
mkdir -p /etc/lightdm/lightdm.conf.d /etc/X11/xorg.conf.d /usr/share/backgrounds \
    /var/lib/lightdm /etc/xdg/autostart /etc/profile.d
install -m644 /king/art/background.jpeg /usr/share/backgrounds/king6818.jpeg
/bin/bash /king/wallpaper.sh
install -m755 /king/system/xorg-prepare /king/system/king-desktop /usr/local/sbin/
# xfwm4 starts before XDG autostart. Its automatic GLX backend may abort
# without GLX_EXT_texture_from_pixmap even when Glamor is using Lima.
for home in /etc/skel /home/neko; do
    # Xfce Terminal 1.0 links Xfconf but still reads terminalrc.
    # king-desktop sets the newer Xfconf preferences on first login.
    install -Dm644 /king/system/terminalrc "$home/.config/xfce4/terminal/terminalrc"
    install -Dm644 /king/system/xfwm4.xml \
        "$home/.config/xfce4/xfconf/xfce-perchannel-xml/xfwm4.xml"
done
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
if [[ $DISTRO == alma9 ]]; then
    # xfce4-notifyd 0.8 creates STRICT tables. Scope the newer library to
    # this process, without changing the system linker path or child apps.
    lib=/usr/local/lib/king6818/notifyd
    daemon=/usr/lib64/xfce4/notifyd/xfce4-notifyd
    entry=/etc/xdg/autostart/xfce4-notifyd.desktop
    test -x "$daemon"
    install -Dm644 /board/notifyd/libsqlite3.so.0 "$lib/libsqlite3.so.0"
    install -Dm644 /board/notifyd/copyright /usr/share/licenses/king6818-notifyd/copyright
    exec_line="/lib/ld-linux-aarch64.so.1 --library-path $lib $daemon"
    grep -Fxq "Exec=$daemon" "$entry"
    sed -i "s|^Exec=.*|Exec=$exec_line|" "$entry"
fi

for program in startxfce4 xfconf-query lightdm ibus-daemon; do command -v "$program"; done

if [[ $DISTRO == debian1[23] || $DISTRO == alma9 ]]; then
    theme=/usr/share/plymouth/themes/chocola
    mkdir -p "$theme/images" /etc/plymouth
    install -m644 /board/chocola/chocola.plymouth "$theme/"
    install -m644 /board/chocola/images/*.png "$theme/images/"
    printf '[Daemon]\nTheme=chocola\nShowDelay=0\n' >/etc/plymouth/plymouthd.conf
    install -Dm644 /king/system/plymouth-start.conf \
        /etc/systemd/system/plymouth-start.service.d/king6818.conf
    test -x /usr/sbin/plymouthd
    test -x /usr/bin/plymouth
    plugins=/usr/lib/aarch64-linux-gnu/plymouth
    if [[ $DISTRO == alma9 ]]; then plugins=/usr/lib64/plymouth; fi
    test -s "$plugins/two-step.so"
    test -s "$plugins/renderers/drm.so"
    test -s "$plugins/renderers/frame-buffer.so"
    test -e /usr/lib/systemd/system/sysinit.target.wants/plymouth-start.service
fi
