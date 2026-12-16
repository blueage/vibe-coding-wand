# TR205 固件研究与刷机开发

搜狗糖猫词典笔 S10（型号 `TR205`，Rockchip RK3326，aarch64，Linux 4.4.189）的固件研究、分区备份、刷机验证与工厂自检 UI 代码库。

> 本仓库已移除早期无线语音魔棒项目内容，只保留 TR205 固件/刷机/硬件研究相关资料。

---

## 快速开始

### 1. 原机开启 ADB（通用工程密码）

1. 笔正常开机进入原厂系统。
2. 打开 **设置 → 关于本机**。
3. 连续快速点击 **「序列号」**，弹出 9 位数字密码键盘。
4. 输入全机型通用工程密码：

```text
741258963
```

5. 进入隐藏工程界面后打开 **USB 调试 / ADB 调试**。
6. USB 设备 ID 从 `VID_2207&PID_0001`（MTP）变为 `VID_2207&PID_0011`（ADB Interface），默认即为 `uid=0(root)` Buildroot Shell。

详细步骤和问题排查见 [docs/ADB_UNLOCK_GUIDE.md](docs/ADB_UNLOCK_GUIDE.md)。

### 2. 进入 Loader 模式刷机

```text
关机 → 按住「音量+」不放 → USB 直连电脑（不经 Hub）→ 保持约 5 秒后松手
```

电脑端确认设备（期望 `VID 0x2207, PID 0x330d`）：

```bash
rkdeveloptool ld
rkdeveloptool ppt
```

常用命令：

```bash
rkdeveloptool wlx <分区名> <镜像文件>   # 按分区名写入（推荐）
rkdeveloptool wl <LBA> <镜像文件>       # 按 LBA 写入
rkdeveloptool rl <LBA> <扇区数> <文件>  # 读取（仅前 32MB）
rkdeveloptool rd                        # 重启设备
```

> ⚠️ 刷写前务必先完整备份原机分区。恢复命令见 [docs/RESTORE_GUIDE.md](docs/RESTORE_GUIDE.md)。
> Loader 的 `rl` 只能可靠读取前 32MB，大分区请开机后通过 ADB 备份，写入不受此限制。

### 3. 编译/部署工厂自检 UI

```bash
cd factory-test
./build.sh
adb push factorytestd FactoryTest.qml launch.sh /opt/factorytest/
adb shell chmod +x /opt/factorytest/factorytestd /opt/factorytest/launch.sh
```

`launch.sh` 会在开机后拉起 `factorytestd` 与 QML 界面，并默认保证 ADB 开启。完整说明见 [factory-test/README.md](factory-test/README.md)。

---

## 文档索引

| 文档 | 内容 |
| :--- | :--- |
| [docs/HANDOFF.md](docs/HANDOFF.md) | 项目现状、环境准备、刷机操作速查、迁移注意事项 |
| [docs/DEVELOPMENT_GUIDE.md](docs/DEVELOPMENT_GUIDE.md) | 硬件事实、分区表、刷机能力、开发工具链、rootfs 修改 |
| [docs/ADB_UNLOCK_GUIDE.md](docs/ADB_UNLOCK_GUIDE.md) | 原机开启 ADB 步骤与通用工程密码 |
| [docs/RESTORE_GUIDE.md](docs/RESTORE_GUIDE.md) | 原厂分区备份校验与恢复手册 |
| [docs/BOOT_SPLASH.md](docs/BOOT_SPLASH.md) | 开机画面两层替换（Weston 背景 + boot 分区 logo） |
| [factory-test/README.md](factory-test/README.md) | 工厂自检 UI：按键/触摸/摄像头/灯光/MIC/扬声器/蓝牙/WiFi/电量/充电 |
| [hardware-dump/README.md](hardware-dump/README.md) | 设备树、硬件清单、启动链路等硬件档案 |
| [hardware-dump/recovery/FLASH_ATTEMPT_LOG.md](hardware-dump/recovery/FLASH_ATTEMPT_LOG.md) | 刷机通道实测记录与踩坑结论 |

---

## 目录结构

```text
.
├── docs/                 # 开发、ADB、刷机恢复、开机画面文档
├── factory-test/         # 工厂自检 UI（QML + C helper + 启动脚本）
├── hardware-dump/        # 设备树、硬件信息、recovery/uboot 固件分析
├── scripts/              # ADB 探测、原厂备份、迁移准备脚本
└── backups/              # 原厂分区备份（已 gitignore，不随仓库分发）
```

---

## 关键结论

- **刷写通道可用**：Loader 模式下 `rkdeveloptool wlx <分区> <镜像>` 已验证，rootfs/boot 均可单独刷写。
- **恢复能力**：可通过音量+ 进入 Loader 刷回原厂备份；MaskROM 按键组合未验证，刷写 uboot/trust 风险极高。
- **OTA 不可取**：`rkupdate` 强制要求包含 `FlashBoot` loader 条目，无法只刷单个分区，不建议走 OTA。
- **用户态兼容性**：原机为 Buildroot + glibc 2.29，自制程序建议使用 `musl-gcc -static` 静态编译。
- **工厂自检**：`factory-test/` 提供 11 项硬件自检并默认开启 ADB，可固化进 rootfs 镜像 `/opt/factorytest/`。

---

## 许可

[MIT License](LICENSE)