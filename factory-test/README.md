# TR205 工厂自检 UI

为搜狗糖猫词典笔 S10（TR205 / RK3326 aarch64 / 170×320 MIPI-DSI / 1GB RAM）开发的**工厂自检界面**。开机后全屏启动（标题 `Rick C-137`）。首屏仅保留 **Hermes 语音助手** 与 **设置** 两个入口；设置页包含 **工厂测试**（9 项硬件自检）、**开发者模式**（ADB 开关）、**WiFi** 管理与 **关于**（播放本地视频《Rick and Morty in the Eternal Nightmare Machine》并致敬 Rick Sanchez，视频位于 `/mnt/sdcard/tr205/about.mp4`，竖屏 170×90 与屏幕等宽显示，点击视频横屏全屏播放（源视频转码为 320×170 原生点对点像素，上下各裁切少量以铺满屏幕、左右无黑边），再点返回竖屏）四项；所有界面使用纯黑背景；顶栏右侧实时显示电池电量与充电状态，并**默认自动开启 USB ADB**。所有页面均无返回按钮，统一从屏幕左边缘向右滑动返回上级页面（Hermes 页也使用同一套全局手势；Hermes 录音中禁用）。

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
| WiFi | `iw dev wlan0 scan` + `wpa_cli` 管理已保存/其他网络、密码键盘连接、断开与忘记 | 扫描成功并发现 ≥1 个网络自动通过 |
| ADB | 设置 → 开发者模式 中的 ADB 开关卡片通过 `/etc/init.d/S50usbdevice start adb_on|adb_off` 即时开关 USB 调试；启动时 `launch.sh` 仍会确保 ADB 开启 | 卡片实时显示 已开启/已关闭 |
| 电量/充电 | 顶栏右侧原机风格电池图标 + 百分比；轮询 `battery/{capacity,status}` 与 `usb/ac online`（`power_status`，每 500ms） | 充电时电池图标/闪电变绿，低电量（≤15%）变红 |
| 关机 | 首页右下角"关机"按钮 → 确认弹窗 → helper 执行 `/sbin/poweroff`（退出前熄灭 LED） | 需二次确认 |

## 架构

- `FactoryTest.qml`：QtQuick 2.7 UI（原生 170×320 竖屏；Weston 回退时由 `FactoryTest_weston.qml` 包装为 320×170 并旋转 90°）。
- `helper.c` → `factorytestd`：纯 C、musl 静态链接（适配笔端 glibc 2.29），提供本地 WebSocket `ws://127.0.0.1:18770` JSON 接口及全部硬件访问：
  - evdev 按键/微动开关事件
  - V4L2 mmap 摄像头采集，写 `/tmp/factorytest_cam_{a,b}.bmp` 供 QML `Image` 轮询显示
  - `arecord` / `aplay` / `amixer` 音频测试
  - LED sysfs 控制（退出/异常信号时自动熄灭）
  - 蓝牙初始化/扫描、WiFi 扫描/连接/断开/忘记、电池与充电状态轮询（每 500ms 广播 `power_status`）、ADB 开关（`adb_set` → `adb_state`）
  - 关机（`poweroff` 命令）
- `launch.sh`：开机启动（或手动）拉起 helper 与 `qmlscene`，持续监控并在任一进程退出时自动重启，同时保证 ADB 开启、背光点亮。默认使用 **EGLFS 直连**（`QT_QPA_PLATFORM=eglfs` + `eglfs_kms`，不启动 Weston）；在 `/opt/factorytest/ui_backend` 写入 `weston` 可回退到 Weston + `FactoryTest_weston.qml`。
- `S50launcher`：EGLFS 模式下只启动 `sg_system.sh` 与 `launch.sh`，不再提前拉起 Weston。
- 锁屏/空闲休眠：非按键测试页单击电源键 → 熄灭背光并进入 `mem` 挂起；再次按电源键或触摸锁屏可解锁。解锁状态 30 秒无触摸/按键操作会自动锁屏并挂起；唤醒后若 30 秒未解锁也会自动再次挂起（锁屏显示倒计时，`lock_state` 消息带 `auto_sleep_ms`）。helper 读取 `/dev/input/event1` 触摸屏事件与全部按键事件来重置空闲计时。按键测试页会自动禁用锁屏/自动休眠，避免影响按键测试（`lock_enable` / `lock_state` / `unlock` WebSocket 消息）。
- `wifi_connect.sh`：开机和每次休眠唤醒后确保 `wlan0` 连接到 `/userdata/cfg/wpa_supplicant.conf` 中配置的 WiFi（必要时启动 `wpa_supplicant` 并通过 `dhcpcd -n` 续租），锁屏显示 WiFi 连接状态/IP（`wifi_link` 消息）。cywdhd 驱动在挂起时保持关联和 IP，唤醒后无需重连即可 ping 通。
- `battery_monitor.sh`：电池放电/待机功耗记录脚本（10s 采样到 `/mnt/sdcard/tr205/battery_monitor.csv`，并实时更新 `battery_summary.txt` 的电流、功率和剩余续航估算；分休眠/息屏与唤醒/亮屏两段统计，支持休眠断档识别与容量斜率估算）。用法：`battery_monitor.sh {start|stop|status|report}`。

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
## Hermes 语音助手与音量键

