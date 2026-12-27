# KING6818 2 GiB · arm64 刷机包

适用于 KING6818 2 GiB、SDHC0 卡槽、SDHC2 eMMC。有线 DHCP，不预置 Wi-Fi 密码。root 和管理员 neko（sudo）可用控制台或 SSH 登录，初始密码均为 `www.nekopara.uk`。**密码公开，请仅在隔离的可信网络启动，立即用 passwd 和 passwd neko 修改两者。**使用前核对下载页校验和和固件许可。

## 选择版本

`debian13`、`debian12`、`alpine325`、`alma9` 分别对应 Debian 13、Debian 12、Alpine 3.25、AlmaLinux 9。每个平台提供 `minimal` 命令行版与 `desktop` 桌面版。压缩包上限 1,900,000,000 字节，安装后的文件系统会更大。每个包都支持下面两种模式。

桌面版使用 LightDM 和 Xfce，选择 neko 登录。提供浏览器、文件管理器、终端、文本编辑、图片查看、影音播放、中文拼音、网络和音量控制、可移动存储、截图和归档工具。AlmaLinux 使用 bluetoothctl，另两版附带 Blueman。默认壁纸及登录背景来自 art/background.jpeg。首次登录将 Xfce 面板菜单设为浅色，以后可在面板首选项自行修改。

桌面首次登录时开启 Xfwm4 合成，关闭窗口阴影和 GTK 动画。粉色面板背景与深紫终端的不透明度为 85%，窗口装饰为 95%，普通应用内容保持不透明。GTK 3 配色可在 `~/.config/gtk-3.0/gtk.css` 修改。

Xorg 使用 Glamor、MLC RGB0 硬件光标并启用 PageFlip。Xfwm4 默认用 XPresent 同步到 DPC0 垂直消隐中断。升级旧系统时需配套更新显示模块、设备树和 `/usr/local/sbin/xorg-prepare`。若旧用户登录后没有窗口边框，在该用户的桌面终端执行 `xfconf-query -c xfwm4 -p /general/vblank_mode -n -t string -s xpresent` 后重新登录。Alpine 的 GLX 路径可能缺少 `GLX_EXT_texture_from_pixmap`，自动选择 GLX 会导致 Xfwm4 退出。

系统包管理器保留用户空间升级，排除发行版内核。请单独维护 KING6818 的内核安全更新。AlmaLinux 9 使用 EPEL 和 CRB，板级内核未启用 SELinux，系统也禁用 SELinux。Alpine 使用 OpenRC，其余使用 systemd。

AlmaLinux 9 镜像恢复 systemd-logind 和 getty.target。桌面版将 tty1 留给 LightDM，命令行版保留 tty1 登录。EPEL 的 xfce4-notifyd 0.8 使用 SQLite STRICT 表，系统 SQLite 3.34 无法创建。仅桌面版从 Debian 12 的 arm64 包提取经过 SHA-256 校验的 SQLite 3.40.1，安装到 `/usr/local/lib/king6818/notifyd/`。仅通知守护进程通过 XDG 自启动加载它，系统库保持不变。私有库版本记入 VERSIONS，更新时需同步检查下载地址、哈希和 glibc 兼容性。

## Linux 工作站

需要 bash、util-linux（含 sfdisk）、e2fsprogs、xz-utils、coreutils。先运行 `sha256sum -c SHA256SUMS` 校验发布附件，再解压 tar.gz，进入目录。用 `lsblk` 确认整张可移动卡并卸载所有分区，建议基础版至少 4 GB、桌面版至少 8 GB，制作安装卡建议 16 GB。将下面的 /dev/sdX 换成实际整盘路径。两个命令只选一个，都会清空这张卡。

```sh
sudo ./flash.sh /dev/sdX --sd
sudo ./flash.sh /dev/sdX --emmc
```

两个命令均可追加 `--resolution 720p` 或 `--resolution 1080p`，默认 1080p60。例如 `sudo ./flash.sh /dev/sdX --sd --resolution 720p`。安装卡会将所选模式传给 eMMC。以后可修改实际启动盘的 `/boot/king/boot.ini` 中的 `resolution=1080p` 或 `resolution=720p`，保存并重启。文件请保持在 1024 字节以内。

U-Boot 按该模式输出，Linux 在显示器支持时优先沿用。桌面保存的显示设置可能覆盖初始模式。显示器若不支持当前输出，可在另一台 Linux 电脑上挂载启动盘第一分区修改 boot.ini。

