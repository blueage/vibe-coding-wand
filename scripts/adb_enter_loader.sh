#!/usr/bin/env bash
# 从开机 ADB 直接重启进入 Rockchip Loader (rockusb) 模式，无需按音量+。
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MODE="${1:-loader}"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

CC="${CROSS_CC:-aarch64-linux-gnu-gcc}"
RDT="${RKDEVELOPTOOL:-rkdeveloptool}"
"$CC" -static -Os -s -o "$TMP/rkloader" "$SCRIPT_DIR/rkloader.c"

adb wait-for-device
adb push "$TMP/rkloader" /data/local/tmp/rkloader >/dev/null
adb shell "chmod +x /data/local/tmp/rkloader && /data/local/tmp/rkloader $MODE" || true

echo "等待设备进入 Loader 模式..."
for _ in $(seq 1 20); do
  sleep 1
  if "$RDT" ld 2>/dev/null | grep -q Loader; then
    "$RDT" ld
    exit 0
  fi
done
echo "未检测到 Loader，请检查 USB 连接或使用 sudo rkdeveloptool ld" >&2
exit 1
