#!/bin/sh
# TR205 custom rescue recovery v3 (runs as child of BusyBox init)
PATH=/sbin:/bin:/usr/sbin:/usr/bin
LOG=/tmp/rescue.log
exec >"$LOG" 2>&1
echo "=== TR205 rescue recovery v3 $(date) ==="
echo "cmdline: $(cat /proc/cmdline)"

# Clear Rockchip BCB at misc offset 0x4000 (2048 bytes) so next reboot returns to normal system.
dd if=/dev/zero of=/dev/mmcblk1p3 bs=2048 seek=8 count=1 conv=notrunc 2>/dev/null || true
sync

# Mount eMMC partitions: sdcard=p12 rw, userdata=p10 rw, aidata=p9 rw, oem=p7 rw, rootfs=p8 ro
for spec in "12 /mnt/sdcard rw" "10 /userdata rw" "9 /aidata rw" "7 /oem rw" "8 /mnt/rootfs ro"; do
    set -- $spec
    part="$1"; mp="$2"; mode="$3"
    mkdir -p "$mp"
    if [ -b "/dev/mmcblk1p${part}" ]; then
        opts="$mode,noatime"
        if ! mount -t ext4 -o "$opts" "/dev/mmcblk1p${part}" "$mp" 2>/dev/null; then
            mount -t ext2 -o "$opts" "/dev/mmcblk1p${part}" "$mp" 2>/dev/null || echo "mount p${part} -> $mp failed"
        fi
    fi
done

echo "mounted: $(mount | tr '\n' ' ')"
sync
cp "$LOG" /mnt/sdcard/rescue_boot.log 2>/dev/null || true

# Optional hook script on the internal "sdcard" partition
HOOK=/mnt/sdcard/rescue.sh
if [ -f "$HOOK" ]; then
    echo "=== running hook $HOOK ==="
    sh "$HOOK" > /mnt/sdcard/rescue.out 2>&1
    echo $? > /mnt/sdcard/rescue.rc
    sync
    echo "hook rc=$(cat /mnt/sdcard/rescue.rc 2>/dev/null)"
    cp "$LOG" /mnt/sdcard/rescue_boot.log 2>/dev/null || true
fi

# Wake backlight and unblank framebuffer
[ -w /sys/class/backlight/backlight/bl_power ] && echo 0 > /sys/class/backlight/backlight/bl_power 2>/dev/null || true
[ -w /sys/class/backlight/backlight/brightness ] && echo 200 > /sys/class/backlight/backlight/brightness 2>/dev/null || true
[ -w /sys/class/graphics/fb0/blank ] && echo 0 > /sys/class/graphics/fb0/blank 2>/dev/null || true

echo "READY $(date)" > /mnt/sdcard/rescue_ready 2>/dev/null || true
echo "TR205 RESCUE v3 READY - ADB shell available; menu on screen" > /dev/console
sync

# Run interactive menu, restart if it ever exits
while :; do
    /usr/bin/tr205-rescue-menu
    sleep 1
done
