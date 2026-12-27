# KING6818 Linux 6.18 Kernel Port

Full port of Linux 6.18.68 mainline for the **KING6818 development board** (S5P6818 SoC, octa-core Cortex-A53, 2 GiB DDR3). The S5P6818 has no mainline kernel support; all SoC-level drivers (clk, reset, pinctrl, MMC, ethernet, display, etc.) are newly written or ported and refactored from the FriendlyELEC 4.4 BSP.

## Project Background

The KING6818 is a Rongpin S5P6818 development board. The FriendlyELEC 4.4 kernel BSP boots but is severely outdated. This project upgrades the kernel to mainline 6.18 while preserving boot chain compatibility. Boot chain: `BootROM → 2ndboot → FIP(U-Boot) → Linux Kernel`.

## Upstream Base

| Item | Info |
|------|------|
| Upstream version | Linux 6.18.68 |
| Upstream commit | `e81f88842` (2026-12-14) |
| Adaptation commits | 113 |
| Adaptation period | 2026-12-20 ~ 2026-12-27 |
| Author | Chocola-X \<chocola@nekopara.uk\> |
| Repository | https://github.com/Chocola-X/King6818-S5P6818-Linux6.18 |

## Branch Structure

| Branch | Description |
|--------|-------------|
| `master` | KING6818 adaptation result (current branch) |
| `linux-6.18.y` | Upstream stable branch (read-only reference) |

## Hardware Adaptation Status

### Working

| Hardware | Driver | Notes |
|----------|--------|-------|
| **UART** | `serial_samsung` | S5P6818 Samsung UART, early console + tty |
| **Ethernet** | `stmmac` / `dwmac_king6818` | RGMII PHY, DHCP works |
| **SD card** | `dw_mmc_nexell` | SDHC0, 4-bit mode |
| **eMMC** | `dw_mmc_nexell` | SDHC2, eMMC boot and installation |
| **HDMI display** | `drm_s5p6818` | 720p/1080p60, CTA timing, fbdev hotplug |
| **HDMI audio** | `snd_soc_s5p6818_spdif` | SPDIF TX → HDMI codec, IEC 60958 |
| **I2S audio** | `snd_soc_king6818` + `wm8960` | PL080 DMA duplex, 3.5mm jack |
| **GPU Mali-400 MP4** | `drm_lima` | Quad PP, improved MMU fault handling |
| **USB Host** | `ehci_hcd_platform` | EHCI, supports RTL8723BU etc. |
| **Wi-Fi** | `rtl8xxxu` | RTL8723BU USB module, GPIO power sequence |
| **Bluetooth** | `bt_hcibtusb` | RTL8723BU BT, avoids resetting shared interface |
| **AXP228 PMIC** | `axp20x` | MFD/regulator/ADC/charger/PEK, ALIVE4 IRQ |
| **CPU frequency** | `king6818_cpufreq` | Shared PLL1 + AXP228 regulation, 1.5 GHz boost |
| **CPU idle** | `s5p6818_cpuidle` | WFI fallback (no firmware idle states) |
| **Thermal** | `s5p6818_tmu` | Dual sensor (TMU0 + TMU1), shared trim |
| **RTC** | `rtc_s5p6818` | RTC wake, synchronized writes |
| **Watchdog** | `s3c2410_wdt` | S5P6818 timeout output + restart |
| **I2C** | `i2c_s5p6818` | Main bus (PMIC/codec split) |
| **Pinctrl/GPIO** | `pinctrl_s5p6818` | ALIVE domain wake propagation, gated write serialization |
| **DMA** | `amba_pl08x` | PL080 DMA engine |
| **Video codec** | `coda` | CODA960: H.264 decode/encode, MPEG, JPEG |
| **Video scaler** | `s5p6818_scaler` | V4L2 M2M planar YUV420 scaling |
| **SMP** | `psci` | 8-core Cortex-A53, hotplug, 2 clusters |
| **Suspend/wake** | — | suspend-to-RAM, AXP228 RTC interrupt wake |
| **Input** | `axp20x_pek` | AXP228 power key |
| **USB storage** | `usb_storage` / `uas` | UAS acceleration |
| **USB serial** | `usb_serial` | CH341/CP210X/FTDI/PL2303 |

### Known Limitations

| Item | Notes |
|------|-------|
| **CPU voltage** | 1.5 GHz boost requires AXP228 DCDC2 raise; 1.6 GHz unstable, reverted |
| **eMMC installation** | `--emmc` erases onboard eMMC after a 10-second warning unless a key is pressed |
| **No LCD/touchscreen** | Board has no panel, HDMI output only |
| **No camera** | Board has no camera interface |
| **Environment** | U-Boot uses volatile environment (not persisted to MMC) |

## CI Build and Flash Packages

