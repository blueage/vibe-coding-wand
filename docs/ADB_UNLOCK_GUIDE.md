# 开启搜狗糖猫词典笔 S10 (`TR205`) 的 ADB Root 调试权限

> `TR205`（`TMOS 1.5.1`，Buildroot Linux 4.4.189 aarch64）启用 ADB 后默认即为 `uid=0(root)` Shell，不需要拆机或短接。

---

## 一、前置提醒

1. **数据线与 USB 口**：
   - 必须使用带数据传输能力的 USB-C 数据线，直连电脑主板 USB 口；
   - 部分 USB Hub / 扩展坞会导致设备报错（Windows 代码 10）或频繁掉线，建议直连。
2. **ADB 开关在系统设置中开启**：
   - 关机状态下按音量键插线不会进入常规 ADB；请先正常开机。
3. **USB ID 对照**：
   - 未开启 ADB：`USB\VID_2207&PID_0001`（MTP / `TEEMO DICPEN`）；
   - 已开启 ADB：`USB\VID_2207&PID_0011`（ADB Interface）。

---

## 二、词典笔端开启 ADB（含通用工程密码）

1. 词典笔正常开机，进入搜狗原厂主界面；
2. 进入 **「设置」→「关于本机」**（型号 `TR205`，系统版本 `TMOS 1.5.1`）；
3. 找到 **「序列号」** 条目，**连续快速点击「序列号」多次**，弹出 9 位纯数字密码键盘；
4. 输入 TR205 全型号通用工程/Root 密码：

   ```text
   741258963
   ```

   > 记忆技巧：九宫格数字键盘从上到下竖着三列依次输入（`7-4-1`、`2-5-8`、`9-6-3`）。
   > 该密码为 TR205 原厂统一工程口令，无需按设备序列号单独算号。

5. 验证通过后进入隐藏工程调试界面，打开 **「ADB 调试 / USB 调试」** 开关；
6. 使用 USB-C 数据线直连电脑，USB 设备指纹切换为 `VID_2207&PID_0011`。

---

## 三、电脑端验证 ADB

### Linux / macOS

```bash
bash ./scripts/check_adb.sh
# 或直接
adb devices
adb shell uname -a
```

macOS 如未安装 adb，脚本会尝试下载 Google 官方 `platform-tools` 到 `tools/`。

### Windows

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\check_adb.ps1
```

若 `adb devices` 为空：

- 打开设备管理器确认已从 `PID_0001` 变为 `PID_0011`；
- 若 `ADB Interface` 带黄色感叹号，通过 Windows 可选更新安装 Google WinUSB / Android ADB 驱动，或更换直连 USB 口；
- 在笔端确认已输入密码 `741258963` 并打开 ADB 开关。

### 通过标准

脚本输出中：

- `"ok": true`
- `"arch": "aarch64"`

---

## 四、常见问题

- **`adb shell getprop` / `wm` / `adb reverse` 提示 not found 或 error: closed？**
  正常。TR205 运行 Rockchip RK3326 Buildroot Linux + Qt5，不是标准 Android 框架，没有 `getprop`、`wm` 等命令，精简版 `/usr/bin/adbd` 也不支持 `adb reverse`。日常使用 `adb push` / `adb pull` / `adb shell` 即可。
- **ADB 断开或掉线？**
  优先更换数据线、直连主板 USB 口，并确认笔端 ADB 开关仍为开启状态。
- **需要密码时提示错误？**
  确认输入的是 `741258963`（九宫格三列竖输），并确认型号为 TR205（TMOS 1.5.1）。