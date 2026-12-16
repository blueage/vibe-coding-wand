# TR205（搜狗糖猫词典笔 S10）底层开发指南

> 目标机：Rockchip RK3326 / 搜狗 TR205 词典笔
> 本文档面向：在 Linux（如树莓派 CM5）上继续开发

---

## 一、设备事实（全部实测验证）

| 项目 | 值 | 验证方式 |
| :--- | :--- | :--- |
| SoC | Rockchip RK3326（Cortex-A53 ×4） | `/proc/cpuinfo`：CPU part `0xd04` |
| 内核 | **Linux 4.4.189** | `uname -r` |
| 内核编译 | gcc 6.3.1 (Linaro)，2020-06-29 | `/proc/version` |
| 架构 | arm64 (aarch64) | — |
| 用户态 | **Buildroot + glibc 2.29** | `/lib/libc-2.29.so` |
| CPU 特性 | fp asimd evtstrm aes pmull sha1 sha2 crc32 | `/proc/cpuinfo` |
| RAM | LPDDR3 1GB | 设备树 |
| eMMC | SAMSUNG 7456MB / 15269888 sectors | `rkdeveloptool rfi` |
| 内核模块 | **无 .ko 文件，102 个内建驱动** | `/sys/module/` |
| ADB 序列号 | `<YOUR_DEVICE_SERIAL>` | — |

### 硬件清单

| 部件 | 型号 | 总线 |
| :--- | :--- | :--- |
| PMIC | RK817 | I2C-0 @0x20 |
| 触摸 | CST3XX | I2C-1 @0x55 |
| 功放 | AW87519 | I2C-1 @0x58 |
| 摄像头 | OV7251 | I2C-2 @0x60 |
| 屏幕 | ST7789V2 | MIPI-DSI，背光 PWM |
| GPU | Mali-T602 | — |
| WiFi | cywdhd | SDIO |
| 蓝牙 MAC | `20:4E:F6:7D:4E:10` | — |

**设备节点齐全**：`fb0`、`dri`、`i2c-0/1/2`、`input`、`uinput`、`video0/1/2`

---

## 二、关键结论：你不需要写驱动

所有硬件驱动**已内建在内核中**：

```
/sys/module/  → 102 个模块，全部内建（无 .ko）
```

这意味着：

- ✅ 可以直接写用户态程序操作硬件
- ✅ 屏幕走 `/dev/fb0` 或 DRM（`/dev/dri`）
- ✅ 触摸走 `/dev/input/eventX`
- ✅ 摄像头走 `/dev/video0`
- ❌ 但不能换内核、不能加新驱动（无源码）

---

## 三、分区表（完整）

```
NO  LBA       起始字节     名称        大小
00  00004000  0x00800000   uboot       4MB
01  00006000  0x00C00000   trust       4MB
02  00008000  0x01000000   misc        4MB
03  0000A000  0x01400000   boot        32MB
04  0001A000  0x03400000   recovery    32MB
05  0002A000  0x05400000   backup      32MB
06  0003A000  0x07400000   oem         256MB
07  000BA000  0x17400000   rootfs      1024MB
08  002BA000  0x57400000   aidata      1024MB
09  004BA000  0x97400000   userdata    512MB
10  005BA000  0xB7400000   audiodata   1536MB
11  008BA000  0x117400000  sdcard      2987MB
```

> LBA × 512 = 字节偏移

---

## 四、刷机能力（已验证）

### 4.1 进入 Loader 模式

```
关机 → 按住「音量+」不放 → 直连电脑 USB（不要经 Hub）→ 保持 5 秒后松手
```

出现 `VID 0x2207, PID 0x330d` = Rockchip rockusb 模式。

### 4.2 工具

```bash
# 从源码编译（Linux 上）
git clone https://github.com/rockchip-linux/rkdeveloptool
cd rkdeveloptool
autoreconf -i && ./configure && make

# macOS 上需要补 config.h
brew install libusb autoconf automake pkg-config
```

