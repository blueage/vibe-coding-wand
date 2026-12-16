# TR205 恢复通道分析（阶段 0.5）

抓取日期：2026-12-15
设备序列号：`<REDACTED_SERIAL>`

**本文档只记录发现，不包含执行任何操作的步骤。**
所有结论来自对备份分区镜像和运行中系统的只读分析。

---

> [!WARNING] 本文档部分结论已被后续分析推翻
>
> 后续完成的 [UBOOT_ANALYSIS.md](./UBOOT_ANALYSIS.md) 与
> [RECOVERY_UPDATE_ANALYSIS.md](./RECOVERY_UPDATE_ANALYSIS.md) 表明：
>
> - 「misc → boot-recovery (BCB)」通道**没有代码证据**，Ghidra 分析确认 BCB 字符串无有效引用
> - 「bootonce-bootloader」同样无证据
> - recovery 确实能进入（按键触发），但其**唯一的刷写来源是 SD 卡**
>   (`/mnt/sdcard/sdupdate.img`)，而本机没有 SD 卡槽
> - **实际可用的恢复手段为零**（能进 recovery 但不能刷写）
>
> 本文档以下内容保留原始分析过程，阅读时请以上述三份文档的结论为准。

## 摘要

这支笔**不是**"没有任何恢复手段"的裸设备。经分析确认存在至少 **4 条恢复通道**，
其中 3 条通过标准 Android BCB（Bootloader Control Block）机制触发。

之前"maskrom 进不去 → 没有退路"的判断是**错误的**，已更正。

---

## 关键证据

### 1. boot 与 recovery 都是标准 Android 镜像

```
p04_boot.img      magic = "ANDROID!"
p05_recovery.img  magic = "ANDROID!"
```

recovery 镜像内部结构：
- kernel: LZ4 压缩（`04 22 4d 18`），解压后约 15MB
- ramdisk: gzip 压缩，解压后 20MB，内含完整 BusyBox rootfs
- 页大小：2048

### 2. recovery 是真实可运行的环境（有执行记录）

`/userdata/recovery/log` 显示原厂确实跑过 recovery 并执行了格式化：

```
Starting recovery on Mon Aug  7 05:14:34 2017
buf = /dev/block/by-name/misc
I:Boot command: boot-recovery          ← uboot 通过 misc 传参
I:Got arguments from boot message      ← 从 BCB 解析出参数
Command: "recovery" "--wipe_all"       ← 实际执行了全盘清除
...
Formatting /userdata...
format '/dev/block/by-name/userdata' to ext2 filesystem
executing '/sbin/mke2fs'
Formatting /mnt/sdcard...
```

recovery 的 fstab（从日志提取）：
```
10 /dev/block/by-name/misc     /misc      emmc   defaults 0 0
11 /dev/block/by-name/aidata   /aidata    ext2   defaults 0 2
12 /dev/block/by-name/oem      /oem       ext2   defaults 0 2
13 /dev/block/by-name/userdata /userdata  ext2   defaults 0 2
14 /dev/block/by-name/sdcard   /mnt/sdcard ext2  defaults 0 2
```

### 3. recovery 支持的命令（从二进制字符串提取）

```
boot-recovery      ← 启动标志
--update           ← 刷写 update 包
update_package     ← 指定 update.zip 路径
wipe_data          ← 清除用户数据
wipe_all           ← 全盘清除
```

### 4. uboot 内含完整 BCB 处理逻辑

ucode 中相邻字符串（偏移 0x98ae8 起）：

```
reboot-bootloader
WARNING: Unable to load the BCB.
bootonce-bootloader
Could not write to misc partition
misc partition too small.
Could not read from misc partition
ANDROID!
```

`BCB` = Bootloader Control Block，即 Android 标准的 `struct bootloader_message`。

### 5. uboot 支持三种 recovery 触发方式

```
boot mode: recovery (cmd)
boot mode: recovery (key)      ← 按键方式（"电源+音量+"很可能就是它）
boot mode: recovery (misc)     ← misc 分区方式
Boot from Recovery partition
```

### 6. uboot 提供 rockusb 下载模式

```
rockusb 0 $devtype $devnum
setenv preboot; rockusb 0 ${devtype} ${devnum}
Enter rockusb failed, fallback to bootrom...
```

