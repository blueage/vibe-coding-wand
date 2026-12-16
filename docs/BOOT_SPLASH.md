# TR205 开机画面替换说明

TR205 启动过程中会先后显示两层画面，需要分别替换：

1. **U-Boot / 内核启动 logo**：在 `boot` 分区资源中（`p04_boot.img` 内的 `logo.bmp` / `logo_kernel.bmp`）。
2. **Weston 背景 splash**：rootfs 中 Weston 启动后的背景图（`/opt/factorytest/logo.png`）。

> 替换前请先备份原厂 `p04_boot.img` 与 `p08_rootfs.img`，并确认已能在 Loader 模式下进入 `rkdeveloptool`。

---

## 一、Layer 2：boot 分区启动 logo（`logo.bmp` / `logo_kernel.bmp`）

### 资源位置（本机原厂 `p04_boot.img`）

`p04_boot.img` 为标准 Android bootimg，内嵌 RSCE resource 表：

- RSCE 资源区偏移：`0xEE2000`
- 资源条目表偏移：`0x200 * (idx + 1)`
- 条目 7：`logo.bmp`，sector offset `0x356`，size `0x28036`（163894 字节），在 `p04_boot.img` 中绝对偏移 `0xF4CC00`
- 条目 8：`logo_kernel.bmp`，sector offset `0x497`，size `0x28036`，绝对偏移 `0xF74E00`

> 不同固件版本的偏移可能不同，修改前请解析 bootimg/RSCE 表确认条目偏移和大小。

### BMP 规格

- 分辨率：`170 × 320`（竖屏）
- 像素格式：24-bit BMP
- 方向：top-down（高度为负，`170 × -320`）
- 文件头：直接沿用原厂 BMP 的 54 字节头，仅替换像素数据，确保大小保持 `163894` 字节

### 替换与刷写

1. 生成 170×320 的竖屏图片，转为 top-down 24-bit BMP；
2. 用新像素数据覆盖备份 `p04_boot.img` 中两个 logo 条目的数据区，保持原文件大小不变；
3. 进入 Loader 模式刷写 `boot` 分区：

```bash
rkdeveloptool ld
rkdeveloptool wlx boot p04_boot_new.img
rkdeveloptool rd
```

4. 校验：可对比两个 logo 区段的 SHA256 一致，并重启确认开机过程显示正常。

> 裁图时注意清理原图边缘的杂色/灰边，否则会在屏幕上出现 1px 灰边。

---

## 二、Layer 1：Weston 背景 splash

开机完成进入 Weston 后，背景由 `/etc/xdg/weston/weston.ini` 指定：

```ini
[shell]
background-image=/opt/factorytest/logo.png
background-type=tile
```

- 逻辑画布为 `320 × 170`（横向），屏幕物理方向为 `170 × 320`（Weston 配置了 `transform=270`）。
- 因此 `/opt/factorytest/logo.png` 需要是 **`320 × 170`**，并且由竖屏 `170 × 320` 设计图旋转得到：

```bash
# 将竖屏 170x320 图片旋转为 320x170（CCW 90°，ImageMagick -rotate 90）
magick input_170x320.png -rotate 90 logo_320x170.png
```

### 写入 rootfs 镜像

直接修改 rootfs 镜像（`p08_rootfs.img` 或自制的 rootfs 镜像）：

```bash
debugfs -w rootfs.img
  rm /opt/factorytest/logo.png
  write logo_320x170.png /opt/factorytest/logo.png
  cat /etc/xdg/weston/weston.ini      # 确认 background-image=/opt/factorytest/logo.png
  quit
```

也可以先开机通过 ADB 测试（rootfs 可写）：

```bash
adb push logo_320x170.png /opt/factorytest/logo.png
adb shell 'killall weston 2>/dev/null; sync'   # 或直接重启验证
```

最后刷写 rootfs：

```bash
rkdeveloptool wlx rootfs rootfs_new.img
```

---

## 三、验证清单

- [ ] 断电重启后，U-Boot/内核阶段无 1px 边缘杂色，显示比例正确
- [ ] 进入 Weston 后背景图为正确的竖屏方向，未被拉伸/裁切
- [ ] 工厂自检 UI（如已部署）正常覆盖显示
- [ ] 保留原厂 `p04_boot.img` / `p08_rootfs.img` 备份，可随时通过 Loader 刷回