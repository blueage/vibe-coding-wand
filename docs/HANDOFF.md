# 移交说明（TR205 固件/刷机）

> 面向在 Linux 开发机（如树莓派 CM5）上继续做 TR205 固件、刷机与用户态程序开发。

---

## 一、一句话现状

**已经能刷写这支笔的任何分区，并且验证通过。** 已部署工厂自检 UI、替换两层开机画面，并保留完整原厂备份用于恢复。

---

## 二、必须带走的文件

### 1. git 仓库（代码和文档）

```bash
git clone <repo> tr205-dev
cd tr205-dev
```

包含：固件/刷机文档、硬件信息、设备树、工厂自检 UI 源码、备份与 ADB 脚本。

### 2. 备份目录（**git 不含，需单独拷贝**）

```bash
# 约 7.3GB，用 rsync 或 U 盘
rsync -av --progress backups/ cm5:~/tr205-dev/backups/
```

| 目录 | 内容 | 大小 |
| :--- | :--- | :--- |
| `backups/adb_full/` | 原厂大分区镜像（boot/recovery/oem/rootfs/aidata/userdata/audiodata/sdcard） | 7.3GB |
| `backups/loader_dump/` | uboot/trust/misc | 12MB |

**没有这些备份 = 没有恢复能力，务必带走。**

---

## 三、CM5 上第一件事：装工具链

```bash
# 1. 基础工具
sudo apt update
sudo apt install -y build-essential git libusb-1.0-0-dev \
                    autoconf automake libtool pkg-config \
                    e2fsprogs musl-tools android-tools-adb

# 2. 编译 rkdeveloptool
git clone https://github.com/rockchip-linux/rkdeveloptool
cd rkdeveloptool
autoreconf -i && ./configure && make
sudo cp rkdeveloptool /usr/local/bin/
```

**Linux 有 `debugfs`，可以直接修改 ext4 rootfs 镜像。**

---

## 四、验证环境是否就绪

```bash
# 1. 笔按住音量+ 直连进入 Loader，检查设备
rkdeveloptool ld
# 期望：DevNo=1 Vid=0x2207,Pid=0x330d,LocationID=... Loader

# 2. 看分区表
rkdeveloptool ppt

# 3. 正常启动后看 adb
adb devices
```

三项都通 = 环境就绪。

---

## 五、原机开启 ADB

笔端：**设置 → 关于本机 → 连续快速点击「序列号」→ 输入通用工程密码 `741258963` → 打开 ADB 调试**。

USB ID 应从 `VID_2207&PID_0001` 切换为 `VID_2207&PID_0011`，随后 `adb devices` 可见，默认 `root` Shell。详见 [ADB_UNLOCK_GUIDE.md](ADB_UNLOCK_GUIDE.md)。

---

## 六、关键注意事项

### 1. glibc 版本

笔上是 **glibc 2.29**，开发机通常更新。

| 做法 | 结果 |
| :--- | :--- |
| `gcc -O2` 直接编译 | ❌ 笔上可能报 `GLIBC_2.34 not found` |
| `musl-gcc -static` | ✅ 安全 |
| Buildroot 匹配工具链 | ✅ 安全 |

### 2. Loader 读取限制

`rkdeveloptool rl` 只能读前 32MB，超出返回 `0xCC`。写入不受限（`wlx` 正常），读大分区请用 ADB。

### 3. USB 直连

**必须直连电脑，不要经过 Hub。** 经 Hub 时设备响应不稳定。

---

## 七、刷写操作速查

```bash
# 进 Loader：关机 → 按住音量+ → 直连 USB → 5 秒后松手

rkdeveloptool ld                      # 确认设备
rkdeveloptool ppt                     # 看分区

# 刷 rootfs（改完镜像后）
rkdeveloptool wlx rootfs rootfs_new.img

# 刷 boot（改完开机 logo 后）
rkdeveloptool wlx boot p04_boot_new.img

# 重启
rkdeveloptool rd
```

**恢复原厂 rootfs**：

```bash
rkdeveloptool wlx rootfs backups/adb_full/p08_rootfs.img
```

更多恢复命令见 [RESTORE_GUIDE.md](RESTORE_GUIDE.md)。

---

## 八、阅读顺序

1. [DEVELOPMENT_GUIDE.md](DEVELOPMENT_GUIDE.md) — 完整技术细节
2. [ADB_UNLOCK_GUIDE.md](ADB_UNLOCK_GUIDE.md) — ADB 开启方法
3. [RESTORE_GUIDE.md](RESTORE_GUIDE.md) — 备份与恢复
4. [BOOT_SPLASH.md](BOOT_SPLASH.md) — 开机画面替换
5. [hardware-dump/README.md](../hardware-dump/README.md) — 硬件清单
6. [hardware-dump/rk3326-TR205.dts](../hardware-dump/rk3326-TR205.dts) — 设备树
7. [hardware-dump/recovery/FLASH_ATTEMPT_LOG.md](../hardware-dump/recovery/FLASH_ATTEMPT_LOG.md) — 刷机实测踩坑

---

## 九、已知结论

| 问题 | 结论 |
| :--- | :--- |
| 能不能刷机？ | ✅ 能，`rkdeveloptool wlx` 已验证 |
| 能进 maskrom 吗？ | ❌ 按键进不去，只有 Loader |
| 刷坏了能救吗？ | ✅ 能，音量+ 进 Loader 恢复 |
| 能用 OTA 刷吗？ | ❌ rkupdate 强制要 FlashBoot loader，风险高 |
| 需要写驱动吗？ | ❌ 不需要，102 个驱动全内建 |
| 能换内核吗？ | ❌ 无源码 |
| glibc 兼容吗？ | ⚠️ 需 musl 静态或匹配工具链 |

---

## 十、设备当前状态

- 运行正常（内核 4.4.189，aarch64 Buildroot）
- 已部署工厂自检 UI（`/opt/factorytest/`，开机进入，默认开启 ADB）
- 已替换 Weston 背景与 boot 分区启动 logo
- 原厂分区备份完整保留在 `backups/`；恢复原厂 rootfs：`rkdeveloptool wlx rootfs backups/adb_full/p08_rootfs.img`