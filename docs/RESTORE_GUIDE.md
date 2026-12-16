# 搜狗糖猫词典笔 S10 (`TR205`) 原厂备份与恢复手册

## 一、备份

`backups/` 已加入 `.gitignore`，不会提交到 git；**没有备份就没有恢复能力**，请单独妥善保存。

### 自动备份（ADB 可用时）

```bash
# Linux / macOS
bash ./scripts/backup_factory.sh
# Windows PowerShell
powershell -ExecutionPolicy Bypass -File .\scripts\backup_factory.ps1
```

读取关键分区与配置并生成 `backups/SHA256SUMS.txt`：

- Bootloader/分区表：`mmcblk1_gpt_idbloader.img`、`p01_uboot.img`、`p02_trust.img`、`p03_misc.img`
- 内核/恢复/备份/原厂分区：`p04_boot.img`、`p05_recovery.img`、`p06_backup.img`、`p07_oem.img`
- 系统配置归档：`rootfs_etc.tar.gz`、`oem_scripts_and_sogou_etc.tar.gz`、`userdata_cfg_and_state.tar.gz`
- 原厂启动程序：`dicpen.factory.bin`

### 已保留的分区镜像

本机 `backups/` 中另存有大分区原厂镜像：

| 路径 | 分区 | 内容 |
| :--- | :--- | :--- |
| `backups/loader_dump/p01_uboot.img` | uboot | U-Boot |
| `backups/loader_dump/p02_trust.img` | trust | ATF/Trust |
| `backups/loader_dump/p03_misc.img` | misc | BCB/misc |
| `backups/adb_full/p04_boot.img` | boot | 内核 + DTB + 资源（含开机 logo） |
| `backups/adb_full/p05_recovery.img` | recovery | Recovery |
| `backups/adb_full/p07_oem.img` | oem | 原厂应用/启动脚本 |
| `backups/adb_full/p08_rootfs.img` | rootfs | 系统根文件系统（ext4） |
| `backups/adb_full/p09_aidata.img` | aidata | 数据分区 |
| `backups/adb_full/p10_userdata.img` | userdata | 用户数据 |
| `backups/adb_full/p11_audiodata.img` | audiodata | 音频数据 |
| `backups/adb_full/p12_sdcard.img` | sdcard | 用户存储 |
| `backups/p06_backup.img` | backup | 备份分区 |
| `backups/mmcblk1_gpt_idbloader.img` | — | GPT + idbloader（前 8MB） |

### 校验备份

```bash
cd backups && sha256sum -c SHA256SUMS.txt
cd adb_full && sha256sum -c SHA256SUMS.txt
cd loader_dump && sha256sum -c SHA256SUMS.txt
```

---

## 二、通过 Loader 模式恢复分区

进入 Loader 模式：

```text
关机 → 按住「音量+」不放 → USB 直连电脑 → 保持约 5 秒后松手
```

确认设备与分区表：

```bash
rkdeveloptool ld
rkdeveloptool ppt
```

按需恢复对应分区（只刷出问题的分区即可，不要无故重刷 uboot/trust）：

```bash
# Bootloader / 基础分区
rkdeveloptool wlx uboot    backups/loader_dump/p01_uboot.img
rkdeveloptool wlx trust    backups/loader_dump/p02_trust.img
rkdeveloptool wlx misc     backups/loader_dump/p03_misc.img

# 内核 / 恢复 / 原厂分区
rkdeveloptool wlx boot     backups/adb_full/p04_boot.img
rkdeveloptool wlx recovery backups/adb_full/p05_recovery.img
rkdeveloptool wlx oem      backups/adb_full/p07_oem.img

# 系统 / 数据分区
rkdeveloptool wlx rootfs   backups/adb_full/p08_rootfs.img
rkdeveloptool wlx aidata   backups/adb_full/p09_aidata.img
rkdeveloptool wlx userdata backups/adb_full/p10_userdata.img
rkdeveloptool wlx audiodata backups/adb_full/p11_audiodata.img
rkdeveloptool wlx sdcard   backups/adb_full/p12_sdcard.img

# 重启
rkdeveloptool rd
```

> **只恢复 rootfs**：`rkdeveloptool wlx rootfs backups/adb_full/p08_rootfs.img`。
> **只恢复 boot（含开机画面）**：`rkdeveloptool wlx boot backups/adb_full/p04_boot.img`。

### 注意事项

- 写入分区后无法在 Loader 下可靠读回校验（`rl` 仅前 32MB），建议重启进入系统后用 `adb shell` 校验（例如 `/etc/version`、分区大小、文件内容）。
- 不要刷写不匹配的 uboot/trust；MaskROM 按键组合未验证，bootloader 损坏后恢复风险极高。
- USB 必须直连电脑，不要经 Hub。

---

## 三、恢复原厂配置归档

备份中的 `rootfs_etc.tar.gz`、`oem_scripts_and_sogou_etc.tar.gz`、`userdata_cfg_and_state.tar.gz` 可在开机 + ADB 下解压恢复：

```bash
adb push backups/rootfs_etc.tar.gz /tmp/
adb shell 'gzip -dc /tmp/rootfs_etc.tar.gz | tar -xf - -C / && sync'
```

`userdata_cfg_and_state.tar.gz` 同理解压到根目录；恢复后重启生效。