# TR205 自定义 Rescue Recovery

基于原厂 `p05_recovery.img` 改造的救援系统，不改 kernel/uboot/boot 分区，只替换 `recovery` 分区（32MB，随时可从备份刷回）。

## 功能与已验证项

- 通过 `misc` 分区 BCB 触发启动（进入后自动清除 BCB，下次重启回到正常系统）
- ADB root shell 可用（USB ID `2207:0006`，原厂 recovery 无法 ADB）
- **屏幕菜单 + 实体按键交互**（170×320 framebuffer 直接绘制）：
  - 菜单项：`恢复预存系统` / `重启系统` / `关机`
  - 按键：音量+ = 上移，音量- = 下移，电源键 = 确认
  - 恢复操作带二次确认弹窗（默认选中「取消」）
  - 恢复过程显示进度条、百分比与 MB 进度，完成后提示按电源键重启
- **预存系统镜像**：`/mnt/sdcard/tr205/rootfs_good.img.gz`（p12 分区内，gzip 压缩后约 **183 MB**，解压后 1GB；当前系统 rootfs 快照）
  - 恢复时通过 `/bin/gzip -dc` 流式解压并写入 `/dev/mmcblk1p8`（rootfs），会先卸载 `/mnt/rootfs`
  - 校验 gzip 头、gzip 尾部未压缩大小必须等于分区大小（1GB）、ext4 magic 正确、gzip 退出码与 CRC
  - 也兼容未压缩的 `rootfs_good.img`（存在 `.img.gz` 时优先使用 `.img.gz`）
  - 实测完整恢复耗时约 100 秒，恢复后重启正常进入系统
  - 相比 1GB 原始镜像节省 841MB，p12 分区剩余约 2.7GB
- **自定义 recovery 开机封面**：
  - 替换 recovery 镜像 second RSCE 中的 `logo.bmp` / `logo_kernel.bmp`（170×320 top-down 24-bit BMP，163894 字节）
  - 菜单程序启动时还会把同一封面（`/etc/tr205_rescue_logo.bmp`）直接画到 framebuffer 并停留 2 秒再进入菜单，保证冷启动按键进 recovery 时也能看到封面
  - 生成资产：`rescue/recovery_logo.bmp`（预览 `rescue/recovery_logo.png`）
- 自动挂载 eMMC 分区：
  - `/mnt/sdcard` = p12，`/userdata` = p10，`/aidata` = p9，`/oem` = p7，`/mnt/rootfs` = p8（只读）
- 支持启动钩子脚本：`/mnt/sdcard/rescue.sh`
  - 输出写到 `/mnt/sdcard/rescue.out`，退出码写到 `/mnt/sdcard/rescue.rc`
- 日志：`/tmp/rescue.log`（启动时同时复制到 `/mnt/sdcard/rescue_boot.log`）

## 关键事实

### BCB 偏移

`/usr/bin/update` 反汇编确认，Rockchip BCB 结构位于 `misc` 分区 **偏移 `0x4000`（16384 字节）**，共 2048 字节，不是分区开头：

```
offset 0x00: "boot-recovery"
offset 0x40: "recovery\n" (+ 可选参数)
```

写入方式：`dd ... bs=2048 seek=8 conv=notrunc`（8 × 2048 = 16384）。
Rescue 启动时会清零这块区域，避免循环进入 recovery。

### 镜像结构

- 内核：沿用原厂 recovery 的 LZ4 压缩 kernel
- second：沿用原厂 RSCE 资源段，其中 `logo.bmp`/`logo_kernel.bmp` 条目数据已替换为新封面
  - `ENTRlogo.bmp`：sector `0xbb`，size `0x28036`
  - `ENTRlogo_kernel.bmp`：sector `0x1fc`，size `0x28036`
- ramdisk：原厂 recovery ramdisk（Buildroot + glibc + BusyBox）修改：
  - `/etc/init.d/.usb_config` 加入 `usb_adb_en`（启用 USB ADB gadget）
  - `/usr/bin/recovery` 替换为救援脚本 `rescue/recovery-init.sh`
  - 新增 `/usr/bin/tr205-rescue-menu`（`rescue/menu.c` 编译的 aarch64 静态程序）

打包参数（与原厂完全一致）：

```bash
mkbootimg \
  --kernel p05_kernel --ramdisk rescue.ramdisk.gz --second p05_second \
  --base 0x10000000 --kernel_offset 0x8000 --ramdisk_offset 0x1000000 \
  --second_offset 0xf00000 --tags_offset 0x100 --pagesize 2048 \
  --header_version 0 --os_version 0 -o tr205_rescue_v3.img
# 补齐到 33554432 字节（32MB）
```

完整构建：`./rescue/build_rescue.sh`（自动提取原厂 p05、编译菜单、替换封面、打包并补齐到 32MB）。

## 使用

进入 Rescue：

```bash
./scripts/reboot_to_rescue.sh
```

刷写自定义 recovery（Loader 模式）：

```bash
./scripts/adb_enter_loader.sh
sudo rkdeveloptool wlx recovery backups/tr205_rescue_v3.img
sudo rkdeveloptool rd
```

退出 Rescue：在菜单选择「重启系统」，或 `adb reboot`（BCB 已清空，会回到正常系统）。

恢复原厂 recovery：

```bash
./scripts/adb_enter_loader.sh
sudo rkdeveloptool wlx recovery backups/adb_full/p05_recovery.img
sudo rkdeveloptool rd
```

恢复原厂 misc：

```bash
adb push backups/loader_dump/p03_misc.img /data/local/tmp/p03_misc.img
adb shell 'dd if=/data/local/tmp/p03_misc.img of=/dev/block/by-name/misc bs=4096 count=1024; sync; rm -f /data/local/tmp/p03_misc.img'
```

## 更新预存系统镜像

在 Rescue（或正常情况下先保证 rootfs 干净卸载/同步）从 p08 快照并压缩到 p12：

```sh
dd if=/dev/mmcblk1p8 bs=4M 2>/dev/null | gzip -1 > /mnt/sdcard/tr205/rootfs_good.img.gz
sync
```

> 设备上 busybox gzip 压缩约需 8 分钟（1GB → 约 183MB），建议放到后台执行；
> 压缩完成后删除旧的未压缩 `rootfs_good.img` 即可释放空间。

## 钩子示例

在正常系统下（`/mnt/sdcard` 即 p12 分区）：

```sh
cat > /tmp/rescue.sh <<'EOS'
#!/bin/sh
echo "hook ran at $(date)"
cat /mnt/rootfs/etc/version
EOS
adb push /tmp/rescue.sh /mnt/sdcard/rescue.sh
adb shell 'chmod 755 /mnt/sdcard/rescue.sh'
./scripts/reboot_to_rescue.sh
adb shell cat /mnt/sdcard/rescue.out
adb shell 'rm -f /mnt/sdcard/rescue.sh /mnt/sdcard/rescue.out /mnt/sdcard/rescue.rc'
```

## 当前镜像

`backups/tr205_rescue_v3.img`（SHA256 `6373c43f4201658ad0e83c752c6b461d5627206f2a448a6226431719137b63ec`），已刷入设备 `recovery` 分区；原厂 `p05_recovery.img` 与 `misc` 备份完好。

已实测：Rescue 通过 BCB 启动、ADB 可用、菜单显示与按键切换正常、封面替换正确、钩子执行并返回 rc=0、从压缩镜像 `rootfs_good.img.gz` 完整恢复 rootfs 并重启进入正常系统、BCB 自动清除、原厂 misc 可恢复。