#!/usr/bin/env bash
set -euo pipefail

SERIAL="${1:-}"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
ADB_BIN="$REPO_ROOT/tools/platform-tools/adb"

if [[ ! -x "$ADB_BIN" ]]; then
  ADB_BIN="$(command -v adb || echo /opt/homebrew/bin/adb)"
fi
if [[ ! -x "$ADB_BIN" ]]; then
  echo "[FAIL] adb not found. Run bash ./scripts/check_adb.sh first." >&2
  exit 1
fi

if [[ -z "$SERIAL" ]]; then
  SERIAL="$("$ADB_BIN" devices | awk '/\tdevice$/{print $1; exit}')"
fi
if [[ -z "$SERIAL" ]]; then
  echo "[FAIL] No online ADB device detected." >&2
  exit 2
fi

BAK_DIR="$REPO_ROOT/backups"
mkdir -p "$BAK_DIR"

# 分块大小：越小越省笔端内存。TR205 MemFree 仅约 6MB，4MB 已验证稳定。
CHUNK_MB="${CHUNK_MB:-4}"
CHUNK=$((CHUNK_MB * 1024 * 1024))

FAILED=0

# 跨平台取文件字节数（BSD stat 用 -f%z，GNU stat 用 -c%s）
file_size() {
  local f="$1" n
  n=$(stat -f%z "$f" 2>/dev/null) || n=""
  [[ "$n" =~ ^[0-9]+$ ]] || n=$(stat -c%s "$f" 2>/dev/null) || n=""
  [[ "$n" =~ ^[0-9]+$ ]] || n=$(wc -c < "$f" 2>/dev/null | tr -d ' ') || n=""
  [[ "$n" =~ ^[0-9]+$ ]] || n=0
  echo "$n"
}

echo "[backup] Pulling critical partitions & factory configs from $SERIAL -> $BAK_DIR ..."

"$ADB_BIN" -s "$SERIAL" shell "fdisk -l /dev/mmcblk1 2>/dev/null || cat /proc/partitions" | tr -d '\r' > "$BAK_DIR/partition_table.txt"