- 首屏 `Hermes` 卡片进入语音对话：进入后进入横屏页面（320×170 内容旋转 -90° 填满 170×320 屏幕，将笔横过来使用，表格/代码更宽），隐藏顶部返回/ADB 栏，整屏为回复区；按住屏幕说话、松开发送（上划取消录音；按住超过 1 秒后下划松手=锁定录音，再点击屏幕发送，锁定后也可上划取消）；通过全局左边缘右划手势返回首屏。录音开始即经笔上 Tailscale userspace 代理（`127.0.0.1:1055`）建立连接，边录边以 `X-TR205-Frame: len32be` 长度前缀帧流式上传 16 kHz 单声道语音（4 字节大端长度+数据，0 长度帧结束，`0xFFFFFFFF` 为取消，不依赖 TCP half-close）；音频在笔端做 4-bit IMA ADPCM 压缩（`X-TR205-Audio: adpcm4`，约 8 KB/s，桥接解码回 16-bit PCM 再送云端/本地识别），避免 Tailscale 上行抖动导致字幕延迟。识别文本先显示在回复区，正式回复到达后替换；回复区对 Markdown 做轻量 RichText 渲染（标题、粗体/斜体/删除线、行内代码、代码块、列表、引用、链接、分隔线）；底部固定一行状态栏，思考/工具状态逐条直接替换显示（过长省略，不滚动），通过 WebSocket 实时更新。录音和思考时屏幕四周显示 Apple Intelligence 风格的动态多色流光边框（GLSL ShaderEffect，青/紫/粉/橙渐变流动+呼吸感，录音中流动更快）。
- 实时字幕与自动断句：火山引擎实时 ASR 使用 `server_vad`（静音 800ms 自动断句），桥接在录音上传期间就把云端 `partial` 累积文本作为 NDJSON `{"event":"partial"}` 实时推回，笔端 `helper` 用独立读线程与 PCM 上传并行接收并转发给 QML，录音时回复区即可流式显示识别文字；松手后 VAD 已断句的段落逐段 `completed`，最终结果覆盖显示为正式识别文本。
- 宿主机桥接：`scripts/run_hermes_bridge.sh`（默认 SenseVoice int8 本地转写，模型 `/home/bluez/.cache/sherpa-onnx/sense-voice`，sherpa-onnx 运行库 `/home/bluez/.local/share/tr205-hermes/sherpa`，端口 18081）；通过 Hermes Gateway 实时通道把笔的提问投递到 `jarvis` profile 的 Jarvis Bot Chat（无 Bot Chat 时回退为可见 GUI 会话），并流式转发 `reasoning.delta`/`tool`/`message.delta`；- 笔端走 `/api/v1/ask_audio_pcm_stream`（旧 `/api/v1/ask_audio_stream` 及旧的 `TR205_PCM_END_V1`+半关闭格式保留兼容）NDJSON 流式显示；最长录音 120 秒（支持长段背诵/多句输入）。
- 云端大模型 ASR（可选）：`/home/bluez/.config/tr205-hermes.env` 中设置 `HERMES_STT_BACKEND=volcengine` 和 `HERMES_VOLC_API_KEY`（火山引擎「流式语音识别 2.0」API Key，模型 `seed-asr-realtime-2.0`）；桥接收音时会把 PCM 实时转发到 `wss://openspeech.bytedance.com/api/v3/speech-to-text/realtime`，松手后直接返回云端转写结果，失败或空结果自动回退本地 SenseVoice。`HERMES_VOLC_ASR_DELAY` 可调 `high`/`low`。`HERMES_PROFILE` 可切 profile，`HERMES_STT_BACKEND=whisper` 回退 faster-whisper。
- 网络就绪门控：`helper` 后台线程经 Tailscale SOCKS 访问桥接 `/ping` 探测端到端连通性，通过 WebSocket `hermes_net`/hello/status 的 `hermes_net` 字段同步给 QML；每次唤醒/解锁及打开 Hermes 页都会重新探测，未就绪时按钮和按住说话都会禁用并显示“网络准备中”，避免唤醒后网络冷启动直接报“Tailscale 代理 1055 未就绪”。
- 路由策略：完全走 Tailscale SOCKS5（WireGuard 在局域网内本身也是直连 UDP，实测比跨子网直连 TCP 更稳更快），不再使用本地 UDP 发现/直连兜底。helper 日志记录 `hermes route=tailscale ...`。
- 识别后校正：`scripts/stt_correct.py` 在 SenseVoice 输出上做本地快速纠错（精确别名 + 模糊拼音匹配，单句约 1–10ms，无额外模型/网络请求）；词表在 `scripts/stt_corrections.txt`，每行写一个词（按拼音纠同音/近音字）或 `错误写法=正确写法`，改完重启桥接即可生效。pypinyin 安装在 `/home/bluez/.local/share/tr205-hermes/pylib`，由 `run_hermes_bridge.sh` 加入 `PYTHONPATH`。
- `launch.sh` 开机自动拉起 `/mnt/sdcard/tr205/tailscale/start_tailscale.sh`（userspace-networking + SOCKS5 1055）；`wifi_connect.sh` 连上 WiFi 后在后台对 `100.77.77.100` 做一次 `tailscale ping` 预热路径，`helper` 的 SOCKS5 握手超时 8s 并自动重试最多 3 次，避免唤醒后第一次请求冷启动失败。
- 音量键（event2 `vol_up`/`vol_down`）每按一次调整 `MasterP Volume`（numid=4）±10，范围 0–99，默认 50，保存在 `/mnt/sdcard/tr205/volume`；调整时界面短暂显示音量条。

- WiFi 管理页：支持扫描 AP、区分我的网络/其他网络、屏幕键盘明文输入密码并通过 wpa_cli 连接并保存配置，已保存网络可断开/忘记。
