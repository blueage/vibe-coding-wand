# RKFW / update.img 格式（权威定义 + 反汇编交叉验证）

分析日期：2026-12-15
验证方式：Ghidra 反汇编 `/usr/bin/rkupdate` ⟷ 对照 rkdeveloptool 公开头文件

**权威来源**：
- [rkdeveloptool/RKImage.h](https://github.com/asadm/rkdeveloptool/blob/main/RKImage.h)
- [rkdeveloptool/RKBoot.h](https://github.com/asadm/rkdeveloptool/blob/main/RKBoot.h)
- [rkdeveloptool/RKImage.cpp](https://github.com/asadm/rkdeveloptool/blob/main/RKImage.cpp)
- [rkusb RkFwHeader](https://docs.rs/rkusb/0.2.1/rkusb/image/struct.RkFwHeader.html)

**本机固件**：`U-Boot 2017.09`，Linux 4.4.189，RK3326

---

## 交叉验证结论

反汇编结果与权威定义**逐字段吻合**：

| 字段 | 权威偏移 | 反汇编证据 | 一致 |
| :--- | :--- | :--- | :--- |
| 头部大小 | 102 (0x66) | `fread(..., 1, 0x66, fp)` | ✅ |
| RKFW 魔数 | 0x00 = "RKFW" | `local_218 != 0x57464B52` | ✅ |
| BOOT 魔数 | 0x00 = "BOOT" | `*piVar3 != 0x544F4F42` | ✅ |
| dwVersion | 0x06 | `*(u32*)(piVar3+6)` | ✅ |
| dwMergeVersion | 0x0A | `*(u32*)(piVar3+10)` | ✅ |
| usSize | 0x04 | `(u16)piVar3[1]` | ✅ |
| **ucSignFlag** | **0x2B** | `*(char*)(piVar3+0x2b)=='S'` | ✅ |
| **ucRc4Flag** | **0x2C** | `(char)piVar3[0xb]` | ✅ |
| "HI" 标志 | reserved[14],[15] | `local_1e1=='H' && local_1e0=='I'` | ✅ |
| MD5 范围 | size-32 | `Md5Check(total - 32)` | ✅ |

---

## 一、STRUCT_RKIMAGE_HEAD（102 字节，`#pragma pack(1)`）

```c
typedef struct {
    UINT   uiTag;                     // 0x00  "RKFW" = 0x57464B52
    USHORT usSize;                    // 0x04  头部大小 = 0x66
    DWORD  dwVersion;                 // 0x06
    DWORD  dwMergeVersion;            // 0x0A
    STRUCT_RKTIME stReleaseTime;      // 0x0E  (7 字节)
    ENUM_RKDEVICE_TYPE emSupportChip; // 0x15
    DWORD  dwBootOffset;              // 0x19  BOOT 段偏移
    DWORD  dwBootSize;                // 0x1D  BOOT 段大小
    DWORD  dwFWOffset;                // 0x21  固件数据偏移
    DWORD  dwFWSize;                  // 0x25  固件数据大小
    BYTE   reserved[61];              // 0x29
} STRUCT_RKIMAGE_HEAD;                // = 102 字节
```

### reserved 关键位置（扩展字段）

| 绝对偏移 | 内容 |
| :--- | :--- |
| 0x29 | `reserved[0]` 起 |
| **0x2F** | `reserved[14]` = **'H'** |
| **0x30** | `reserved[15]` = **'I'** |
| **0x31** | `reserved[16..19]` = `fw_offset_hi` (u32, 小端) |

> `"HI"` 两个字节存在时，总大小用 64 位计算；否则用 32 位。

### STRUCT_RKTIME（7 字节）

```c
typedef struct {
    USHORT usYear;   // 2
    BYTE   ucMonth;  // 1
    BYTE   ucDay;    // 1
    BYTE   ucHour;   // 1
    BYTE   ucMinute; // 1
    BYTE   ucSecond; // 1
} STRUCT_RKTIME;
```

---

## 二、总大小计算

```cpp
if (imageHead.reserved[14] == 'H' && imageHead.reserved[15] == 'I') {
    ulFwSize  = *(DWORD*)(&imageHead.reserved[16]) << 32;
    ulFwSize += imageHead.dwFWOffset;
    ulFwSize += imageHead.dwFWSize;
} else {
    ulFwSize = imageHead.dwFWOffset + imageHead.dwFWSize;
}
nMd5DataSize = ulFwSize - 32;   // MD5 覆盖 [0, ulFwSize-32)
```

---

## 三、STRUCT_RKBOOT_HEAD（102 字节，BOOT 段头部）

```c
#define BOOT_RESERVED_SIZE 57
typedef struct {
    UINT   uiTag;                 // 0x00  "BOOT" = 0x544F4F42
    USHORT usSize;                // 0x04
    DWORD  dwVersion;             // 0x06
    DWORD  dwMergeVersion;        // 0x0A
    STRUCT_RKTIME stReleaseTime;  // 0x0E  (7 字节)
    ENUM_RKDEVICE_TYPE emSupportChip; // 0x15
    UCHAR  uc471EntryCount;       // 0x19
    DWORD  dw471EntryOffset;      // 0x1A
    UCHAR  uc471EntrySize;        // 0x1E
    UCHAR  uc472EntryCount;       // 0x1F
    DWORD  dw472EntryOffset;      // 0x20
    UCHAR  uc472EntrySize;        // 0x24
    UCHAR  ucLoaderEntryCount;    // 0x25
    DWORD  dwLoaderEntryOffset;   // 0x26
    UCHAR  ucLoaderEntrySize;     // 0x2A
    UCHAR  ucSignFlag;            // 0x2B  ★ 签名标志
    UCHAR  ucRc4Flag;             // 0x2C  ★ RC4 加密标志
    UCHAR  reserved[57];          // 0x2D
} STRUCT_RKBOOT_HEAD;             // = 102 字节
```

---

## 四、STRUCT_RKBOOT_ENTRY（57 字节，分区条目）

```c
typedef struct {
    UCHAR  ucSize;        // 0x00  条目大小 = 0x39 (57)
    ENUM_RKBOOTENTRY emType; // 0x01  条目类型
    WCHAR  szName[20];    // 0x05  UTF-16LE 名称（40 字节）
    DWORD  dwDataOffset;  // 0x2D  数据偏移（相对文件）
    DWORD  dwDataSize;    // 0x31  数据大小
    DWORD  dwDataDelay;   // 0x35  延迟
} STRUCT_RKBOOT_ENTRY;    // = 57 字节
```

### 条目类型（ENUM_RKBOOTENTRY）

| 类型 | 含义 |
| :--- | :--- |
| `ENTRY471` | RK471/28 系列通用条目 |
| `ENTRY472` | RK472/30 系列通用条目 |
| `ENTRYLOADER` | Loader（bootloader） |

本机 RK3326 属 PX30 系，应使用 `ENTRY471` 族。

---

## 五、文件整体布局

```
┌──────────────────────────────────┐ 0x00
│ RKFW 头 (102 字节)                │
├──────────────────────────────────┤ dwBootOffset
│ BOOT 段 (dwBootSize 字节)         │
│  ├─ RKBOOT 头 (102 字节)          │
│  ├─ 471 条目表 (N × 57 字节)      │
│  ├─ 472 条目表                    │
│  └─ Loader 条目表                 │
├──────────────────────────────────┤ dwFWOffset
│ 固件数据区                        │  ← 各分区镜像按条目顺序拼接
│  (dwFWSize 字节)                  │
├──────────────────────────────────┤ ulFwSize - 32
│ MD5 (32 字节)                     │
└──────────────────────────────────┘ ulFwSize
```

**关系**：`ulFwSize = dwFWOffset + dwFWSize`

---

## 六、安全机制

| 机制 | 存在 | 证据 |
| :--- | :--- | :--- |
| RKFW 魔数 | ✅ | 反汇编 |
| BOOT 魔数 | ✅ | 反汇编 |
| MD5 | ✅ | 末尾 32 字节 |
| CRC | ✅ | `CrcCheck happen error` |
| GPT 一致性 | ✅ | `compare gpt master failed` |
| **RSA 签名** | ❌ | **二进制未链接加密库** |
| `ucSignFlag` | 字段存在 | 但本机未启用（值应为 0） |
| `ucRc4Flag` | 字段存在 | 本机未启用 |

---

## 七、刷写链路（设备实测）

```
update.img 放到 /userdata/ 或 /sdcard/
        ↓
/usr/bin/update ota <path>
        ↓ 写 misc 分区（BCB）
boot-recovery --update_package=<path>
        ↓ reboot
uboot 读 misc → 启动 recovery
        ↓
recovery → /usr/bin/rkupdate → 写 eMMC
        ↓
屏幕显示"更新中请不要关机"（已实测见到）
```

**注意**：`/sdcard` = `/dev/mmcblk1p12`（eMMC 内部分区，非外部 SD 卡）

---

## 八、构造 update.img 的最小步骤

```python
1. 准备分区镜像（例如 userdata.img）
2. 构造 BOOT 段：
   - RKBOOT 头（魔数 "BOOT"，设置 uc471EntryCount=1）
   - 471 条目表（1 个 STRUCT_RKBOOT_ENTRY，szName 用 UTF-16LE）
3. 构造 RKFW 头：
   - 魔数 "RKFW"，usSize=0x66
   - dwBootOffset = 0x66（紧接头部）
   - dwBootSize = len(BOOT 段)
   - dwFWOffset = dwBootOffset + dwBootSize
   - dwFWSize = len(分区数据)
   - reserved[14]='H', reserved[15]='I'（可选，用于 >4GB）
4. 拼接：RKFW 头 + BOOT 段 + 分区数据
5. 计算 MD5 覆盖整个文件
6. 追加 32 字节 MD5
```

---

## 九、风险提示

- `ucLoaderEntryCount > 0` 时会写 bootloader → **写坏即变砖**
- recovery 也在 eMMC 上，bootloader 坏了进不去
- maskrom 进入方式**仍未验证**

**首次测试务必只包含 userdata 分区（ucLoaderEntryCount = 0）。**
