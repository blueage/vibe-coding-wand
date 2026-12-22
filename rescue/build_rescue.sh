#!/usr/bin/env bash
# Build TR205 custom rescue recovery image from stock backups/adb_full/p05_recovery.img
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
STOCK="$REPO_ROOT/backups/adb_full/p05_recovery.img"
OUT="${1:-$REPO_ROOT/backups/tr205_rescue_v3.img}"
CC="${CROSS_CC:-aarch64-linux-gnu-gcc}"

[ -f "$STOCK" ] || { echo "missing $STOCK" >&2; exit 1; }
[ -f "$SCRIPT_DIR/menu_font.h" ] || python3 "$SCRIPT_DIR/gen_font.py"

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/rd"

python3 - "$STOCK" "$WORK" <<'PY'
import struct, sys
img, out = sys.argv[1], sys.argv[2]
d = open(img, 'rb').read()
assert d[:8] == b'ANDROID!'
ks, _, rs, _, ss, _, _, page, hv, _ = struct.unpack('<10I', d[8:48])
assert page == 2048 and hv == 0
off = page
k = d[off:off+ks]; off += (ks + page - 1) // page * page
r = d[off:off+rs]; off += (rs + page - 1) // page * page
s = d[off:off+ss]
open(f'{out}/kernel', 'wb').write(k)
open(f'{out}/ramdisk.gz', 'wb').write(r)
open(f'{out}/second', 'wb').write(s)
print(f'extracted kernel={ks} ramdisk={rs} second={ss}')
PY

# Replace recovery boot logos (logo.bmp / logo_kernel.bmp) inside RSCE second segment
python3 - "$WORK/second" "$SCRIPT_DIR/recovery_logo.bmp" <<'PY'
import struct, sys
second_path, logo_path = sys.argv[1], sys.argv[2]
second = bytearray(open(second_path, 'rb').read())
logo = open(logo_path, 'rb').read()
assert len(logo) == 163894 and logo[:2] == b'BM'
replaced = []
for off in range(0x200, min(len(second), 0x1000), 0x200):
    blk = second[off:off+0x200]
    if blk[:4] != b'ENTR':
        continue
    name = blk[:256].split(b'\0', 1)[0]
    if name in (b'ENTRlogo.bmp', b'ENTRlogo_kernel.bmp'):
        sector = struct.unpack('<I', blk[0x104:0x108])[0]
        size = struct.unpack('<I', blk[0x108:0x10c])[0]
        assert size == len(logo), (name, hex(size))
        pos = sector * 512
        assert pos + size <= len(second), (name, hex(pos))
        second[pos:pos+size] = logo
        replaced.append(name.decode())
assert sorted(replaced) == ['ENTRlogo.bmp', 'ENTRlogo_kernel.bmp'], replaced
open(second_path, 'wb').write(second)
print('patched recovery logos:', ', '.join(replaced))
PY

# Build arm64 static menu binary
"$CC" -static -Os -s -I"$SCRIPT_DIR" -o "$WORK/tr205-rescue-menu" "$SCRIPT_DIR/menu.c"

# Unpack stock recovery ramdisk
gzip -dc "$WORK/ramdisk.gz" > "$WORK/stock.cpio"
( cd "$WORK/rd" && cpio -idmu < "$WORK/stock.cpio" 2>/dev/null || true )
rm -f "$WORK/stock.cpio"

# Customize
printf 'usb_adb_en\n' > "$WORK/rd/etc/init.d/.usb_config"
install -m 0755 "$SCRIPT_DIR/recovery-init.sh" "$WORK/rd/usr/bin/recovery"
install -m 0755 "$WORK/tr205-rescue-menu" "$WORK/rd/usr/bin/tr205-rescue-menu"
echo "TR205 rescue recovery v3" > "$WORK/rd/etc/tr205_rescue_version"
install -m 0644 "$SCRIPT_DIR/recovery_logo.bmp" "$WORK/rd/etc/tr205_rescue_logo.bmp"

( cd "$WORK/rd" && find . -print0 | cpio --null -o -H newc --owner=0:0 2>/dev/null | gzip -9 -n > "$WORK/rescue.ramdisk.gz" )

mkbootimg --kernel "$WORK/kernel" --ramdisk "$WORK/rescue.ramdisk.gz" --second "$WORK/second" \
  --base 0x10000000 --kernel_offset 0x8000 --ramdisk_offset 0x1000000 \
  --second_offset 0xf00000 --tags_offset 0x100 --pagesize 2048 \
  --header_version 0 -o "$WORK/rescue.img"

python3 - "$WORK/rescue.img" "$OUT" <<'PY'
import struct, sys
src, dst = sys.argv[1], sys.argv[2]
d = open(src, 'rb').read()
vals = struct.unpack('<10I', d[8:48])
end = 2048 + ((vals[0]+2047)//2048*2048) + ((vals[2]+2047)//2048*2048) + ((vals[4]+2047)//2048*2048)
data = d[:end] + b'\0' * (33554432 - end)
open(dst, 'wb').write(data)
print(f'built {dst}: {len(data)} bytes')
PY

sha256sum "$OUT"
