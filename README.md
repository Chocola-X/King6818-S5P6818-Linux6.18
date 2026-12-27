# KING6818 Linux 6.18 内核移植

基于 Linux 6.18.68 主线，为 **KING6818 开发板**（S5P6818 SoC，八核 Cortex-A53，2 GiB DDR3）进行完整移植适配。S5P6818 无主线内核支持，所有 SoC 级驱动（clk、reset、pinctrl、MMC、网络、显示等）均为新写或从 FriendlyELEC 4.4 BSP 移植重构。

## 项目背景

KING6818 是容品的 S5P6818 开发板。FriendlyELEC 提供的 4.4 内核 BSP 可启动但版本过旧，本项目的目标是将内核升级到主线 6.18，同时保留引导链兼容性。引导链：`BootROM → 2ndboot → FIP(U-Boot) → Linux Kernel`。

开发板实物照片：

<img width="4624" height="3472" alt="front" src="https://github.com/user-attachments/assets/ee219666-ee00-429f-8371-a7bfd7a0c402" />

<img width="4624" height="3472" alt="back" src="https://github.com/user-attachments/assets/7d96228d-f563-4475-93d4-e09aa9334048" />


## 上游基础

| 项目 | 信息 |
|------|------|
| 上游版本 | Linux 6.18.68 |
| 上游提交 | `e81f88842` (2026-12-14) |
| 适配提交数 | 113 |
| 适配周期 | 2026-12-20 ~ 2026-12-27 |
| 适配作者 | Chocola-X \<chocola@nekopara.uk\> |
| 仓库地址 | https://github.com/Chocola-X/King6818-S5P6818-Linux6.18 |

## 分支结构

| 分支 | 说明 |
|------|------|
| `master` | KING6818 适配成果（当前分支） |
| `linux-6.18.y` | 上游 stable 分支（只读参考） |

## 硬件适配状态

### 已工作

| 硬件 | 驱动 | 说明 |
|------|------|------|
| **UART 串口** | `serial_samsung` | S5P6818 Samsung UART，早期控制台 + tty |
| **以太网** | `stmmac` / `dwmac_king6818` | RGMII PHY，DHCP 正常 |
| **SD 卡** | `dw_mmc_nexell` | SDHC0，4-bit 模式 |
| **eMMC** | `dw_mmc_nexell` | SDHC2，支持 eMMC 启动和安装 |
| **HDMI 显示** | `drm_s5p6818` | 720p/1080p60，CTA timing，fbdev 热插拔 |
| **HDMI 音频** | `snd_soc_s5p6818_spdif` | SPDIF TX → HDMI codec，IEC 60958 |
| **I2S 音频** | `snd_soc_king6818` + `wm8960` | PL080 DMA 双工，3.5mm 耳机口 |
| **GPU Mali-400 MP4** | `drm_lima` | 四核 PP，MMU fault 处理改进 |
| **USB Host** | `ehci_hcd_platform` | EHCI，支持 RTL8723BU 等外设 |
| **Wi-Fi** | `rtl8xxxu` | RTL8723BU USB 模块，GPIO 电源序列 |
| **蓝牙** | `bt_hcibtusb` | RTL8723BU 蓝牙，避免重置共享接口 |
| **AXP228 PMIC** | `axp20x` | MFD/regulator/ADC/charger/PEK，ALIVE4 中断 |
| **CPU 调频** | `king6818_cpufreq` | 共享 PLL1 + AXP228 调压，1.5 GHz boost |
| **CPU 空闲** | `s5p6818_cpuidle` | WFI fallback（无固件 idle 状态） |
| **热管理** | `s5p6818_tmu` | 双传感器（TMU0 + TMU1），共享 trim |
| **RTC** | `rtc_s5p6818` | RTC 唤醒，同步写入 |
| **Watchdog** | `s3c2410_wdt` | S5P6818 超时输出 + 重启 |
| **I2C** | `i2c_s5p6818` | 主总线（PMIC/codec 分离） |
| **Pinctrl/GPIO** | `pinctrl_s5p6818` | ALIVE 域唤醒传播，门控写串行化 |
| **DMA** | `amba_pl08x` | PL080 DMA 引擎 |
| **视频编解码** | `coda` | CODA960：H.264 解码/编码、MPEG、JPEG |
| **视频缩放** | `s5p6818_scaler` | V4L2 M2M planar YUV420 缩放 |
| **SMP 多核** | `psci` | 8 核 Cortex-A53，hotplug，2 cluster |
| **挂起/唤醒** | — | suspend-to-RAM，AXP228 RTC 中断唤醒 |
| **输入** | `axp20x_pek` | AXP228 电源键 |
| **USB 存储** | `usb_storage` / `uas` | UAS 加速 |
| **USB 串口** | `usb_serial` | CH341/CP210X/FTDI/PL2303 |

