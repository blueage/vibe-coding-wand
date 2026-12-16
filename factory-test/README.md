# TR205 工厂自检 UI

为搜狗糖猫词典笔 S10（TR205 / RK3326 aarch64 / 170×320 MIPI-DSI / 1GB RAM）开发的**工厂自检界面**。开机后由 Weston 全屏启动，提供 11 项人机与硬件自检，并**默认自动开启 USB ADB**。

## 功能

| 测试项 | 检测方式 | 自动判定 |
| :--- | :--- | :--- |
| 按键 | `/dev/input/event0` 电源、`event2` 音量+/- | 三个按键均需按下并松开 |
| 微动开关 | `/dev/input/event3` `KEY_CAMERA(212)` 摄像头侧笔尖微动开关 | 按下 + 松开 |
| 触摸屏 | QML `MouseArea`（Weston Wayland 触摸输入，CST3XX） | 任意触摸并显示实时坐标/轨迹 |
| 灯光 | `/sys/class/leds/camera-led/brightness` | 手动开关后确认 |
| 摄像头 | `/dev/video0`（rkisp1 mainpath / OV7251，回退 `/dev/video1`）V4L2 实时预览 | 收到 ≥5 帧自动通过 |
| 麦克风 | `arecord` 16kHz mono S16_LE，实时 RMS 电平条 | 电平超过阈值自动通过，可录制回放 |
| 扬声器 | `aplay` 合成四音提示音（RK817 功放 SPK 通路） | 播放完成后人工确认 |
| 蓝牙 | rfkill 上电 + `brcm_patchram_plus1` 加载 BCM4343A1 固件（MAC 由 wlan0 MAC 派生），`hciconfig hci0 reset/up/piscan`；页面可 `hcitool scan` 扫描附近设备（最长约 12 秒） | `hci0` 出现并 UP RUNNING 自动通过 |
| WiFi | `ip link set wlan0 up` + `iw dev wlan0 scan` 扫描 AP，显示 SSID 与信号强度 | 扫描成功并发现 ≥1 个网络自动通过 |
| 电池电量 | 轮询 `/sys/class/power_supply/battery/{capacity,status,voltage_now,current_now}` | 读取到有效容量百分比自动通过 |
| 充电状态 | 轮询 `usb/online`、`ac/online` 与 `battery/status` | 检测到 USB/AC 已连接或 Charging 自动通过 |
| ADB | 启动时确保 `/etc/init.d/.usb_config` 含 `usb_adb_en` 且 `adbd` 运行 | 顶栏显示 "ADB 开" |
| 关机 | 首页右下角"关机"按钮 → 确认弹窗 → helper 执行 `/sbin/poweroff`（退出前熄灭 LED） | 需二次确认 |

## 架构

- `FactoryTest.qml`：QtQuick 2.7 UI（170×320 竖屏，旋转 90° 适配 Weston 320×170 逻辑画布）。
- `helper.c` → `factorytestd`：纯 C、musl 静态链接（适配笔端 glibc 2.29），提供本地 WebSocket `ws://127.0.0.1:18770` JSON 接口及全部硬件访问：
  - evdev 按键/微动开关事件
  - V4L2 mmap 摄像头采集，写 `/tmp/factorytest_cam_{a,b}.bmp` 供 QML `Image` 轮询显示
  - `arecord` / `aplay` / `amixer` 音频测试
  - LED sysfs 控制（退出/异常信号时自动熄灭）
  - 蓝牙初始化/扫描、WiFi 扫描、电池与充电状态轮询（每 500ms 广播 `power_status`）
  - 关机（`poweroff` 命令）
- `launch.sh`：开机启动（或手动）拉起 helper 与 `qmlscene`，持续监控并在任一进程退出时自动重启，同时保证 ADB 开启、背光点亮。

## 编译

```bash
cd factory-test
./build.sh
# 需要 musl-gcc；产物 factorytestd 为静态 aarch64 ELF
```

## 部署

### 临时测试（adb）

```bash
adb shell mkdir -p /opt/factorytest
adb push factorytestd FactoryTest.qml launch.sh /opt/factorytest/
adb shell chmod +x /opt/factorytest/factorytestd /opt/factorytest/launch.sh
adb shell 'nohup /opt/factorytest/launch.sh >/tmp/factorytest_launch.log 2>&1 &'
```

### 固化进 rootfs（推荐）

将 `factorytestd`、`FactoryTest.qml`、`launch.sh` 写入 rootfs 镜像 `/opt/factorytest/`，修改 `/etc/init.d/S50launcher` 在启动时执行 `/opt/factorytest/launch.sh`，并确保 `/etc/init.d/.usb_config` 首行为 `usb_adb_en`。刷写后开机即进入自检 UI 且默认开启 ADB。

```bash
# 修改 ext4 rootfs 镜像示例
debugfs -w rootfs.img
  rm /opt/factorytest/factorytestd
  write factorytestd /opt/factorytest/factorytestd
  rm /opt/factorytest/FactoryTest.qml
  write FactoryTest.qml /opt/factorytest/FactoryTest.qml
  rm /opt/factorytest/launch.sh
  write launch.sh /opt/factorytest/launch.sh
  sif /opt/factorytest/factorytestd mode 0100755
  sif /opt/factorytest/launch.sh mode 0100755
  quit

# Loader 模式刷入 rootfs
rkdeveloptool wlx rootfs rootfs.img
```

- 开机背景图（Weston）可通过 `/opt/factorytest/logo.png` 替换，详见 [docs/BOOT_SPLASH.md](../docs/BOOT_SPLASH.md)。
- 需要 musl-gcc（若开发机缺少 `libatomic_asneeded.a`，可将 `/usr/lib/libatomic_asneeded.a` 软链到 `/usr/lib/musl/lib/`）。

## 回退

- 删除/还原 `/opt/factorytest` 与 `/etc/init.d/S50launcher` 即可回到原厂启动流程。
- 恢复原厂 rootfs：Loader 模式下 `rkdeveloptool wlx rootfs backups/adb_full/p08_rootfs.img`。
- 完整备份/恢复说明见 [docs/RESTORE_GUIDE.md](../docs/RESTORE_GUIDE.md)。