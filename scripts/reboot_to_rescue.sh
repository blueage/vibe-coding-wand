#!/usr/bin/env bash
# 从正常系统通过 misc/BCB 重启进入自定义 Rescue Recovery。
# 注意：Rockchip BCB 位于 misc 分区偏移 0x4000（16384 字节），共 2048 字节。
set -euo pipefail
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

python3 - "$TMP/bcb.bin" <<'PY'
import sys
b = bytearray(2048)
b[0:13] = b"boot-recovery"
b[0x40:0x49] = b"recovery\n"
open(sys.argv[1], "wb").write(b)
PY

adb wait-for-device
adb push "$TMP/bcb.bin" /data/local/tmp/bcb.bin >/dev/null
adb shell 'dd if=/data/local/tmp/bcb.bin of=/dev/block/by-name/misc bs=2048 seek=8 conv=notrunc 2>/dev/null; sync; rm -f /data/local/tmp/bcb.bin; reboot'
echo "已写入 BCB 并重启，等待设备进入 Rescue (VID 2207:0006)..."
for _ in $(seq 1 40); do
    sleep 1
    if timeout 3 adb shell 'cat /etc/tr205_rescue_version 2>/dev/null' 2>/dev/null | grep -q 'TR205 rescue'; then
        echo "Rescue 已就绪：$(adb shell cat /etc/tr205_rescue_version | tr -d '\r')"
        exit 0
    fi
done
echo "超时：未检测到 Rescue ADB（检查 USB 连接或恢复原厂 recovery）" >&2
exit 1