### 已知限制

| 项目 | 说明 |
|------|------|
| **CPU 电压** | 1.5 GHz boost 需 AXP228 DCDC2 提压，1.6 GHz 不稳定已降回 |
| **eMMC 安装** | `--emmc` 模式显示 10 秒警告，倒计时内按任意键取消，否则自动擦除板载 eMMC |
| **无 LCD/触摸屏** | 板子无屏幕，仅 HDMI 输出 |
| **无摄像头** | 板子无摄像头接口 |
| **环境变量** | U-Boot 使用 volatile 环境（不持久化到 MMC） |

## CI 构建与刷机包

### 构建矩阵

GitHub Actions 自动构建 8 种刷机包（4 个系统版本 × 2 配置）：

| 发行版 | Minimal | Desktop (Xfce) |
|--------|---------|-----------------|
| Debian 13 | `king6818-debian13-minimal` | `king6818-debian13-desktop` |
| Debian 12 | `king6818-debian12-minimal` | `king6818-debian12-desktop` |
| Alpine 3.25 | `king6818-alpine325-minimal` | `king6818-alpine325-desktop` |
| AlmaLinux 9 | `king6818-alma9-minimal` | `king6818-alma9-desktop` |

- **触发方式**：push、tag、手动 `workflow_dispatch`
- **tag 触发**：自动发布 GitHub Release，附带全部 8 个包
- **验证**：QEMU smoke test 验证 SD/eMMC 启动
- **构建流程**：先在 x86 runner 编译内核 + U-Boot，再在 ARM64 runner 打包根文件系统

### 刷机包用法

从 GitHub Release 下载 `king6818-*.tar.gz`，解压后：

```sh
sha256sum -c SHA256SUMS    # 校验完整性
sudo ./flash.sh /dev/sdX --sd           # 制作 SD 启动卡
sudo ./flash.sh /dev/sdX --emmc         # 制作 eMMC 自动安装卡
sudo ./flash.sh /dev/sdX --sd --resolution 720p  # 指定 HDMI 分辨率
```

- `--sd`：从 SD 卡运行，不触碰 eMMC
- `--emmc`：**每次从安装卡启动都进入刷机流程，10 秒倒计时内按任意键取消，超时自动擦除板载 eMMC 并安装系统**，完成后自动关机
- 默认分辨率 1080p60，可选 720p60
- 默认关闭 CPU 超频，常规上限 1.4 GHz。可追加 `--overclock` 为目标系统启用实验性 1.5 GHz Boost。安装卡本身不超频。
- 初始密码（root/neko）：`www.nekopara.uk`，**请立即修改**
- 桌面版使用 LightDM + Xfce，含浏览器/终端/中文拼音等

### 分区布局

SD 和 eMMC 均使用 MBR：
- 前 4 MiB：分区表 + 固件（BL1/FIP）
- 第一分区：32 MiB ext4，挂载 `/boot/king`（Image.gz、DTB、boot.ini、开机图片）
- 第二分区：36 MiB 起，ext4 根文件系统，扩展至剩余空间

### 内核更新

更新内核时需同步更新匹配的设备树（`king6818.dtb`）和模块（`/lib/modules/`）。新包要求支持 `kingload` 的 KING6818 U-Boot（加载 `Image.gz`）。

## 关键驱动文件

| 子系统 | 关键文件 |
|--------|----------|
| Clock | `drivers/clk/clk-s5p6818.c`, `clk-s5p6818-audio.c` |
| Reset | `drivers/reset/reset-simple.c`（S5P6818 条目） |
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

## 设备树

| 文件 | 说明 |
|------|------|
| `arch/arm64/boot/dts/nexell/s5p6818-king6818.dts` | 基础 DTS（SoC + 板级） |
| `arch/arm64/boot/dts/nexell/s5p6818-king6818-sd.dts` | SD 启动变体 |
| `arch/arm64/boot/dts/nexell/s5p6818-king6818-emmc.dts` | eMMC 启动变体 |

## 构建方法（本地）

```sh
sudo apt-get install build-essential git bc bison flex pkg-config \
    gcc-aarch64-linux-gnu binutils-aarch64-linux-gnu libssl-dev libelf-dev \
    device-tree-compiler python3 imagemagick kmod
./tools/king6818/build.sh /path/to/workspace
```

构建脚本自动编译内核、模块、DTB，并从 GitHub 拉取匹配的 U-Boot 固件。详细说明见 [`tools/king6818/README.md`](tools/king6818/README.md)。

## 许可证

GPL-2.0-only（继承自 Linux 内核）
