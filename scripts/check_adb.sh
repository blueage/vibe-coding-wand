#!/usr/bin/env bash
set -euo pipefail

SERIAL="${1:-}"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
TOOLS_DIR="$REPO_ROOT/tools"
ADB_BIN="$TOOLS_DIR/platform-tools/adb"

find_adb() {
  if [[ -x "$ADB_BIN" ]]; then
    echo "$ADB_BIN"
    return 0
  fi
  if command -v adb >/dev/null 2>&1; then
    command -v adb
    return 0
  fi
  for cand in /opt/homebrew/bin/adb /usr/local/bin/adb; do
    if [[ -x "$cand" ]]; then
      echo "$cand"
      return 0
    fi
  done
  return 1
}

if ! RESOLVED_ADB="$(find_adb)"; then
  OS_NAME="$(uname -s)"
  if [[ "$OS_NAME" == "Darwin" ]]; then
    echo "[check_adb] Local adb not found. Downloading official Google Android platform-tools for macOS..." >&2
    mkdir -p "$TOOLS_DIR"
    ZIP_PATH="$TOOLS_DIR/platform-tools-latest-darwin.zip"
    curl -fL "https://dl.google.com/android/repository/platform-tools-latest-darwin.zip" -o "$ZIP_PATH"
    unzip -q -o "$ZIP_PATH" -d "$TOOLS_DIR"
    rm -f "$ZIP_PATH"
    chmod +x "$ADB_BIN"
    RESOLVED_ADB="$ADB_BIN"
  else
    echo "[FAIL] adb not found. Please install android-tools-adb / android-platform-tools." >&2
    exit 1
  fi
fi

echo "[check_adb] Using ADB: $RESOLVED_ADB"
"$RESOLVED_ADB" start-server >/dev/null 2>&1 || true

DEV_LINES="$("$RESOLVED_ADB" devices -l)"
printf '%s\n' "$DEV_LINES"

ONLINE_SERIALS=()
while IFS= read -r line; do
  if [[ "$line" =~ ^([^[:space:]]+)[[:space:]]+device([[:space:]]|$) ]]; then
    ONLINE_SERIALS+=("${BASH_REMATCH[1]}")
  fi
done <<< "$DEV_LINES"

if [[ ${#ONLINE_SERIALS[@]} -eq 0 ]]; then
  echo "[FAIL] No authorized TR205 device found via ADB." >&2
  if [[ "$(uname -s)" == "Darwin" ]] && command -v ioreg >/dev/null 2>&1; then
    USB_DUMP="$(ioreg -p IOUSB -l 2>/dev/null || true)"
    if grep -qiE "0x2207|8711" <<< "$USB_DUMP"; then
      echo "[HINT] Detected Rockchip USB device (VID_2207)." >&2
      echo "       If still in MTP mode (PID 0x0001), on the pen: 设置 -> 关于本机 -> 连续点击「序列号」 -> 输入密码 741258963 -> 开启 ADB (PID 0x0011)." >&2
    fi
  fi
  echo "See docs/ADB_UNLOCK_GUIDE.md for full instructions." >&2
  exit 2
fi

if [[ -z "$SERIAL" ]]; then
  SERIAL="${ONLINE_SERIALS[0]}"
fi

echo "[check_adb] Probing device $SERIAL ..."
ARCH="$("$RESOLVED_ADB" -s "$SERIAL" shell "uname -m" | tr -d '\r\n')"
KERNEL="$("$RESOLVED_ADB" -s "$SERIAL" shell "uname -r" | tr -d '\r\n')"
MODEL="$("$RESOLVED_ADB" -s "$SERIAL" shell "grep -m1 'model' /proc/device-tree/model 2>/dev/null | tr -d '\\0\\r\\n' || true" | tr -d '\r\n')"

OK_BOOL="false"
if [[ "$ARCH" == "aarch64" ]]; then
  OK_BOOL="true"
fi

cat <<EOF
{
  "ok": $OK_BOOL,
  "adb_exe": "$RESOLVED_ADB",
  "serial": "$SERIAL",
  "arch": "$ARCH",
  "kernel": "$KERNEL",
  "model": "$MODEL"
}
EOF

if [[ "$OK_BOOL" != "true" ]]; then
  echo "[WARN] Expected aarch64 TR205 device, got arch=$ARCH" >&2
  exit 3
fi