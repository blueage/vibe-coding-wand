# TR205 硬件档案（阶段 0 成果）

本目录是重写固件前的**硬件信息存档**。所有数据在 eMMC 完好、笔正常运行的状态下抓取，
一旦刷机失败，这些信息无法从设备上重建。

抓取日期：2026-12-15
设备序列号：`<REDACTED_SERIAL>`

## 文件说明

| 文件 | 内容 | 用途 |
| :--- | :--- | :--- |
| `rk3326-TR205.dts` | 2062 行，完整设备树源码（人可读） | 重写内核时的 DTS 基础，也是硬件连接的权威依据 |
| `dt_full.hex` | 3259 个属性的原始十六进制 | 完整备份，若 dts 转换有遗漏可回溯 |
| `rk3326-evb-lp3-v10.dtb` | 96KB 原始 FDT 二进制 | 内核实际加载的设备树原件 |

## 硬件清单

| 部件 | 型号 | 接口 | 地址/参数 |
| :--- | :--- | :--- | :--- |
| SoC | Rockchip RK3326 (PX30 系列) | — | 四核 Cortex-A53 |
| 内存 | LPDDR3 **1GB** | — | `ddr_timing` 节点 |
| 存储 | eMMC **3.36GB** | `mmcblk1` | 12 个分区，GPT |
| 屏幕 | **ST7789V2** | MIPI-DSI `dsi@ff450000` | 初始化序列在 `panel` 节点 |
| 背光 | PWM | `pwm-backlight` | `pwms = <0xc4 0 0x61a8 0>`，0–255 级 |
| 触摸屏 | **CST3XX**（Hynitron） | I2C-1 | `0x55` |
| PMIC | **RK817** | I2C-0 | `0x20` |
| 音频功放 | **AW87519** | I2C-1 | `0x58` |
| 摄像头 | **OV7251** | I2C-2 / MIPI | `0x60`，/dev/video0–5 |
| GPU | Mali-T602 | — | `arm,malit602` |
| 蓝牙 | BT Classic SPP | UART | BD_ADDR `20:4E:F6:7D:4E:10` |
| WiFi | Cypress cywdhd | SDIO | 驱动模块 `cywdhd` |

## 设备树来源

```
compatible = "rockchip,rk3326-evb-lp3-v10-linux", "rockchip,rk3326";
model = "Rockchip rk3326 evb lpddr3 v10 board for linux";
```

**关键结论**：搜狗是拿 **Rockchip 官方 RK3326 EVB（LPDDR3 v10）开发板** 改的，
不是从零设计的板子。这意味着：

- Rockchip 官方 SDK / 社区 Armbian / EmuELEC 的 RK3326 支持可直接参考
- 官方 EVB 设备树公开可得，可与本目录的 dts 逐项对照
- uboot `LOADER` 分区是标准 Rockchip 格式

## 启动链路

```
eMMC 第 0 扇区 GPT
  └─ idbloader (DDRI init + miniloader)   [偏移 0x4000，已备份在 mmcblk1_gpt_idbloader.img]
      └─ uboot  (分区1)  → 验证签名 "LOADER"，含 do_boot_rockchip
          └─ boot (分区4) → Linux 4.4.189 + DTB + initramfs
              └─ rootfs (分区8) → ext4，/etc/inittab 启动
                  └─ /oem/bin/sg_launch.sh → 若能读 /userdata/system/dicpen 则执行
```

内核命令行（`/proc/cmdline`）：

```
storagemedia=emmc androidboot.storagemedia=emmc androidboot.mode=normal
androidboot.serialno=<REDACTED_SERIAL> rw rootwait loglevel=9
earlycon=uart8250,mmio32,0xff160000 swiotlb=1 console=ttyFIQ0
root=PARTUUID=614e0000-0000 rootfstype=ext4
snd_aloop.index=7 snd_aloop.use_raw_jiffies=1
```

USB 为 **OTG 模式**（`dr_mode = "otg"`），意味着 maskrom 烧写通道存在。