### 4.3 常用命令

```bash
rkdeveloptool ld                      # 列出设备
rkdeveloptool ppt                     # 打印分区表
rkdeveloptool rfi                     # Flash 信息
rkdeveloptool rl <LBA> <扇区数> <文件>  # 读
rkdeveloptool wl <LBA> <文件>          # 写（按 LBA）
rkdeveloptool wlx <分区名> <文件>       # 写（按分区名）★推荐
rkdeveloptool rd                      # 重启
```

### 4.4 ⚠️ 重要限制

**Loader 模式只能读取前 32MB（LBA 0x0000–0xFFFF），超出部分返回 `0xCC` 且不报错。**

- 这是 uboot rockusb 实现的已知缺陷
- 参考：[PineNote 文档](https://pine64.org/documentation/PineNote/_full/)、[MoaanInkPalmPlusRoot](https://github.com/panicopticon/MoaanInkPalmPlusRoot/)
- **写入不受此限**（`wlx` 可以写任意分区）
- **验证写入必须切回系统用 adb 读**

---

## 五、开发工作流

### 5.1 在 CM5（或任意 Linux）上开发

**环境对比**：

| 项目 | 你的开发机 (CM5/Debian) | 目标机 (TR205) |
| :--- | :--- | :--- |
| 架构 | arm64 | arm64 ✅ 兼容 |
| glibc | 2.36+ | **2.29** ⚠️ |
| 内核 | 6.x | 4.4.189 |

**⚠️ glibc 版本问题**：在 CM5 直接编译的二进制，拿到笔上可能报：
```
./app: /lib/libc.so.6: version `GLIBC_2.34' not found
```

**解决方案（按推荐度排序）**：

**方案 1：musl 静态编译（最简单）**
```bash
sudo apt install musl-tools
musl-gcc -static -O2 app.c -o app
# 静态二进制，任何 aarch64 Linux 都能跑
```

**方案 2：Buildroot 交叉工具链**
```bash
# 下载预编译工具链（glibc 2.29 匹配）
wget https://toolchains.bootlin.com/downloads/releases/toolchains/aarch64/tarballs/aarch64--glibc--stable-2020.08-1.tar.bz2
tar xf aarch64--glibc--stable-2020.08-1.tar.bz2
export PATH=$PWD/aarch64--glibc--stable-2020.08-1/bin:$PATH
aarch64-buildroot-linux-gnu-gcc -O2 app.c -o app
```

**方案 3：Buildroot 完整构建**
```bash
wget https://buildroot.org/downloads/buildroot-2024.02.tar.gz
tar xf buildroot-2024.02.tar.gz && cd buildroot-2024.02
make menuconfig
#   Target Options → Target Architecture = AArch64 (little endian)
#   Toolchain → C library = glibc
#   → glibc version = 2.29
make
```

### 5.2 修改 rootfs

**在 Linux 上（有 debugfs）：**
```bash
# 直接编辑镜像（不需要 root）
debugfs -w rootfs.img
  cd /etc
  cat version
  write /tmp/new_version version    # 替换
  quit

# 或者挂载（需要 root）
sudo mount -o loop rootfs.img /mnt
# ... 修改 ...
sudo umount /mnt
```

**在 macOS 上（缺 debugfs）：**
- 只能字符串替换（见 `mk_update_img.py` 的思路）
- 或用 Docker 跑 Linux

### 5.3 刷入并验证

```bash
# 1. 进 Loader 模式（音量+ 直连）
rkdeveloptool ld

# 2. 刷 rootfs
rkdeveloptool wlx rootfs rootfs_new.img

# 3. 重启
rkdeveloptool rd

# 4. 等系统起来后验证
adb shell cat /etc/version
```

---

## 六、备份与恢复

### 备份位置

| 目录 | 内容 | 大小 |
| :--- | :--- | :--- |
| `backups/adb_full/` | 7 个大分区原厂镜像 | 7.2GB |
| `backups/loader_dump/` | uboot / trust / misc | 12MB |

**⚠️ `backups/` 在 .gitignore 中，不随 git 迁移，需要单独拷贝。**

### 恢复命令

```bash
# 进 Loader 模式后
rkdeveloptool wlx uboot    backups/loader_dump/p01_uboot.img
rkdeveloptool wlx trust    backups/loader_dump/p02_trust.img
rkdeveloptool wlx misc     backups/loader_dump/p03_misc.img
rkdeveloptool wlx boot     backups/adb_full/p04_boot.img
rkdeveloptool wlx recovery backups/adb_full/p05_recovery.img
rkdeveloptool wlx oem      backups/adb_full/p07_oem.img
rkdeveloptool wlx rootfs   backups/adb_full/p08_rootfs.img
rkdeveloptool wlx aidata   backups/adb_full/p09_aidata.img
rkdeveloptool wlx userdata backups/adb_full/p10_userdata.img
```

### 备份完整性

全部经过 **SHA256 + 与设备逐 MD5 比对** 验证，见各目录 `SHA256SUMS.txt`。

---

## 七、已验证的实验

| 实验 | 结果 | 日期 |
| :--- | :--- | :--- |
| BCB 触发 recovery | ✅ 成功 | 2026-12-15 |
| 自制 update.img 刷写 | ⚠️ 卡在 loader 要求 | 2026-12-15 |
| 刷 userdata 分区 | ✅ 逐字节验证 | 2026-12-15 |
| 恢复 userdata | ✅ 系统正常启动 | 2026-12-15 |
| **刷 rootfs（改 /etc/version）** | ✅ **系统正常启动，内容确认** | 2026-12-15 |
| **刷 rootfs（工厂自检 UI）** | ✅ **开机自检、默认 ADB，11 项检测通过** | 2026-12-16 |
| **刷 boot（替换启动 logo）** | ✅ **两层开机画面显示正常** | 2026-12-16 |

### 自制 update.img 的结论

`rkupdate` 强制要求镜像内含 `FlashBoot` loader 条目（反汇编 `FUN_00406888` 确认），
因此**无法只刷单个分区**，必须包含 bootloader → 风险高 → **建议直接用 rkdeveloptool，不走 OTA 路线**。

---

## 八、文档索引

| 文件 | 内容 |
| :--- | :--- |
| `hardware-dump/README.md` | 硬件信息总览 |
| `hardware-dump/rk3326-TR205.dts` | 完整设备树（2062 行）**核心资产** |
| `hardware-dump/recovery/RKFW_FORMAT.md` | RKFW/RKAF 格式完整定义 |
| `hardware-dump/recovery/FLASH_ATTEMPT_LOG.md` | 刷机实测完整记录 |
| `hardware-dump/recovery/mk_update_img.py` | update.img 生成器 |
| `hardware-dump/recovery/UBOOT_ANALYSIS.md` | uboot 反汇编（**结论已被推翻，见文首警告**） |
| `docs/RESTORE_GUIDE.md` | 原厂备份与恢复指南 |
| `docs/ADB_UNLOCK_GUIDE.md` | 原机开启 ADB（通用工程密码 `741258963`） |
| `docs/BOOT_SPLASH.md` | 开机画面两层替换说明 |
| `factory-test/README.md` | 工厂自检 UI（11 项硬件检测） |

---

## 九、下一步建议

1. **在 CM5 上装好工具链**（musl 或 Buildroot）
2. **把 `backups/` 单独拷贝过去**（7.2GB，git 不含）
3. **先跑通一个 hello world**：编译 → 刷入 rootfs → 验证
4. 再考虑替换 `dicpen` 或写自己的 UI

### 开发切入点

设备上运行的关键进程：
```
dicpen     ← 主应用
weston     ← Wayland 合成器
```

想改 UI / 功能，最直接的路子：
- 替换 `/usr/bin/dicpen` 为你自己的程序
- 保留 weston 作为显示服务
