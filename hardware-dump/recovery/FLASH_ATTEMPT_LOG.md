# TR205 刷机实测记录

日期：2026-12-15
结论：**刷写通道完整存在，但 `rkupdate` 强制要求 bootloader 条目，因此未能完成刷写**

---

## 一、验证成功的部分

### 1. update 工具的触发链路（完全打通）

```
/usr/bin/update ota
  → find /userdata/update.img
  → 写 misc: boot-recovery --update_package=/userdata/update.img
  → reboot
  → uboot 读 misc
  → recovery 启动
  → Command: "recovery" "--update_package=/userdata/update.img"   ✅
  → >>>rkflash will update from /userdata/update.img              ✅
  → 调用 /usr/bin/rkupdate                                        ✅
```

**recovery 日志实测输出**：
```
I:Boot command: boot-recovery
I:Got arguments from boot message
Command: "recovery" "--update_package=/userdata/update.img"
>>>rkflash will update from /userdata/update.img
librkupdate_Start to upgrade firmware...
```

**结论：BCB（Bootloader Control Block）机制完全可用。**
之前用 Ghidra 静态分析得出"uboot 不读 misc"的结论是**错误的**，
因为读取 BCB 的代码在之前未扫到的区域。

### 2. 路径规则

| 路径 | 结果 |
| :--- | :--- |
| `/userdata/update.img` | ✅ 被正确识别 |
| `/sdcard/update.img` | ❌ recovery 报 `E:unknown volume for path [/sdcard/update.img]` |
| `/mnt/sdcard/update.img` | 未经 update 工具测试（它会改写路径） |

**原因**：recovery 的 fstab 挂载点是 `/mnt/sdcard`，`/sdcard` 是运行时的符号链接，
但 recovery 环境下该符号链接不存在。

### 3. 镜像格式完全掌握

通过反汇编 + 对照 rkdeveloptool 开源代码，完整还原：

- `STRUCT_RKIMAGE_HEAD`（102 字节，魔数 "RKFW"）
- `STRUCT_RKBOOT_HEAD`（102 字节，魔数 "BOOT"）
- `STRUCT_RKBOOT_ENTRY`（57 字节，szName 为 UTF-16LE）
- MD5 尾部（32 字节：16 字节 MD5 + 16 字节零）
- **RKBOOT CRC32**（BOOT 段末尾 4 字节）

生成脚本：`mk_update_img.py`

### 4. CRC32 算法（关键发现）

反汇编 `FUN_00402aa0`：

```c
uint crc32(byte *data, uint len, uint init) {
    uint crc = init;                    // 传 0
    for (i = 0; i < len; i++)
        crc = (crc << 8) ^ TABLE[((crc >> 24) ^ data[i]) & 0xFF];
    return crc;
}
```

- 大端（MSB-first）实现，**不是** zlib 的反射 CRC32
- 查表在二进制偏移 `0x252E8`（VA `0x4352E8`），256 项
- 覆盖范围：整个 BOOT 段（`dwBootSize` 字节），最后 4 字节存 CRC

### 5. 无签名校验

`rkupdate` 只链接 libc/pthread/uuid/stdc++/m/gcc，**无任何加密库**。
`ucSignFlag` / `ucRc4Flag` 字段存在但本机为 0。

---

## 二、两次失败的完整记录

### 尝试 1：路径错误

```
E:unknown volume for path [/sdcard/update.img]
mounted /sdcard/update.img failed.
```

原因：用了 `/sdcard` 而非 `/mnt/sdcard`。改用 `/userdata/update.img` 后解决。

### 尝试 2：CRC 缺失

```
>>>rkflash will update from /userdata/update.img
librkupdate_Start to upgrade firmware...
CRKBoot : CrcCheck happen error
CRKImage :Error! new CRKBoot fail!
```

原因：镜像缺少 BOOT 段末尾的 4 字节 CRC32。加入后解决。

### 尝试 3：缺少 loader 条目（最终卡点）

```
GetFlashInfo: FlashSize = 7456 MB              ← eMMC 读取成功
############### update boatloader start############
IDBlock Preparing...
ERROR:CalcIDBCount-->GetLoaderSize failed
ERROR:PrepareIDB-->CalcIDBCount failed
ERROR:do_rk_firmware_upgrade-->PrepareIDB failed!
librkupdate_Fail to upgrade firmware!
E:Error in /usr/bin/rkupdate (Status 1)
Installation aborted.
```

**根因**（反汇编 `FUN_00406888`）：

```c
strncpy(name, "FlashBoot", 10);
idx = FindEntry(boot, ENTRYLOADER /*=4*/, "FlashBoot");
if (idx == -1) return 0;    // ← 找不到即失败
```

**`rkupdate` 强制要求在 LOADER 条目表里存在名为 `FlashBoot` 的条目。**
没有它，整个流程在 IDBlock 准备阶段中止。

---

## 三、这意味着什么

`rkupdate` 的架构是"先重写 bootloader，再写分区"，因此：

1. **无法只刷单个分区**而不包含 loader
2. 任何刷写尝试都会写入 `IDBlock`（bootloader 区域）
3. **写 bootloader 失败 = 变砖**

### 恢复手段现状

| 手段 | 状态 |
| :--- | :--- |
| recovery（按键进入） | ✅ 能进，但只能从 SD 卡刷，本机无卡槽 |
| misc/BCB → recovery | ✅ 可用，但 recovery 自身也受限于上述 |
| rockusb (bootonce) | ⚠️ uboot 内有代码，但触发方式未验证 |
| maskrom | ❌ 按键组合未知，未验证 |

**没有任何可用的软件恢复手段。**

---

## 四、为什么停止

要继续必须构造含 `FlashBoot` 条目的镜像，loader 数据只能用备份的 `p01_uboot.img`（原厂 uboot）。

- 成功：重写一遍原厂 bootloader，无实质收益
- 失败：bootloader 损坏，无法启动，也无法进入 recovery（recovery 需要 uboot 引导）
- **且 maskrom 未验证 = 无退路**

收益（"证明能刷"）远小于风险（"变砖"）。

---

## 五、设备当前状态（已验证）

```
内核         : 4.4.189 正常运行
dicpen/weston: 运行中（883 / 786）
uboot        : 8192 sectors   正常
boot         : 65536 sectors  正常
recovery     : 65536 sectors  正常
rootfs       : 2097152 sectors 正常
oem          : 524288 sectors 正常
misc         : 全零（干净）
测试文件     : 已删除
```

**所有失败都发生在写分区之前，eMMC 未被修改。**

---

## 六、如果将来要继续

前置条件：
1. **先确认 maskrom 可达**（关机 + 按键组合 + USB，观察 VID 2207）
2. 准备好 `p01_uboot.img` 作为 FlashBoot 条目数据
3. 完整备份当前状态

只有在 1 成立后，才值得考虑 2、3。

---

## 七、文件清单

| 文件 | 说明 |
| :--- | :--- |
| `mk_update_img.py` | 镜像生成器（已含 CRC32，可直接用） |
| `RKFW_FORMAT.md` | 格式完整定义 |
| `UBOOT_ANALYSIS.md` | uboot 静态分析 |
| `RECOVERY_UPDATE_ANALYSIS.md` | recovery 更新机制分析 |