以及调试命令（需 uboot 串口/命令行，正常启动时 bootdelay=0 无法进入）：
```
[n] rktest rockusb  - test rockusb, enter download mode
[n] rktest brom     - test bootrom, enter download mode
[n] rktest android  - test android bootflow
```

### 7. 系统内有 OTA 工具

```sh
# /usr/bin/fastupdate.sh
updateEngine --image_url=/userdata/update.img --misc=update --savepath=/userdata/update.img --reboot &
```

```sh
# /usr/bin/update  → 写 /userdata/recovery/command
/userdata/recovery/command
/userdata/recovery/log
```

注意：`updateEngine` 二进制在系统中**不存在**，fastupdate.sh 调用会失败。
但 `/usr/bin/update` 和 `/usr/bin/rkupdate` 存在。

### 8. misc 分区当前状态

- 大小：4096KB（分区 3）
- **当前内容全为 0x00**（见 `misc_head.bin`）

说明原厂 BCB 从未被使用，结构未被占用，是干净状态。

---

## 四条恢复通道

| # | 通道 | 触发方式 | 能力 | 已验证 |
| :--- | :--- | :--- | :--- | :--- |
| 1 | **recovery** | 写 misc `boot-recovery` + reboot | 跑 recovery 命令、刷 update.zip、wipe | 有执行记录 |
| 2 | **rockusb (bootonce)** | 写 misc `bootonce-bootloader` + reboot | 从 USB 烧写任意分区 | uboot 内置 |
| 3 | **rockusb (rktest)** | uboot 命令行 | 同上 | 需 uboot 交互 |
| 4 | **maskrom** | 按键/短接 SOC | SoC 级烧写，最底层 | **组合未知** |

通道 1、2 都依赖 `misc` 分区，而 misc 是全零的干净状态。

---

## 尚未确认的关键点（动手前必须解决）

1. **`bootloader_message` 的精确字段布局**
   Android 标准定义（AOSP `bootloader_message.h`）：
   ```c
   struct bootloader_message {
       char command[32];   // 偏移 0
       char status[32];    // 偏移 32
       char recovery[768]; // 偏移 64
       char stage[32];     // 偏移 832
       char reserved[1184];// 偏移 864
   };  // 总计 2048 字节
   ```
   但 RK 分支可能扩展（加 `slot`、`bcb_crc` 等字段），需从 uboot 二进制反汇编确认。

2. **uboot 是否校验 BCB 的 CRC**
   若 uboot 校验 `bcb_crc`，手写的内容会被判为无效并忽略。

3. **4032 字节对齐要求**
   部分实现要求 BCB 位于 misc 分区起始，且不加 padding；写入方法（`dd` 的 `conv=sync` 等）会影响结果。

4. **触发后如何退出**
   `boot-recovery` 是否会被 recovery 自动清除（写 `command` 为空）？若不自动清除
   会形成"每次启动都进 recovery"的循环。

5. **"电源+音量+"当时到底进了什么模式**
   屏幕显示中文但 USB 不枚举。若是 `recovery (key)`，则 recovery 的显示层
   （framebuffer/font）可能有问题，这也解释了"出错"。

---

## 如果将来要验证（本次未执行）

安全顺序建议：

```
1. 反汇编 uboot 的 BCB 读写函数，确认字段偏移与 CRC 规则
   （对 p01_uboot.img，aarch64，用 objdump / Ghidra）
2. 先做"写入-读回"验证：往 misc 写一串可识别的测试数据，
   重启后确认 uboot 未受影响（正常进系统），再清除
3. 触发 bootonce-bootloader（一次性，比 boot-recovery 更安全）
4. 最后才考虑 boot-recovery
```

**每一步之前都应确认：能否用 adb 恢复写回。**

---

## 相关文件

| 文件 | 内容 |
| :--- | :--- |
| `recovery.log` | 原厂 recovery 实际执行日志（16KB） |
| `recovery.bin` | 从 p05_recovery.img 提取的 recovery 二进制（82KB，stripped） |
| `supported_commands.txt` | recovery 支持的命令列表 |
| `misc_head.bin` | misc 分区前 4KB（当前全零） |

原始分区镜像在 `backups/` 目录。
