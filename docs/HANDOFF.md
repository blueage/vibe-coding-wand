# 移交说明（2026-12-15）

> 明天在树莓派 CM5 上继续开发。这份文档告诉你需要带走什么、怎么开始。

---

## 一、一句话现状

**已经能刷写这支笔的任何分区，并且验证通过。** 下一步是开发用户态程序替代原厂应用。

---

## 二、必须带走的文件

### 1. git 仓库（代码和文档）

```bash
git clone <repo> tr205-dev
cd tr205-dev
```

包含：全部源代码、文档、硬件信息、设备树、刷机工具源码思路。

### 2. 备份目录（**git 不含，需单独拷贝**）

```bash
# 7.2GB，用 rsync 或 U 盘
rsync -av --progress backups/ cm5:~/tr205-dev/backups/
```

| 目录 | 内容 | 大小 |
| :--- | :--- | :--- |
| `backups/adb_full/` | 7 个大分区 | 7.2GB |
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

**CM5 有 `debugfs`（Mac 没有），可以直接改 ext4 镜像。**

---

## 四、验证环境是否就绪

```bash
# 1. 插上笔，按住音量+ 直连，检查设备
rkdeveloptool ld
# 期望：DevNo=1 Vid=0x2207,Pid=0x330d,LocationID=... Loader

# 2. 看分区表
rkdeveloptool ppt

# 3. 正常启动后看 adb
adb devices
```

三项都通 = 环境就绪。

---

## 五、第一个实验（建议）

**目标**：验证工具链能产出可在笔上运行的二进制。

```bash
# 1. 写个 hello
cat > hello.c <<'EOF'
#include <stdio.h>
int main(void) {
    printf("Hello from TR205!\n");
    FILE *f = fopen("/etc/hello_marker", "w");
    if (f) { fprintf(f, "built on CM5\n"); fclose(f); }
    return 0;
}
EOF

# 2. musl 静态编译（避免 glibc 2.29 问题）
musl-gcc -static -O2 hello.c -o hello
file hello        # 应显示 statically linked

# 3. 推到笔上测试（先不刷镜像）
adb push hello /tmp/hello
adb shell chmod +x /tmp/hello
adb shell /tmp/hello
adb shell cat /etc/hello_marker
```

**这一步通了，说明开发链路打通了，可以开始写真正的程序。**

---

## 六、关键注意事项

### ⚠️ 1. glibc 版本

笔上是 **glibc 2.29**，CM5 是 2.36+。

| 做法 | 结果 |
| :--- | :--- |
| `gcc -O2` 直接编译 | ❌ 笔上可能报 `GLIBC_2.34 not found` |
| `musl-gcc -static` | ✅ 安全 |
| Buildroot 工具链 | ✅ 安全 |

**初期统一用 musl 静态编译。**

### ⚠️ 2. Loader 读取限制

`rkdeveloptool rl` 只能读前 32MB，超出返回 `0xCC`。

- **写入不受限**（`wlx` 正常）
- **读大分区用 adb**

### ⚠️ 3. USB 直连

**必须直连电脑，不要经过 Hub。** 经 Hub 时设备响应不稳定。

---

## 七、刷写操作速查

```bash
# 进 Loader：关机 → 按住音量+ → 直连 USB → 5 秒后松手

rkdeveloptool ld                      # 确认设备
rkdeveloptool ppt                     # 看分区

# 刷 rootfs（改完镜像后）
rkdeveloptool wlx rootfs rootfs_new.img

# 重启
rkdeveloptool rd

# 等系统起来验证
adb shell cat /etc/version
```

**恢复原厂 rootfs**：
```bash
rkdeveloptool wlx rootfs backups/adb_full/p08_rootfs.img
```

---

## 八、阅读顺序

1. **`docs/DEVELOPMENT_GUIDE.md`** ← 从这里开始，完整技术细节
2. `hardware-dump/README.md` — 硬件清单
3. `hardware-dump/rk3326-TR205.dts` — 设备树（调硬件时查）
4. `hardware-dump/recovery/FLASH_ATTEMPT_LOG.md` — 踩过的坑

---

## 九、已知结论（省得重走弯路）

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

- 运行正常（内核 4.4.189，dicpen/weston 在跑）
- `/etc/version` 是测试内容（`RK_MODEL=VIBE_WAND_FLASHED`）
- VibeWand **未安装**（被恢复出厂清除了）
- `userdata` 已恢复为原厂内容

想恢复 `/etc/version` 原内容：刷回 `backups/adb_full/p08_rootfs.img`。
