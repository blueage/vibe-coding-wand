# recovery 的 update 触发条件分析

分析日期：2026-12-15
对象：`recovery.bin`（从 `p05_recovery.img` 提取，82KB，aarch64，stripped）
工具：Ghidra 11.3.2 headless
方法：定位引用 update 相关字符串的代码，逐条反汇编追踪

---

## 结论：recovery 只能从 SD 卡刷写，而本机没有 SD 卡

`recovery` 的刷写入口唯一指向 `/mnt/sdcard/sdupdate.img`。

```
用户没有 SD 卡槽 → /dev/mmcblk0 不存在 → /mnt/sdcard 不可用
                → sdupdate.img 永远不存在 → 刷写路径不可达
```

---

## 代码证据

### 关键函数（0x4038f4 起）

```asm
4038f4  add   x19, x29, #0x90          ; 栈上 64 字节缓冲区
4038f8  adrp  x1, 0x40f000
4038fc  add   x1, x1, #0x7e1           ; → 0x40f7e1 = "/mnt/sdcard"
403904  mov   x2, #0x40
403908  stp   xzr, xzr, [x29, #0x90]   ; 缓冲区清零
...
403918  bl    0x4070bc                 ; strncpy(buf, "/mnt/sdcard", 0x40)
40391c  adrp  x1, 0x40f000
403920  add   x1, x1, #0x7ed           ; → 0x40f7ed = "/sdupdate.img"
40392c  bl    0x407104                 ; strcat(buf, "/sdupdate.img")
403930  mov   x20, dst                 ; x20 = "/mnt/sdcard/sdupdate.img"
...
403974  bl    0x402f70                 ; access(x20, F_OK)
403978  cbz   w0, 0x4040ec             ; 不存在 → 跳过刷写
```

拼出的路径就是 **`/mnt/sdcard/sdupdate.img`**。

### 刷写执行路径（0x403dbc 起）

```asm
403dbc  mov   x0, x20                  ; 路径
403dc0  bl    0x405a64                 ; 文件存在检查（重试 5 次）
403dc4  cbz   w0, 0x403df4             ; 存在 → 进入刷写
   ...  5 次重试，每次间隔打印 "mounted %s failed."
403df4  mov   x1, x20
403df8  add   x0, #0x9fc               ; ">>>rkflash will update from %s\n"
403e08  add   x0, #0xa1c               ; "/usr/bin/rkupdate"
403e10  bl    0x407560                 ; 执行 rkupdate <path>
403e14  mov   w19, w0
403e18  cbnz  w0, 0x403de4             ; 失败 → "update images failed!"
```

刷写通过调用 **`/usr/bin/rkupdate`** 完成，传入镜像路径。

### 相关字符串全表

| 地址 | 内容 |
| :--- | :--- |
| 0x40f7e1 | `/mnt/sdcard` |
| 0x40f7ed | `/sdupdate.img` |
| 0x40f9fc | `>>>rkflash will update from %s\n` |
| 0x40fa1c | `/usr/bin/rkupdate` |
| 0x40f95c | `/userdata/update_rst.txt` |
| 0x40fad1 | `>>>sdboot update will update from %s` |
| 0x40fbdb | `Please remove SD CARD!!!, wait for reboot.` |
| 0x40fa68 | `update images failed!` |
| 0x40fad1 | `/sdupdate.img`（另一处） |
| — | `/package.zip`（另一条路径，未见可达调用） |

### recovery UI 菜单项

```
reboot system now
apply update from sdcard          ← 唯一的 update 入口，指向 SD 卡
wipe data/factory reset
```

---

## 为什么这条路走不通

| 条件 | 实际 |
| :--- | :--- |
| 需要 `/mnt/sdcard` | fstab 中 `/dev/block/by-name/sdcard` → **这是 eMMC 内部分区，不是可移动卡** |
| 需要 `/dev/mmcblk0` | **不存在**（设备树 `dwmmc@ff370000` status="disabled"） |
| 需要插一张 SD 卡 | **笔上没有卡槽** |

注意 fstab 的陷阱：

```
14 /dev/block/by-name/sdcard /mnt/sdcard ext2 defaults 0 2
```

这里的 `sdcard` 是 eMMC 的 **p12 分区**（2987MB，用户存储），
**不是外部 SD 卡**。它本身就在 eMMC 上，无法用于"恢复系统"。

---

## 对整体结论的影响

此前记录的恢复通道，现在可以给出最终定论：

| # | 手段 | 结论 |
| :--- | :--- | :--- |
| 1 | 电源+音量+ → recovery | ✅ 能进，但**只能看，不能刷**（无 SD 卡） |
| 2 | misc → boot-recovery (BCB) | ❌ 无代码证据 |
| 3 | misc → bootonce-bootloader | ❌ 无代码证据 |
| 4 | rktest rockusb | ⚠️ uboot 内部存在，bootdelay=0 难进 |
| 5 | maskrom | ⚠️ 未知 |

**没有任何一条可用的"软件刷写"通道。**

---

## 唯一的理论可能性（未验证，不建议）

`/userdata` 是 recovery 可以挂载的分区之一（fstab 第 13 项）。
如果 recovery 内部代码除了 `/mnt/sdcard/sdupdate.img` 之外，
还能从 `/userdata` 读镜像，那就有救。

但当前分析显示：
- 唯一拼出的 update 路径是 `/mnt/sdcard/sdupdate.img`
- `/userdata/update_rst.txt` 只是**记录结果**的文件（`open(O_WRONLY|O_CREAT|O_TRUNC)`），不是输入
- `update_package` 字符串存在，但未找到把它接到 `/userdata` 的代码

要真正确认，需要更完整的函数级分析（当前二进制 stripped，
且部分函数未被 Ghidra 正确识别）。**投入产出比很低。**

---

## 建议

**不要尝试刷写 uboot 或内核。**

刷坏之后的恢复概率接近零：
- recovery 进得去但刷不了
- maskrom 进不去
- 结果就是变砖

当前状态（原厂系统完好 + VibeWand 可用 + 完整备份）是最优解。
