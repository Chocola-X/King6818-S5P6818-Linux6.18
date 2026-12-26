# KING6818 2 GiB · Debian 13 minimal arm64

适用于 KING6818 2 GiB、SDHC0 卡槽、SDHC2 eMMC。仅命令行，有线 DHCP，无桌面或预配无线网络。root 和管理员 neko（sudo）可用控制台或 SSH 登录，初始密码均为 `www.nekopara.uk`。**密码公开，请仅在隔离的可信网络启动，立即用 passwd 和 passwd neko 修改两者。**使用前核对下载页校验和和固件许可。

## Linux 工作站

需要 bash、util-linux（含 sfdisk）、e2fsprogs、xz-utils、openssh-client、coreutils。先运行 `sha256sum -c SHA256SUMS` 校验发布附件，再解压 tar.gz，进入目录。用 `lsblk` 确认整张可移动卡并卸载所有分区，建议至少 4 GB。将下面的 /dev/sdX 换成实际整盘路径。两个命令只选一个，都会清空这张卡。

```sh
sudo ./flash.sh /dev/sdX --sd
sudo ./flash.sh /dev/sdX --emmc
```

核对设备和模式后按提示确认。制卡脚本不读取或写入个人 SSH 密钥。

* `--sd` 从卡运行，制卡和启动不执行 eMMC 安装。首次启动生成独立 SSH 主机密钥。从路由器查看地址，使用 `ssh root@地址` 登录。
* **`--emmc` 制作自动安装卡。插卡开机会清空板载 eMMC 用户区，无二次确认。** 保持供电，等待控制台出现 eMMC verified 和系统关机。若板子未切断电源，等系统完全停机后断电、拔卡再上电。eMMC 会生成与 SD 不同的主机密钥，确认设备身份后更新 SSH 记录。

根分区使用剩余容量。eMMC 安装只适用于从 mmcblk0 的 SD 系统启动且 mmcblk1 是板载 MMC 的情况。检查失败时不写目标。写入前消耗一次性标记，断电或写入失败后请检查卡上 /opt/king-install/install.log、complete 文件和 `journalctl -u king-install`，重新制卡再试。已安装的 eMMC 不含安装载荷。

## 分区和内核更新

SD 和 eMMC 使用 MBR。前 4 MiB 包含分区表和固件，第一分区是 32 MiB 的 ext4，挂载于 `/boot/king`，第二分区从 36 MiB 开始并扩展至剩余空间。启动分区放置 `Image.gz`、`king6818.dtb` 和开机图片、配置文件。

新包要求支持 `kingload` 的 KING6818 U-Boot。旧版固件只能加载 `Image`，请勿直接将旧卡的内核替换成压缩文件。既有系统无需为更新内核而缩小分区。更新内核时应同步更新匹配的设备树和模块。