### CPU 超频选项

两个模式默认关闭超频，常规上限 1.4 GHz。只有明确追加 `--overclock` 才请求实验性 1.5 GHz Boost，例如 `sudo ./flash.sh /dev/sdX --emmc --resolution 720p --overclock`。此选项对安装后的系统生效，专用安装卡本身始终关闭超频，写入期间仍限频 1.2 GHz。批量制卡建议使用默认值。超频可能导致死机或数据损坏，仅在特定样片验证过。

新固件在启动时读取 `/boot/king/boot.ini` 中唯一的 `overclock=1`，传入 `king6818_cpufreq.overclock=1`。改为 `overclock=0` 并重启即可恢复默认。开关只改变初始 Boost 状态，不改变调频电压表，不锁定频率。用 `cat /proc/cmdline`、`cat /sys/devices/system/cpu/cpufreq/boost` 和 `cat /sys/devices/system/cpu/cpufreq/policy0/scaling_max_freq` 检查实际状态。需配套的新 U-Boot 和调频模块。

核对设备和模式后按提示确认。制卡脚本不读取或写入个人 SSH 密钥。

* `--sd` 从卡运行，制卡和启动不执行 eMMC 安装。首次启动生成独立 SSH 主机密钥。从路由器查看地址，使用 `ssh root@地址` 登录。
* **`--emmc` 制作可重复使用的安装卡。每次从安装卡启动都直接进入安装日志，不启动桌面。警告出现后倒计时 10 秒，按任意键取消，否则清空板载 eMMC 用户区。** 请提前接好 HDMI 和 USB 键盘。取消仅对本次启动有效，不改动 eMMC，随后自动关机。成功、取消或失败后均可复用同一张卡。要启动已安装的系统，务必在关机后拔卡，否则再次上电会重新倒计时并擦写。倒计时结束后保持供电，日志依次显示检查、分区、写入、读回校验和扩容进度。写入和读回百分比分别计算。等待 VERIFIED 和系统关机。若板子未切断电源，等系统完全停机后断电、拔卡再上电。eMMC 会生成与 SD 不同的主机密钥，确认设备身份后更新 SSH 记录。

根分区使用剩余容量。eMMC 安装只适用于从 mmcblk0 的 SD 系统启动且 mmcblk1 是板载 MMC 的情况。安装前的校验失败时不写目标。分区后等待设备节点稳定，先写入并读回两个分区，扩容和挂载检查通过后才写入并校验 U-Boot。断电期间不保证旧系统仍可启动。同一次启动不会重复执行安装。卡上 `/opt/king-install/` 保留本次 install.log、kernel.log 和上次 install.previous.log、kernel.previous.log，complete 或 cancelled 仅表示本次结果。断电或失败后，下次从卡启动将从头开始安装。已安装的 eMMC 不含安装载荷。

刷机时暂时将支持调频的开发板限制在最高 1.2 GHz，正常启动后恢复原配置。若意外重启，请在下次倒计时按键取消，再取卡检查上一次的两份日志。只有出现 VERIFIED 才代表校验全部通过。日志中的 `Installer requesting poweroff` 表示程序主动请求关机，意外掉电可能丢失最后几秒记录。

## 分区和内核更新

SD 和 eMMC 使用 MBR。前 4 MiB 包含分区表和固件，第一分区是 32 MiB 的 ext4，挂载于 `/boot/king`，第二分区从 36 MiB 开始并扩展至剩余空间。启动分区放置 `Image.gz`、`king6818.dtb` 和开机图片、配置文件。

新包要求支持 `kingload` 的 KING6818 U-Boot。旧版固件只能加载 `Image`，请勿直接将旧卡的内核替换成压缩文件。既有系统无需为更新内核而缩小分区。更新内核时应同步更新匹配的设备树和模块。

## CI 失败日志

在 Actions 的运行详情页下载 `logs-platform-尝试编号` 或 `logs-发行版-版本-尝试编号`，保留 7 天。按失败阶段查看编译日志、制包日志、冒烟测试输出、QEMU 串口 `system.log` 和 `target.log`、SSH 重试记录。只有执行到对应阶段才会生成该日志。诊断包独立于 Release，不含虚拟磁盘。

## Chocola 启动画面