注意：**串口控制台在 `ttyFIQ0`，UART 基址 `0xff160000`**。这意味着理论上可以通过
UART 引出调试口（但需拆机找焊点）。

## 重写固件的路线建议

| 阶段 | 内容 | 风险 | 前置条件 |
| :--- | :--- | :--- | :--- |
| 0 | 硬件信息存档 | 无 | ✅ 已完成 |
| 1 | **验证 maskrom 可达性**（关键前提） | 无 | 物理按键组合需实测 |
| 2 | 替换 rootfs 分区（保留原厂内核） | 中 | maskrom 可用 |
| 3 | 替换内核（用本目录 DTS） | 高 | 阶段 2 验证通过 |
| 4 | 全盘重做 uboot + 内核 + rootfs | 很高 | maskrom 已验证可达 |

### 关于"SD 卡启动"——不可行（重要更正）

RK3326 SoC 确实支持 SD 卡优先启动，但这支笔**没有 SD 卡槽**，且设备树中该控制器未启用：

```
dwmmc@ff370000 (sdmmc)  status = "disabled"   ← SD 卡接口未引出
dwmmc@ff380000 (sdio)   status = "okay"       ← WiFi 模块，non-removable
dwmmc@ff390000 (emmc)   status = "okay"       ← eMMC，non-removable
```

`/sys/class/mmc_host/` 下只有 mmc0(SDIO/WiFi) 与 mmc1(MMC/eMMC)，
`/dev/` 下无 `mmcblk0`，确认**不存在可移动存储接口**。

因此不存在"不动 eMMC 就能试运行自制系统"的零风险路径。

### 替代方案：eMMC 内部分区切换

既然没有外部介质，只能利用 eMMC 内部空间。可用分区：

| 分区 | 大小 | 现状 | 备注 |
| :--- | :--- | :--- | :--- |
| recovery (p5) | 32MB | recovery 镜像 | 可放自制内核 |
| aidata (p9) | 1024MB | 待确认用途 | 空间充足 |
| audiodata (p11) | 1536MB | 音频数据 | 可临时使用 |
| sdcard (p12) | 2987MB | 用户存储 | 空间最大 |

思路：保留原厂 `uboot`(p1) 与 `boot`(p4) 不动，把自制系统写入空闲分区，
通过 `misc` 分区或 uboot 环境变量切换启动目标。失败时改回原厂参数即可。

### 缺失的关键信息

- **maskrom 进入方式**：RK 设备通常需按住某键插入 USB。笔上按键为音量±、电源，
  组合方式未验证。**若 uboot 刷坏且进不去 maskrom，只能拆机短接。**
- **实际 kernel .config**：可从 `p04_boot.img` 提取 `IKCONFIG`，或从 `/proc/config.gz`
  （若内核编译了该选项）。尚未验证。

## 恢复通道

关于 recovery / rockusb / BCB 机制的完整分析，见
[recovery/RECOVERY_ANALYSIS.md](./recovery/RECOVERY_ANALYSIS.md)。

要点：设备存在至少 4 条恢复通道（recovery、bootonce-bootloader、rktest rockusb、
maskrom），其中 3 条基于 Android BCB（`misc` 分区），当前 misc 为全零干净状态。

**重要更正**：本目录早期版本称"SD 卡启动实验"为阶段 1，该方案不可行；
且曾判断"没有退路"，也不准确。详见上述分析文档。

## 如何重新抓取

若需更新，笔保持开机 + ADB 打开：

```bash
S=$(adb devices | awk '/\tdevice$/{print $1; exit}')
adb -s $S shell 'find_dev(){ for p in "$1"/*; do if [ -d "$p" ]; then find_dev "$p"; elif [ -f "$p" ]; then v=$(od -An -tx1 -v "$p" 2>/dev/null | tr -d " \n"); printf "%s\t%s\n" "$p" "$v"; fi; done; }; find_dev /proc/device-tree' > dt_full.hex
```

然后用 `/tmp/dt2dts.py`（脚本未保存在仓库中，需重建）或直接读 hex。
