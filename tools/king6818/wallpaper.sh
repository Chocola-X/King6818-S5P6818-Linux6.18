#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# Seed the desktop before xfdesktop starts. Never overwrite the user's session.
set -euo pipefail
wall=/usr/share/backgrounds/king6818.jpeg
dir=/etc/xdg/xfce4/xfconf/xfce-perchannel-xml
mkdir -p "$dir" /usr/share/backgrounds/xfce
# xfdesktop's built-in fallback is used for previously unseen monitor IDs.
ln -sfn "$wall" /usr/share/backgrounds/xfce/xfce-x.svg
{
    echo '<?xml version="1.0" encoding="UTF-8"?>'
    echo '<channel name="xfce4-desktop" version="1.0">'
    echo '<property name="backdrop" type="empty"><property name="screen0" type="empty">'
    for monitor in HDMI-1 HDMI-A-1 0; do
        echo "<property name=\"monitor$monitor\" type=\"empty\">"
        for n in 0 1 2 3; do
            echo "<property name=\"workspace$n\" type=\"empty\">"
            echo "<property name=\"last-image\" type=\"string\" value=\"$wall\"/>"
            echo '<property name="image-style" type="int" value="5"/></property>'
        done
        echo '</property>'
    done
    echo '</property></property></channel>'
} >"$dir/xfce4-desktop.xml"