### Build Matrix

GitHub Actions automatically builds 8 flash packages (4 OS versions × 2 profiles):

| Distribution | Minimal | Desktop (Xfce) |
|--------------|---------|-----------------|
| Debian 13 | `king6818-debian13-minimal` | `king6818-debian13-desktop` |
| Debian 12 | `king6818-debian12-minimal` | `king6818-debian12-desktop` |
| Alpine 3.25 | `king6818-alpine325-minimal` | `king6818-alpine325-desktop` |
| AlmaLinux 9 | `king6818-alma9-minimal` | `king6818-alma9-desktop` |

- **Triggers**: push, tag, manual `workflow_dispatch`
- **Tag trigger**: Auto-publishes GitHub Release with all 8 packages
- **Verification**: QEMU smoke test validates SD/eMMC boot
- **Build flow**: Kernel + U-Boot compiled on x86 runner, rootfs packaged on ARM64 runner

### Flash Package Usage

Download `king6818-*.tar.gz` from GitHub Release, extract, then:

```sh
sha256sum -c SHA256SUMS    # Verify integrity
sudo ./flash.sh /dev/sdX --sd           # Create SD boot card
sudo ./flash.sh /dev/sdX --emmc         # Create eMMC auto-install card
sudo ./flash.sh /dev/sdX --sd --resolution 720p  # Specify HDMI resolution
```

- CPU boost is off by default (1.4 GHz). Append `--overclock` to request experimental 1.5 GHz boost on the installed system. The installer card keeps boost off.
- `--sd`: Run from SD card, does not touch eMMC
- `--emmc`: **Every boot from this reusable card starts a 10-second countdown. Press any key to cancel. Otherwise the board erases eMMC and installs the system**, then powers off
- Default resolution 1080p60, optional 720p60
- Initial password (root/neko): `www.nekopara.uk`, **change immediately**
- Desktop profile uses LightDM + Xfce with browser/terminal/pinyin etc.

### Partition Layout

Both SD and eMMC use MBR:
- First 4 MiB: partition table + firmware (BL1/FIP)
- Partition 1: 32 MiB ext4, mounted at `/boot/king` (Image.gz, DTB, boot.ini, boot artwork)
- Partition 2: starts at 36 MiB, ext4 root filesystem, extends to remaining space

### Kernel Update

When updating the kernel, sync the matching device tree (`king6818.dtb`) and modules (`/lib/modules/`). New packages require a KING6818 U-Boot with `kingload` support (loads `Image.gz`).

## Key Driver Files

| Subsystem | Key File |
|-----------|----------|
| Clock | `drivers/clk/clk-s5p6818.c`, `clk-s5p6818-audio.c` |
| Reset | `drivers/reset/reset-simple.c` (S5P6818 entry) |
| Pinctrl | `drivers/pinctrl/pinctrl-s5p6818.c` |
| MMC | `drivers/mmc/host/dw_mmc-nexell.c` |
| Ethernet | `drivers/net/ethernet/stmicro/stmmac/dwmac-king6818.c` |
| DRM | `drivers/gpu/drm/tiny/s5p6818.c` |
| GPU | `drivers/gpu/drm/lima/` |
| Audio I2S | `sound/soc/nexell/` |
| Audio SPDIF | `sound/soc/codecs/` + SPDIF TX |
| Video codec | `drivers/media/platform/chips-media/coda/` |
| Scaler | `drivers/media/platform/nexell/` |
| CPUFreq | `drivers/cpufreq/king6818-cpufreq.c` |
| Thermal | `drivers/thermal/s5p6818_thermal.c` |
| RTC | `drivers/rtc/rtc-s5p6818.c` |
| I2C | `drivers/i2c/busses/i2c-s5p6818.c` |
| Watchdog | `drivers/watchdog/s3c2410_wdt.c` |

## Device Tree

| File | Description |
|------|-------------|
| `arch/arm64/boot/dts/nexell/s5p6818-king6818.dts` | Base DTS (SoC + board) |
| `arch/arm64/boot/dts/nexell/s5p6818-king6818-sd.dts` | SD boot variant |
| `arch/arm64/boot/dts/nexell/s5p6818-king6818-emmc.dts` | eMMC boot variant |

## Build Instructions (Local)

```sh
sudo apt-get install build-essential git bc bison flex pkg-config \
    gcc-aarch64-linux-gnu binutils-aarch64-linux-gnu libssl-dev libelf-dev \
    device-tree-compiler python3 imagemagick kmod
./tools/king6818/build.sh /path/to/workspace
```

The build script compiles the kernel, modules, and DTB, and fetches the matching U-Boot firmware from GitHub. See [`tools/king6818/README.md`](tools/king6818/README.md) for details.

## License

GPL-2.0-only (inherited from Linux kernel)