Debian 12、Debian 13 和 AlmaLinux 9 桌面版在构建根文件系统时拉取 [Chocola 主题](https://github.com/Chocola-X/plymouth-theme-nekopara-chocola) 默认分支，将实际提交号记录在 VERSIONS。仅安装主题描述和 PNG，使用发行版的 Plymouth two-step 插件。Alpine 和基础版不拉取主题。

U-Boot 和最早期内核画面不变。挂载根分区后，systemd 启动 Plymouth，进入 LightDM 前释放显卡。Debian 会安装 initramfs-tools 依赖，启动仍直接使用根分区，不加载 initramfs。自动刷写 eMMC 时保留控制台，QEMU 无板级帧缓冲时跳过动画。实板可用 `journalctl -b -u plymouth-start -u king-xorg -u lightdm` 核对启动顺序。

### KING6818 扩展接口与验证范围

- 外设编号按设备树别名分配。UART0 保留控制台，UART1–3 为 `/dev/ttySAC1` 至 `/dev/ttySAC3`。UART4/5 复用 B28–B31，确认板级连线后再同时启用对应的时钟和串口节点。
- SPI0 和 PWM 有控制器驱动。默认不改共用引脚。接入外设时在相应控制器配置 `pinctrl-names = "default";`，将 `pinctrl-0` 指向 `<&spi0_pins>` 或 `<&pwm0_pins>`。SPI0 用 C29、C30、C31、D0，PWM0 用 D1。先核对 MCU、LCD 与触摸接口是否占用。SPI0 采用轮询和单级分频，最低 1.5625 MHz，需另定义真实从设备。
- IIO 通过 `/sys/bus/iio/devices/iio:device*/name` 查找 `s5p6818-adc`，勿写死设备编号。读取 `in_voltageN_raw` 乘以 `in_voltage_scale` 得到标称毫伏值，参考电压为 1.8 V。C24 状态灯使用 `/sys/class/leds/green:status`，默认保留启动电平。
- Micro USB 由 DWC2 按 ID 线选择角色。普通数据线连接电脑时默认不绑定功能，可用 configfs 配置 ACM、ECM 或大容量存储。勿导出已挂载的块设备。接地 ID 的 OTG 转接头用于主机模式，实物枚举待验。两个 USB-A 口仍走 EHCI。
- 内核提供 NFSv3/v4、SMB2/3 客户端，禁用 CIFS 不安全旧协议。桌面配方包含挂载工具和 ethtool，最小系统按需安装 cifs-utils 及 Debian 的 nfs-common 或 Alpine/AlmaLinux 的 nfs-utils。
- CPUFreq 从只读 ECID 读取分档。原有 IDS=11、RO=100 且未熔丝分组的配置保留原频率表。其他有效分组固定使用 1.20 V，0 组上限 1.1 GHz，1–4 组上限 1.2 GHz，不开放 boost。该识别条件不能区分同档同读数的两颗芯片。无效分档拒绝调频。

### Micro USB 串口自测

升级前先拔掉 Micro USB 数据线，成套更新内核、模块及对应启动介质的 DTB。旧版内核会在启动时拉高 C28。保持开发板独立供电，用普通数据线连接电脑，勿使用双公头线连接两个主机。

在板端以 root 执行。仅用于临时自测，先确认没有其他 Gadget 占用控制器。示例使用 Linux 测试设备标识，产品部署需使用自己的 VID/PID。

```sh
(
    set -e
    modprobe libcomposite
    mountpoint -q /sys/kernel/config || mount -t configfs none /sys/kernel/config
    cd /sys/kernel/config/usb_gadget
    mkdir kingtest
    cd kingtest
    echo 0x1d6b >idVendor
    echo 0x0104 >idProduct
    mkdir configs/c.1 functions/acm.usb0
    ln -s functions/acm.usb0 configs/c.1
    echo c0040000.usb >UDC
)
```

板端串口为 `/dev/ttyGS0`，Linux 电脑端通常为 `/dev/ttyACM0`。查看 `/sys/class/udc/c0040000.usb/state` 和 `current_speed`，正常枚举后应为 `configured` 和 `high-speed`。此串口不自动提供登录终端。关闭两端串口后在板端清理。

```sh
(
    set -e
    cd /sys/kernel/config/usb_gadget/kingtest
    echo "" >UDC
    unlink configs/c.1/acm.usb0
    rmdir functions/acm.usb0 configs/c.1
    cd ..
    rmdir kingtest
)
```
