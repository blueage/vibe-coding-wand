# TR205 uboot 静态分析记录（Ghidra）

分析日期：2026-12-15
对象：`backups/p01_uboot.img`（4MB，U-Boot 2017.09，2020-06-29 编译）
工具：Ghidra 11.3.2 headless，AARCH64:LE:64:v8A，BinaryLoader @ 0x0

---

> [!IMPORTANT] 本文档结论已被实测推翻
>
> 本文档基于静态分析得出「uboot 不实现 BCB 机制」的结论，**这是错误的**。
>
> 2026-12-15 实测（见 [FLASH_ATTEMPT_LOG.md](./FLASH_ATTEMPT_LOG.md)）证明：
> `/usr/bin/update` 写入 misc → 重启 → recovery 正确读到
> `I:Boot command: boot-recovery` 与 `--update_package=...` 参数。
>
> **BCB 机制完全可用。** 静态分析失败的原因是：读取 BCB 的代码位于
> 之前未正确扫描的区域（ATF 与 uboot 混合镜像导致段识别偏差）。
>
> 本文档保留作分析过程记录，**结论请以 FLASH_ATTEMPT_LOG.md 为准**。

## 一、B 项结论（优先完成）：recovery 是按键触发，不是 BCB

### 决定性证据：恢复日志的两个时间段

`/userdata/recovery/log` 同时包含：

| | 出厂 2017-08-07 | 2026-12-15（用户操作） |
| :--- | :--- | :--- |
| 时间 | `Mon Aug 7 05:14:34 2017` | `Tue Dec 15 08:54:53 2026` / `08:56:54` |
| `I:Boot command` | `boot-recovery` | **无此行** |
| `I:Got arguments from boot message` | 有 | **无此行** |
| `Command:` | `"recovery" "--wipe_all"` | `"/usr/bin/recovery"` |
| 动作 | 格式化 userdata/sdcard | 仅启动，无动作 |

### 推论

1. **用户按「电源+音量+」确实进入了 recovery** —— 今天两条记录时间完全吻合。
2. **触发方式是硬件按键直接跳转 recovery 分区**，不经过 misc/BCB
   - `misc` 分区当前仍全 0（实测）
   - 无 `I:Boot command` 行
   - 无参数传递
3. 出厂时用过 BCB 路径（工厂流程），但**当前 uboot 编译配置可能已移除该路径**。

### 修正此前错误判断

之前基于"uboot 中存在 BCB 字符串"推断出 4 条恢复通道，
其中「misc → boot-recovery」和「misc → bootonce-bootloader」**不可靠**。

---

## 二、A 项过程与结果：Ghidra 静态分析

### 环境

```bash
# Ghidra 需 java 在 PATH 中（JAVA_HOME_OVERRIDE 在此版本不生效）
export PATH=/opt/homebrew/Cellar/openjdk/27.0.1.1/bin:$PATH
export XDG_CONFIG_HOME=/tmp/ghidra_user      # 沙箱下避免写 ~/Library
ghidra_11.3.2_PUBLIC/support/analyzeHeadless /tmp/ghidra_proj uboot \
  -import uboot.bin -processor AARCH64:LE:64:v8A -loader BinaryLoader -loader-baseAddr 0x0
```

注：Jython 脚本需首行加 `# -*- coding: utf-8 -*-`；
Java 脚本在 JDK 27 下编译后类加载失败，改用 Python 脚本。

### 关键数据

- 分区布局：4 个 1MB 槽位，**内容完全相同**（md5 一致），RK 冗余布局
- 单一 `LOADER` 头（0x0），0x800 起为 **ATF (BL31)**：`mscr scr_el3` / `msr vbar_el3`
- 代码区：`0x0 – 0x90000`（指令密度 100%），共 **2128 个函数**（0x8f8–0x89954）
- 数据区：`0x90000 – 0x9cxxx`（可打印率 86%，616 条字符串）

### 字符串交叉引用检测（关键）

