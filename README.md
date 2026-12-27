# KING6818 · Linux 6.18 arm64

[简体中文](README.md) · [English](README_EN.md) · [Releases](https://github.com/Chocola-X/King6818-S5P6818-Linux6.18/releases) · [GitHub Actions](https://github.com/Chocola-X/King6818-S5P6818-Linux6.18/actions/workflows/king6818.yml)

本仓库为 **KING6818 2 GiB DDR3** 开发板（Nexell S5P6818，八核 Cortex-A53）提供 Linux 内核、设备树和刷机工具。可从 SD 卡运行，也可安装到板载 eMMC。首次试用建议选择 **Debian 13 Desktop + `--sd`**，用 HDMI 显示器和 USB 键鼠登录。无显示器时可选 Minimal，通过有线网络使用 SSH。

> **数据安全**　两种模式都会清空所选 SD 卡。`--emmc` 安装卡每次启动都会倒计时，超时后自动擦写板载 eMMC。只想从卡运行时请选择 `--sd`。
>
> **首次登录**　控制台和 SSH 的 `root`、`neko` 初始密码均为 `www.nekopara.uk`，公开可查。仅在隔离的可信网络上首次启动，立即修改两个密码。

## 选择刷机包

在 [Releases](https://github.com/Chocola-X/King6818-S5P6818-Linux6.18/releases) 中选择同一版本的一个压缩包和 `SHA256SUMS`。下表是当前 CI 的构建目标，旧版本可能只提供部分组合。每个包都支持两种安装模式。

| 系统 | 命令行版 | Xfce 桌面版 |
| --- | --- | --- |
| Debian 13 | `king6818-debian13-minimal-arm64.tar.gz` | `king6818-debian13-desktop-arm64.tar.gz` |
| Debian 12 | `king6818-debian12-minimal-arm64.tar.gz` | `king6818-debian12-desktop-arm64.tar.gz` |
| Alpine 3.25 | `king6818-alpine325-minimal-arm64.tar.gz` | `king6818-alpine325-desktop-arm64.tar.gz` |
| AlmaLinux 9 | `king6818-alma9-minimal-arm64.tar.gz` | `king6818-alma9-desktop-arm64.tar.gz` |

桌面版使用 LightDM、Xfce 和 Xorg，附带浏览器、终端、mpv 和中文拼音输入法。Debian 和 AlmaLinux 桌面版还带有 Chocola 主题的 Plymouth 启动画面。Alpine 使用 OpenRC，其余系统使用 systemd。AlmaLinux 9 的 SELinux 已禁用。

## 在 Linux 电脑上制卡

需要 Bash、coreutils、util-linux、fdisk（提供 `sfdisk`）、e2fsprogs、tar、gzip 和 xz-utils。建议 Minimal 至少 4 GB，Desktop 至少 8 GB，eMMC 安装卡至少 16 GB。以下以 Debian 13 桌面版为例。先在下载目录校验所选附件，再校验解压后的文件。校验失败请停止。

```sh
pkg=king6818-debian13-desktop-arm64
awk -v file="$pkg.tar.gz" '$2 == file' SHA256SUMS | sha256sum -c - &&
    tar -xzf "$pkg.tar.gz" &&
    cd "$pkg" &&
    sha256sum -c SHA256SUMS
lsblk -o NAME,MODEL,SIZE,TYPE,MOUNTPOINTS
```

请使用逻辑扇区为 512 字节的可写 SD 卡。核对容量和型号，卸载卡上的所有分区并停用卡上的交换空间。将 `/dev/sdX` 替换为 SD 卡的**整盘设备**，例如 `/dev/mmcblk0`。以下两种命令**只执行一条**，按提示确认目标。

### 从 SD 卡运行

```sh
sudo ./flash.sh /dev/sdX --sd
```

关机插卡后上电。系统从 SD 卡运行，不会自动安装到 eMMC。两种启动方式均允许读写 SD 和 eMMC 用户区，副盘按需挂载。

### 安装到 eMMC

```sh
sudo ./flash.sh /dev/sdX --emmc
```

1. 先连接 HDMI 和 USB 键盘，再插卡上电。安装卡直接进入安装界面，**10 秒内按任意键可取消本次安装**。
2. 倒计时结束后会清空 eMMC 用户区。保持供电，等待写入、读回校验、扩容完成。确认出现 `VERIFIED` 并等待关机。
3. **断电并拔出安装卡**，再上电从 eMMC 启动。取消或失败后也要拔卡。安装日志保存在卡的根分区 `/opt/king-install/`。

## 首次启动与设置

有线网络默认使用 DHCP，可从路由器查看地址。桌面使用 `neko` 登录。以 root 在控制台或 SSH 中执行以下命令，依次修改 root 和 neko 的密码。SD 和 eMMC 系统各自生成 SSH 主机密钥，切换启动盘后请核对主机身份。

```sh
passwd
passwd neko
```

- **显示**　制卡默认 1080p60。两种命令均可追加 `--resolution 720p`。无信号时，可在 Linux 电脑上挂载启动盘第一分区，将 `boot.ini` 改为 `resolution=720p` 后重启。板上路径为 `/boot/king/boot.ini`，文件请保持在 1024 字节以内。桌面显示设置可能覆盖启动模式。
- **调频**　默认关闭超频。实测样片常规上限为 1.4 GHz，其他分档可能限制在 1.1 或 1.2 GHz。仅匹配的分档可追加 `--overclock` 请求实验性 1.5 GHz Boost，可能死机或损坏数据。安装卡本身始终关闭超频。将目标系统的 `boot.ini` 设为 `overclock=0` 并重启即可关闭。

## 硬件支持与实测范围

以下记录来自 2 GiB 样板。驱动提供的功能、实板验证结果和仍待确认的项目分别列出。

| 子系统 | 当前状态 |
| --- | --- |
| CPU 与电源 | 8 核 SMP、CPU 热插拔、PLL1 调频、AXP228 调压、双 TMU 温度监测。空闲使用 WFI。1.6 GHz 测试曾失联。 |
| RTC 与挂起 | RTC 闹钟唤醒已在 `freeze`（suspend-to-idle）验证。深度挂起未验证。无电池样板断电后曾丢失时间，请使用网络校时。 |
| 看门狗 | 启用超时中断和复位后，停止喂狗可重启。尚未区分硬件复位和中断处理程序的紧急重启。 |
| SD / eMMC | SDHC0 和 SDHC2 均实测 4 位、3.3 V、50 MHz High Speed 读写。内核另提供 exFAT、NTFS3、FUSE、NFS 和 SMB 客户端支持。 |
| 以太网 | stmmac + RTL8211E，RGMII。本端通告千兆，测试链路对端最高通告百兆，实际为 100 Mb/s 全双工。千兆吞吐待验证。 |
| 无线与蓝牙 | RTL8723BU 共用供电。Wi-Fi 联网和蓝牙音频播放已验证，分别使用 `rtl8xxxu` 和 `btusb`。 |
| HDMI | U-Boot 初始化，Linux DRM/KMS 接管。720p60、1080p60 已实屏验证。测试环境中原厂系统与本内核均未读到 EDID，自动选模可能失效。 |
| GPU 与音频 | Mali-400 MP4 使用 Lima，已验证 GLES 2.0。WM8960 模拟音频走 I²S 和 PL080 DMA，HDMI 音频走 S/PDIF。两路均已试听。 |
| VPU 与缩放 | CODA960 通过 V4L2 提供 H.264、MPEG-4 Part 2、H.263、JPEG 编解码，以及 MPEG-1/2、VP8、VC-1 Annex G 解码。另有 YUV420 缩放器。H.264 直接显示路径仅做过无屏测试，默认关闭，未接入系统 mpv。 |
| USB-A | 两个接口经 GL850G Hub 接入 EHCI。已验证键鼠和存储。OHCI 和 USB 自动休眠保持关闭。 |
| Micro USB | DWC2 按 ID 线切换角色。设备模式已验证 ACM 双向传输和只读存储。OTG 转接头接入真实主机外设仍待验证。 |
| 扩展接口 | UART0 为控制台，UART1–3、I²C、GPIO、ADC 和状态灯已接入。SPI0 和 PWM 需按外设配置引脚复用。 |

**HDMI 手动选模**　启动配置支持 720p60 和 1080p60。进入 Linux 后，无 EDID 时 DRM 还可列出 480p59.94、576p50、720p50 和 1080p24/25/30/50。请在 Xfce 显示设置中选择显示器支持的模式。

**USB Gadget**　默认不绑定功能。可通过 configfs 组合 ACM、ECM、RNDIS、大容量存储、HID、UAC1/2 和 UVC。请勿导出已挂载的块设备。接线、串口自测与引脚说明见[板级使用指南](tools/king6818/README.md)。

## 内核、固件与分区

`master` 基于 `linux-6.18.y` 的 [Linux 6.18.68](https://github.com/Chocola-X/King6818-S5P6818-Linux6.18/commit/e81f8884263f37091e8f3781d13316a8b73e59a5)，复用 Linux 通用驱动，并参考原厂 3.4 和 FriendlyELEC 4.4 BSP 实现板级支持。启动链为 BootROM → 2ndboot → FIP / [KING6818 U-Boot](https://github.com/Chocola-X/King6818-S5P6818-U-Boot) → Linux。

两种介质均使用 MBR，前 4 MiB 存放分区表和固件。第一分区为 32 MiB ext4，挂载到 `/boot/king`，包含 `Image.gz`、`king6818.dtb`、`boot.ini`、`logo.bmp` 和 `background.bmp`。根分区从 36 MiB 开始，使用剩余空间。

当前内核版本标识为 `6.18.68-king6818-nekopara.uk`。**更新内核时**，先确认 U-Boot 支持 `kingload` 和 `Image.gz`。同步更新内核、对应启动介质的 DTB 和 `/lib/modules/<kernel-release>/`。两个 DTB 在盘上同名，构建时分别来自 `s5p6818-king6818-sd.dtb` 和 `s5p6818-king6818-emmc.dtb`。发行版包管理器排除了通用内核，板级内核安全更新需单独维护。

## 本地构建与 CI

在 Debian 或 Ubuntu x86-64 主机上，从内核仓库根目录运行。使用源码树外的新工作目录。

```sh
sudo apt-get install --no-install-recommends build-essential git bc bison flex pkg-config \
    gcc-aarch64-linux-gnu libc6-dev-arm64-cross binutils-aarch64-linux-gnu \
    libssl-dev libelf-dev device-tree-compiler python3 imagemagick kmod xz-utils
work=$(mktemp -d)
JOBS=2 ./tools/king6818/build.sh "$work"
ls -lh "$work/shared.tar"
```

[构建脚本](tools/king6818/build.sh) 会联网拉取 U-Boot 默认分支的 HEAD，编译两套固件、内核、模块和 DTB。`shared.tar` 是供各系统共用的中间产物，不能直接刷卡。只编译内核请参考[板级开发文档](Documentation/arch/arm64/king6818.rst)。

[GitHub Actions](.github/workflows/king6818.yml) 在分支推送、标签推送和手动触发时运行。ARM64 任务使用 Docker [制包](tools/king6818/package.sh)，并在 [QEMU](tools/king6818/smoke.sh) 中检查启动、SSH 和系统配置。两款 Debian Minimal 还会在虚拟盘上测试 eMMC 写入和再次启动。实板外设需另行验证。推送标签且全部任务通过后发布 8 个包、`SHA256SUMS` 和 `VERSIONS`，可据此追溯内核和 U-Boot 提交。

## 源码导航

- [内核配置](arch/arm64/configs/king6818_defconfig) · [设备树](arch/arm64/boot/dts/nexell/) · [构建环境](scripts/king6818-build.env)
- [Clock](drivers/clk/clk-s5p6818.c) · [Reset](drivers/reset/reset-simple.c) · [Pinctrl](drivers/pinctrl/pinctrl-s5p6818.c) · [I²C](drivers/i2c/busses/i2c-s5p6818.c) · [DMA](drivers/dma/amba-pl08x.c)
- [CPUFreq](drivers/cpufreq/king6818-cpufreq.c) · [Thermal](drivers/thermal/s5p6818_tmu.c) · [RTC](drivers/rtc/rtc-s5p6818.c) · [Watchdog](drivers/watchdog/s3c2410_wdt.c)
- [MMC](drivers/mmc/host/dw_mmc-nexell.c) · [Ethernet](drivers/net/ethernet/stmicro/stmmac/dwmac-king6818.c) · [USB PHY](drivers/phy/phy-s5p6818-usb2.c) · [DWC2](drivers/usb/dwc2/)
- [DRM/KMS](drivers/gpu/drm/tiny/s5p6818.c) · [Lima](drivers/gpu/drm/lima/) · [ASoC](sound/soc/nexell/) · [CODA960](drivers/media/platform/chips-media/coda/) · [Scaler](drivers/media/platform/nexell/s5p6818-scaler.c)

<details>
<summary>开发板正反面照片</summary>

<img width="660" alt="KING6818 front" src="https://github.com/user-attachments/assets/ee219666-ee00-429f-8371-a7bfd7a0c402" />
<img width="660" alt="KING6818 back" src="https://github.com/user-attachments/assets/7d96228d-f563-4475-93d4-e09aa9334048" />

</details>

## 许可证

Linux 内核采用 GPL-2.0，系统调用例外见 [COPYING](COPYING)。刷机包内的第三方固件和用户空间软件各自适用其许可条款。