pull_part() {
  local name="$1"
  local dev="$2"
  local bs="${3:-}"
  local count="${4:-}"
  local remote_tmp="/tmp/$name"
  # TR205 的 /tmp 是 tmpfs 且空闲内存极少(约6MB)，整分区 dd 会触发 OOM 杀掉 adbd。
  # 因此统一按 CHUNK_MB 分块：dd 一块 -> pull -> 立即删除，峰值内存占用恒定。
  if [[ -n "$bs" && -n "$count" ]]; then
    if "$ADB_BIN" -s "$SERIAL" shell "dd if=$dev of=$remote_tmp bs=$bs count=$count 2>/dev/null" >/dev/null 2>&1; then
      pull_remote "$name" "$remote_tmp"
      return $?
    fi
    echo "  [FAIL] $dev dd 失败"
    "$ADB_BIN" -s "$SERIAL" shell "rm -f $remote_tmp" >/dev/null 2>&1 || true
    return 1
  fi
  if ! "$ADB_BIN" -s "$SERIAL" shell "[ -e $dev ] && echo yes" 2>/dev/null | tr -d '\r' | grep -qx yes; then
    echo "  [skip] $dev (不存在)"
    return 0
  fi
  local realdev sysname secs bytes total i blk
  realdev="$("$ADB_BIN" -s "$SERIAL" shell "readlink -f $dev" 2>/dev/null | tr -d '\r\n')"
  sysname="$(basename "${realdev:-}")"
  # 从 realdev 提取 mmcblkN，避免硬编码 mmcblk1（部分板子 eMMC 为 mmcblk0）
  blk="$(printf '%s' "${realdev:-}" | sed -n 's#.*/\(mmcblk[0-9]*\)\(p[0-9]*\)\{0,1\}$#\1#p')"
  [[ -n "$blk" ]] || blk="mmcblk1"
  secs=""
  if [[ -n "$sysname" ]]; then
    secs="$("$ADB_BIN" -s "$SERIAL" shell "cat /sys/block/$blk/$sysname/size 2>/dev/null" 2>/dev/null | tr -d '\r\n')"
  fi
  if ! [[ "$secs" =~ ^[0-9]+$ ]] || [[ "$secs" -le 0 ]]; then
    echo "  [FAIL] 无法读取 $dev 大小（readlink=$realdev），该分区未备份"
    return 1
  fi
  bytes=$((secs * 512))
  total=$(( (bytes + CHUNK - 1) / CHUNK ))
  echo "  [pull] $dev ($((bytes / 1024 / 1024)) MB, $total 块 x ${CHUNK_MB}MB)"
  : > "$BAK_DIR/$name.partial"
  i=0
  while [[ $i -lt $total ]]; do
    local ok=0 try got=0 want
    rm -rf "$BAK_DIR/$name.chunk"
    for try in 1 2 3; do
      if "$ADB_BIN" -s "$SERIAL" shell "dd if=$dev of=$remote_tmp bs=$CHUNK skip=$i count=1 2>/dev/null" >/dev/null 2>&1 \
         && "$ADB_BIN" -s "$SERIAL" pull "$remote_tmp" "$BAK_DIR/$name.chunk" >/dev/null 2>&1; then
        got=$(file_size "$BAK_DIR/$name.chunk")
        # 末块可短；非末块必须满 CHUNK，否则说明 dd 只写了部分数据，拼接后镜像会错位
        want=$CHUNK
        [[ $((i + 1)) -eq $total ]] && want=$((bytes - i * CHUNK))
        if [[ "$got" -eq "$want" ]]; then ok=1; break; fi
      fi
      sleep 2
      "$ADB_BIN" -s "$SERIAL" shell "rm -f $remote_tmp" >/dev/null 2>&1 || true
    done
    if [[ $ok -ne 1 ]]; then
      echo "  [FAIL] $dev 第 $i 块读取失败（期望 ${want:-?} 字节，实得 ${got} 字节）"
      rm -f "$BAK_DIR/$name.partial" "$BAK_DIR/$name.chunk"
      # 清理远端残留，否则 /tmp 已满会让后续块继续失败
      "$ADB_BIN" -s "$SERIAL" shell "rm -f $remote_tmp" >/dev/null 2>&1 || true
      return 1
    fi
    cat "$BAK_DIR/$name.chunk" >> "$BAK_DIR/$name.partial" || {
      rm -f "$BAK_DIR/$name.partial" "$BAK_DIR/$name.chunk"
      return 1
    }
    "$ADB_BIN" -s "$SERIAL" shell "rm -f $remote_tmp" >/dev/null 2>&1 || true
    i=$((i + 1))
  done
  rm -f "$BAK_DIR/$name.chunk"
  local final_size
  final_size=$(file_size "$BAK_DIR/$name.partial")
  if [[ "$final_size" -ne "$bytes" ]]; then
    echo "  [FAIL] $name 大小不符（期望 $bytes，实得 $final_size）"
    rm -f "$BAK_DIR/$name.partial"
    return 1
  fi
  mv "$BAK_DIR/$name.partial" "$BAK_DIR/$name"
  echo "  Saved $name ($((bytes / 1024 / 1024)) MB)"
}

pull_remote() {
  local name="$1" remote_tmp="$2"
  if "$ADB_BIN" -s "$SERIAL" shell "if [ -f $remote_tmp ]; then echo 1; else echo 0; fi" 2>/dev/null | tr -d '\r\n' | grep -qx 1; then
    "$ADB_BIN" -s "$SERIAL" pull "$remote_tmp" "$BAK_DIR/$name" >/dev/null 2>&1
    "$ADB_BIN" -s "$SERIAL" shell "rm -f $remote_tmp" >/dev/null 2>&1 || true
    if [[ -s "$BAK_DIR/$name" ]]; then
      echo "  Saved $name ($(($(file_size "$BAK_DIR/$name") / 1024)) KB)"
    else
      echo "  [FAIL] $name 拉取失败"
      return 1
    fi
  else
    echo "  [warn] $name 远端文件不存在"
    return 1
  fi
}

pull_part "mmcblk1_gpt_idbloader.img" "/dev/mmcblk1" "512" "16384" || FAILED=$((FAILED+1))
pull_part "p01_uboot.img" "/dev/block/by-name/uboot"    || FAILED=$((FAILED+1))
pull_part "p02_trust.img" "/dev/block/by-name/trust"    || FAILED=$((FAILED+1))
pull_part "p03_misc.img" "/dev/block/by-name/misc"      || FAILED=$((FAILED+1))
pull_part "p04_boot.img" "/dev/block/by-name/boot"      || FAILED=$((FAILED+1))
pull_part "p05_recovery.img" "/dev/block/by-name/recovery" || FAILED=$((FAILED+1))
pull_part "p06_backup.img" "/dev/block/by-name/backup"  || FAILED=$((FAILED+1))
pull_part "p07_oem.img" "/dev/block/by-name/oem"        || FAILED=$((FAILED+1))