| 字符串 | 地址 | Ghidra xref |
| :--- | :--- | :--- |
| `filename: %s no found.`（对照） | 0xae57c | **1** ✅ |
| `Enter rockusb` | 0x9c08c | 0 |
| `U-Boot 2017.09` | 0x96ea0 | 0 |
| `rockusb 0 ` | 0x9c071 | 0 |
| `WARNING: Unable to load the BCB` | 0x98afa | 0 |
| `bootonce-bootloader` | 0x98b1c | 0 |
| `Could not write to misc partition` | 0x98b30 | 0 |
| `boot-recovery` | 0x9ba9f | 0 |
| `recovery (misc)` | 0xa5920 | 1（但函数死者） |
| `androidboot.mode=charger` | 0xa162c | 1 |

**对照实验证明检测有效**：`filename: %s no found.` 的引用被正确解出：
```
0x801c  adrp x0, 0xae000
0x8020  add  x0, x0, #0x57c   → 0xae57c
```

### 重要副产品：Ghidra getReferencesTo 会漏检

手动扫描所有 ADD 指令，发现 8 处指向 `0x9ba00–0x9bc00` 的引用，
`getReferencesTo(字符串首地址)` 完全没报告。说明该方法对
"ADD 偏移落在字符串中部"的情形不可靠。

```
ADD->9baff from 0x10944
ADD->9ba52 from 0x10a64
ADD->9ba74 from 0x10bac
ADD->9ba9b from 0x10bd4   ← 紧邻 "boot-recovery"(0x9ba9f)
ADD->9bb47 from 0x2032c
ADD->9ba02 from 0x25388
ADD->9ba74 from 0x6b860
ADD->9bbee from 0x85008
```

### 已识别的函数

| 函数 | 作用 |
| :--- | :--- |
| `FUN_0001098c` @ 0x1098c | Android boot 命令行参数解析（`-b/-c/-d/-r/-t`） |
| `FUN_00039528` @ 0x39528 | 打印 `"recovery (misc)"`，**无调用者（死代码）** |
| `FUN_000751a8` @ 0x751a8 | LZ4 解压（`0x184d2204` 魔数），字符串作参数名，伪引用 |
| `FUN_000460f4` @ 0x460f4 | 函数体与字符串内容不匹配（Ghidra 识别偏差） |

`"recovery"` / `"misc"` / `"boot-recovery"` 均未找到有效调用者。

---

## 三、未完成的部分（如实记录）

**未能定位 boot mode 判定的实际主体逻辑。**

`boot_android`（U-Boot 的 `boot_android` 命令实现）应当包含读取 misc 并
比较 `boot-recovery` 的代码，但：

- 未找到读取 misc 分区的函数
- 未找到 `boot-recovery` 的比较逻辑
- `rockchip_get_boot_mode` 的 2 处引用都在无关函数中（参数缓冲区命名）

可能原因：
1. ATF 和 uboot 混在同一镜像，Ghidra 的段/函数边界识别存在偏差
2. 部分代码路径被编译优化删除
3. 该 uboot 确实不实现 misc → recovery 路径（与 B 项结论一致）

---

## 四、当前可信的恢复手段

| # | 手段 | 状态 | 依据 |
| :--- | :--- | :--- | :--- |
| 1 | **电源+音量+ → recovery** | ✅ **实测可用** | 2026-12-15 日志 |
| 2 | misc → boot-recovery | ❌ 不可靠 | 无代码证据，misc 未使用 |
| 3 | misc → bootonce-bootloader | ❌ 不可靠 | 同上 |
| 4 | rktest rockusb（uboot 命令行） | ⚠️ 存在但难进入 | bootdelay=0 |
| 5 | maskrom | ⚠️ 未知 | 按键组合未验证 |

**唯一实测有效的恢复通道是「电源+音量+」。**

注意：进入 recovery 后能看到其界面，但由于 `failed to read font: res=-1`，
屏幕显示可能异常（这与用户报告的"显示出错"一致）。

---

## 五、建议的后续方向

1. **给 uboot 划分正确的段后再分析**：把 ATF（0x800–0x8000）和 uboot 主体
   分开导入，可能显著改善函数识别质量。
2. **用 uv1 或 Ghidra 的 ARM64 专用加载器**导入 U-Boot（而非裸 BinaryLoader）。
3. **动态验证**：既然按键 recovery 可用，不必强求 BCB 路径。
4. **放弃全盘重写**：在 misc 路径未证实可用的前提下，刷写 uboot 风险过高。
