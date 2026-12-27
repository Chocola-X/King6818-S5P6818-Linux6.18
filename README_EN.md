# KING6818 · Linux 6.18 arm64

[简体中文](README.md) · [English](README_EN.md) · [Releases](https://github.com/Chocola-X/King6818-S5P6818-Linux6.18/releases) · [GitHub Actions](https://github.com/Chocola-X/King6818-S5P6818-Linux6.18/actions/workflows/king6818.yml)

This repository provides the kernel, device trees and installation tools for the **KING6818 with 2 GiB DDR3** (Nexell S5P6818, eight Cortex-A53 cores). Run from SD or install to onboard eMMC. For a first boot with an HDMI monitor and USB keyboard and mouse, try **Debian 13 Desktop with `--sd`**. For a headless system, use Minimal and SSH over wired Ethernet.

> **Data loss warning** Both modes erase the selected SD card. An `--emmc` card starts a countdown on **every boot** and overwrites onboard eMMC when it expires. Use `--sd` to run from the card.
>
> **First login** The public initial password for both `root` and `neko` on the console and SSH is `www.nekopara.uk`. Boot on an isolated, trusted network and change both passwords immediately.

## Choose a package

Download one archive and the matching `SHA256SUMS` from the same [release](https://github.com/Chocola-X/King6818-S5P6818-Linux6.18/releases). The table lists current CI targets. Earlier releases may have fewer choices. Each archive supports both installation modes.

| System | Minimal | Xfce desktop |
| --- | --- | --- |
| Debian 13 | `king6818-debian13-minimal-arm64.tar.gz` | `king6818-debian13-desktop-arm64.tar.gz` |
| Debian 12 | `king6818-debian12-minimal-arm64.tar.gz` | `king6818-debian12-desktop-arm64.tar.gz` |
| Alpine 3.25 | `king6818-alpine325-minimal-arm64.tar.gz` | `king6818-alpine325-desktop-arm64.tar.gz` |
| AlmaLinux 9 | `king6818-alma9-minimal-arm64.tar.gz` | `king6818-alma9-desktop-arm64.tar.gz` |

Desktop builds include LightDM, Xfce, Xorg, a browser, a terminal, mpv and Chinese Pinyin input. Debian and AlmaLinux desktops also include the Chocola Plymouth theme. Alpine uses OpenRC. The others use systemd. SELinux is disabled on AlmaLinux 9.

## Prepare the card on Linux

Install Bash, coreutils, util-linux, fdisk (for `sfdisk`), e2fsprogs, tar, gzip and xz-utils. Allow at least 4 GB for Minimal, 8 GB for Desktop or 16 GB for an eMMC installer. This example uses Debian 13 Desktop. Start in the download directory and verify both the selected archive and its contents. Stop if either check fails.

```sh
pkg=king6818-debian13-desktop-arm64
awk -v file="$pkg.tar.gz" '$2 == file' SHA256SUMS | sha256sum -c - &&
    tar -xzf "$pkg.tar.gz" &&
    cd "$pkg" &&
    sha256sum -c SHA256SUMS
lsblk -o NAME,MODEL,SIZE,TYPE,MOUNTPOINTS
```

Use a writable SD card with 512-byte logical sectors. Check the model and size, unmount every partition and disable any swap on the card. Replace `/dev/sdX` with the **whole SD device**, for example `/dev/mmcblk0`. Run **only one** command below and confirm the target when prompted.

### Run from SD

```sh
sudo ./flash.sh /dev/sdX --sd
```

Insert the card with the board powered off, then apply power. The system runs from SD without installing to eMMC. Both boot modes allow read/write access to SD and the eMMC user area. Mount the secondary drive as needed.

### Install to eMMC

```sh
sudo ./flash.sh /dev/sdX --emmc
```

1. Connect HDMI and a USB keyboard before booting from the card. The installer starts automatically. **Press any key within 10 seconds to cancel this run.**
2. When the countdown expires, the installer erases the eMMC user area. Keep power connected during writing, readback and expansion. Look for `VERIFIED` and wait for shutdown.
3. **Disconnect power and remove the installer card** before booting from eMMC. Remove it after cancellation or failure as well. Logs are under `/opt/king-install/` on the card's root partition.

## First boot and settings

Wired networking uses DHCP. Check the router for the address. Log in to the desktop as `neko`. Run the following as root on the console or over SSH to change the root and neko passwords. SD and eMMC generate separate SSH host keys. Verify the host identity when switching media.

```sh
passwd
passwd neko
```

- **Display** Cards default to 1080p60. Append `--resolution 720p` to either command for 720p60. If there is no signal, mount the first partition on a Linux computer, set `resolution=720p` in `boot.ini` and reboot. On the board the file is `/boot/king/boot.ini`. Keep it within 1024 bytes. Desktop settings can override the boot mode.
- **CPU frequency** Overclocking is off by default. The tested chip normally tops out at 1.4 GHz. Other bins may be limited to 1.1 or 1.2 GHz. On eligible chips, `--overclock` requests experimental 1.5 GHz boost for the installed system. This can cause crashes or data loss. The installer itself never uses boost. Set `overclock=0` in the target's `boot.ini` and reboot to disable it.

## Hardware support and test coverage

Results below are from the 2 GiB board. The table distinguishes driver capabilities from tests on physical hardware and remaining limitations.

| Subsystem | Status |
| --- | --- |
| CPU and power | Eight-core SMP, CPU hotplug, PLL1 frequency scaling, AXP228 voltage control and two thermal sensors. Idle uses WFI. The board became unresponsive during 1.6 GHz testing. |
| RTC and suspend | RTC alarm wake tested with `freeze` (suspend-to-idle). Deep suspend is unverified. The batteryless board lost time after power removal. Use network time synchronization. |
| Watchdog | A timeout rebooted the board with both reset and interrupt enabled. Hardware reset alone has not been isolated from the interrupt handler's emergency restart. |
| SD / eMMC | SDHC0 and SDHC2 passed read/write tests at 4-bit, 3.3 V, 50 MHz High Speed. The kernel also provides exFAT, NTFS3, FUSE, NFS and SMB client support. |
| Ethernet | stmmac and RTL8211E over RGMII. The board advertises gigabit. The test peer advertised up to 100 Mb/s and the link negotiated 100 Mb/s full duplex. Gigabit throughput remains unverified. |
| Wireless and Bluetooth | The RTL8723BU shares a power rail. Wi-Fi connectivity and Bluetooth audio playback were tested with `rtl8xxxu` and `btusb` respectively. |
| HDMI | U-Boot initializes the display and Linux DRM/KMS takes over. Both 720p60 and 1080p60 were verified on a monitor. Neither the vendor system nor this kernel read EDID on the test setup, so automatic mode selection may fail. |
| GPU and audio | Mali-400 MP4 with Lima, tested with GLES 2.0. WM8960 analog audio uses I²S and PL080 DMA. HDMI audio uses S/PDIF. Both outputs passed listening tests. |
| VPU and scaling | CODA960 exposes H.264, MPEG-4 Part 2, H.263 and JPEG encoding and decoding via V4L2, plus MPEG-1/2, VP8 and VC-1 Annex G decoding. A separate scaler handles YUV420. Direct H.264 scanout was tested headless only. It is disabled by default and is not integrated into the bundled mpv. |
| USB-A | Both ports use EHCI through a GL850G hub. Keyboard, mouse and storage were tested. OHCI and USB autosuspend remain disabled. |
| Micro USB | DWC2 selects the role from the ID pin. Device mode passed bidirectional ACM and read-only storage tests. Host enumeration with a physical OTG adapter is pending. |
| Expansion | UART0 is the console. UART1–3, I²C, GPIO, ADC and the status LED are exposed. SPI0 and PWM require pin multiplexing for the attached device. |

**Manual HDMI modes** Boot settings support 720p60 and 1080p60. Without EDID, the Linux DRM driver can also offer 480p59.94, 576p50, 720p50 and 1080p24/25/30/50. Choose a mode supported by your monitor in Xfce Display settings.

**USB Gadget** No function is bound by default. Use configfs to compose ACM, ECM, RNDIS, mass storage, HID, UAC1/2 and UVC functions. Never export a mounted block device. See the [board guide](tools/king6818/README.md) (Chinese) for wiring, an ACM test and pin assignments.

## Kernel, firmware and partitions

The `master` branch is based on [Linux 6.18.68](https://github.com/Chocola-X/King6818-S5P6818-Linux6.18/commit/e81f8884263f37091e8f3781d13316a8b73e59a5) from `linux-6.18.y`. It reuses Linux drivers and draws on the vendor 3.4 and FriendlyELEC 4.4 BSPs. The boot path is BootROM → 2ndboot → FIP / [KING6818 U-Boot](https://github.com/Chocola-X/King6818-S5P6818-U-Boot) → Linux.

Both media use MBR. The first 4 MiB hold the partition table and firmware. The 32 MiB ext4 boot partition mounts at `/boot/king` and contains `Image.gz`, `king6818.dtb`, `boot.ini`, `logo.bmp` and `background.bmp`. The ext4 root partition starts at 36 MiB and fills the remaining space.

The current kernel release string is `6.18.68-king6818-nekopara.uk`. **For kernel upgrades**, check that U-Boot supports `kingload` and `Image.gz`. Update the kernel, matching DTB and `/lib/modules/<kernel-release>/` together. Both DTBs are installed under the same name. Use `s5p6818-king6818-sd.dtb` for SD and `s5p6818-king6818-emmc.dtb` for eMMC. Distribution package managers exclude generic kernels. Maintain board kernel security updates separately.

## Local builds and CI

Run from the kernel repository root on a Debian or Ubuntu x86-64 host. Use a fresh workspace outside the source tree.

```sh
sudo apt-get install --no-install-recommends build-essential git bc bison flex pkg-config \
    gcc-aarch64-linux-gnu libc6-dev-arm64-cross binutils-aarch64-linux-gnu \
    libssl-dev libelf-dev device-tree-compiler python3 imagemagick kmod xz-utils
work=$(mktemp -d)
JOBS=2 ./tools/king6818/build.sh "$work"
ls -lh "$work/shared.tar"
```

The [build script](tools/king6818/build.sh) fetches HEAD of the U-Boot default branch and builds both firmware targets, the kernel, modules and DTBs. The resulting `shared.tar` is an intermediate artifact for packaging. It cannot be flashed directly. See the [board development notes](Documentation/arch/arm64/king6818.rst) for kernel-only builds.

[GitHub Actions](.github/workflows/king6818.yml) runs on branch and tag pushes and manual dispatch. ARM64 jobs [package the systems](tools/king6818/package.sh) using Docker and check boot, SSH and system configuration in [QEMU](tools/king6818/smoke.sh). Both Debian Minimal jobs also test eMMC installation and a second boot on virtual disks. Physical peripherals require separate testing. Successful tag builds publish eight packages, `SHA256SUMS` and `VERSIONS`. Use the latter to identify the kernel and U-Boot revisions.

## Source map

- [Kernel configuration](arch/arm64/configs/king6818_defconfig) · [Device trees](arch/arm64/boot/dts/nexell/) · [Build environment](scripts/king6818-build.env)
- [Clock](drivers/clk/clk-s5p6818.c) · [Reset](drivers/reset/reset-simple.c) · [Pinctrl](drivers/pinctrl/pinctrl-s5p6818.c) · [I²C](drivers/i2c/busses/i2c-s5p6818.c) · [DMA](drivers/dma/amba-pl08x.c)
- [CPUFreq](drivers/cpufreq/king6818-cpufreq.c) · [Thermal](drivers/thermal/s5p6818_tmu.c) · [RTC](drivers/rtc/rtc-s5p6818.c) · [Watchdog](drivers/watchdog/s3c2410_wdt.c)
- [MMC](drivers/mmc/host/dw_mmc-nexell.c) · [Ethernet](drivers/net/ethernet/stmicro/stmmac/dwmac-king6818.c) · [USB PHY](drivers/phy/phy-s5p6818-usb2.c) · [DWC2](drivers/usb/dwc2/)
- [DRM/KMS](drivers/gpu/drm/tiny/s5p6818.c) · [Lima](drivers/gpu/drm/lima/) · [ASoC](sound/soc/nexell/) · [CODA960](drivers/media/platform/chips-media/coda/) · [Scaler](drivers/media/platform/nexell/s5p6818-scaler.c)

<details>
<summary>Board photos</summary>

<img width="660" alt="KING6818 front" src="https://github.com/user-attachments/assets/ee219666-ee00-429f-8371-a7bfd7a0c402" />
<img width="660" alt="KING6818 back" src="https://github.com/user-attachments/assets/7d96228d-f563-4475-93d4-e09aa9334048" />

</details>

## Licensing

The Linux kernel is licensed under GPL-2.0 with the syscall exception described in [COPYING](COPYING). Third-party firmware and user-space software in the packages retain their respective licenses.