# 归档：名称与内容遵循 docs/RESTORE_GUIDE.md 的清单。
# TR205 是 BusyBox 1.27.2：tar 不支持 -z，必须 tar -cf - | gzip。
# 注意：远端 shell 没有 pipefail，tar 失败时 gzip 仍返回 0 并产出"合法但空"的包，
# 因此打包后必须校验包内条目数，不能只看文件非空。
pack_remote() {
  local arc="$1"; shift
  local srcs="$*"
  local listing
  if ! "$ADB_BIN" -s "$SERIAL" shell "[ -e ${srcs%% *} ] && echo yes" 2>/dev/null | tr -d '\r' | grep -qx yes; then
    echo "  [skip] $srcs (不存在)"
    return 0
  fi
  # BusyBox 的 tar 不支持 -z，读取校验也要用 gzip -dc | tar -tf -
  listing="$("$ADB_BIN" -s "$SERIAL" shell "tar -cf - $srcs 2>/dev/null | gzip > /tmp/$arc; gzip -dc /tmp/$arc 2>/dev/null | tar -tf - 2>/dev/null | wc -l" 2>/dev/null | tr -d '\r\n')"
  if ! [[ "$listing" =~ ^[0-9]+$ ]] || [[ "$listing" -eq 0 ]]; then
    echo "  [FAIL] $srcs 打包失败（包内 0 条目）"
    "$ADB_BIN" -s "$SERIAL" shell "rm -f /tmp/$arc" >/dev/null 2>&1 || true
    FAILED=$((FAILED+1))
    return 1
  fi
  if "$ADB_BIN" -s "$SERIAL" pull "/tmp/$arc" "$BAK_DIR/$arc" >/dev/null 2>&1; then
    echo "  Saved $arc ($listing 项, $(($(file_size "$BAK_DIR/$arc") / 1024)) KB)"
  else
    echo "  [FAIL] $arc 拉取失败"
    FAILED=$((FAILED+1))
  fi
  "$ADB_BIN" -s "$SERIAL" shell "rm -f /tmp/$arc" >/dev/null 2>&1 || true
}

pack_remote "rootfs_etc.tar.gz"                  "/etc"
pack_remote "oem_scripts_and_sogou_etc.tar.gz"   "/oem/bin /oem/etc/sogou"
pack_remote "userdata_cfg_and_state.tar.gz"      "/userdata/cfg /userdata/system"

# 原厂启动脚本单独留一份（RESTORE_GUIDE 恢复必需项）
if "$ADB_BIN" -s "$SERIAL" pull /oem/bin/dicpen "$BAK_DIR/dicpen.factory.bin" >/dev/null 2>&1 \
   && [ -s "$BAK_DIR/dicpen.factory.bin" ]; then
  echo "  Saved dicpen.factory.bin"
else
  rm -f "$BAK_DIR/dicpen.factory.bin"
  echo "  [warn] dicpen.factory.bin 拉取失败（可能已被替换为非原厂版本）"
  FAILED=$((FAILED+1))
fi

(
  cd "$BAK_DIR"
  rm -f SHA256SUMS.txt
  for f in *; do
    [[ "$f" == "SHA256SUMS.txt" || "$f" == *.partial || "$f" == *.chunk ]] && continue
    [[ -f "$f" ]] || continue
    if command -v shasum >/dev/null 2>&1; then
      shasum -a 256 "$f"
    else
      sha256sum "$f"
    fi
  done > SHA256SUMS.txt
)

echo "[backup] Checksums written to backups/SHA256SUMS.txt"

# 逐项核对 RESTORE_GUIDE 要求的备份清单
if [ -f "$REPO_ROOT/docs/RESTORE_GUIDE.md" ]; then
  MISSING=""
  for req in mmcblk1_gpt_idbloader.img p01_uboot.img p02_trust.img p03_misc.img \
             p04_boot.img p05_recovery.img p06_backup.img p07_oem.img \
             rootfs_etc.tar.gz oem_scripts_and_sogou_etc.tar.gz \
             userdata_cfg_and_state.tar.gz dicpen.factory.bin; do
    [ -s "$BAK_DIR/$req" ] || MISSING="$MISSING $req"
  done
  if [ -n "$MISSING" ]; then
    echo "[backup][WARN] 以下 RESTORE_GUIDE 必需项缺失:$MISSING"
  else
    echo "[backup] 全部必需项已就位。"
  fi
fi

if [ "$FAILED" -gt 0 ]; then
  echo "[backup][FAIL] 有 $FAILED 项未能备份，请勿在备份完整前刷写设备。"
  exit 1
fi

echo "[backup] Done! Backup complete, no failures."
