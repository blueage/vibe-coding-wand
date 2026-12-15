#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
RKFW / update.img 生成器（用于 TR205 / RK3326）

格式依据：
  - rkdeveloptool/RKImage.h  (STRUCT_RKIMAGE_HEAD)
  - rkdeveloptool/RKBoot.h   (STRUCT_RKBOOT_HEAD, STRUCT_RKBOOT_ENTRY)
  - rkdeveloptool/DefineHeader.h (ENUM_RKBOOTENTRY)
与目标机 /usr/bin/rkupdate 的反汇编结果交叉验证一致。

用法：
  python3 mk_update_img.py -o update.img -e userdata=userdata.img
  python3 mk_update_img.py -o update.img -e boot=boot.img -e userdata=userdata.img

安全提示：
  * 默认只支持 471 条目（ENTRY471），不写 loader。
  * 绝不要在此脚本中加入 ENTRYLOADER，除非你已确认 maskrom 可用。
"""

import argparse
import hashlib
import os
import struct
import sys
import time

RKFW_MAGIC = 0x57464B52      # "RKFW"
RKBOOT_MAGIC = 0x544F4F42    # "BOOT"

HEADER_SIZE = 0x66           # 102 字节，RKFW 头与 RKBOOT 头相同
ENTRY471 = 1
ENTRY472 = 2
ENTRYLOADER = 4

# RK3326 属 PX30/RK32 系
RK32_DEVICE = 0x80
RK_OS = 0


# ---- Rockchip RKBOOT CRC32 ----------------------------------------------
# 从 /usr/bin/rkupdate (VA 0x4352E8) 提取的真实查表。
# 算法（反汇编 FUN_00402AA0 还原）：crc = 0;
#   for b in data: crc = (crc << 8) ^ TABLE[((crc >> 24) ^ b) & 0xFF]
# 这是大端(MSB-first) CRC-32，与 zlib.crc32 不同。
RK_CRC_TABLE = [
    0x00000000, 0x04C10DB7, 0x09821B6E, 0x0D4316D9,
    0x130436DC, 0x17C53B6B, 0x1A862DB2, 0x1E472005,
    0x26086DB8, 0x22C9600F, 0x2F8A76D6, 0x2B4B7B61,
    0x350C5B64, 0x31CD56D3, 0x3C8E400A, 0x384F4DBD,
    0x4C10DB70, 0x48D1D6C7, 0x4592C01E, 0x4153CDA9,
    0x5F14EDAC, 0x5BD5E01B, 0x5696F6C2, 0x5257FB75,
    0x6A18B6C8, 0x6ED9BB7F, 0x639AADA6, 0x675BA011,
    0x791C8014, 0x7DDD8DA3, 0x709E9B7A, 0x745F96CD,
    0x9821B6E0, 0x9CE0BB57, 0x91A3AD8E, 0x9562A039,
    0x8B25803C, 0x8FE48D8B, 0x82A79B52, 0x866696E5,
    0xBE29DB58, 0xBAE8D6EF, 0xB7ABC036, 0xB36ACD81,
    0xAD2DED84, 0xA9ECE033, 0xA4AFF6EA, 0xA06EFB5D,
    0xD4316D90, 0xD0F06027, 0xDDB376FE, 0xD9727B49,
    0xC7355B4C, 0xC3F456FB, 0xCEB74022, 0xCA764D95,
    0xF2390028, 0xF6F80D9F, 0xFBBB1B46, 0xFF7A16F1,
    0xE13D36F4, 0xE5FC3B43, 0xE8BF2D9A, 0xEC7E202D,
    0x34826077, 0x30436DC0, 0x3D007B19, 0x39C176AE,
    0x278656AB, 0x23475B1C, 0x2E044DC5, 0x2AC54072,
    0x128A0DCF, 0x164B0078, 0x1B0816A1, 0x1FC91B16,
    0x018E3B13, 0x054F36A4, 0x080C207D, 0x0CCD2DCA,
    0x7892BB07, 0x7C53B6B0, 0x7110A069, 0x75D1ADDE,
    0x6B968DDB, 0x6F57806C, 0x621496B5, 0x66D59B02,
    0x5E9AD6BF, 0x5A5BDB08, 0x5718CDD1, 0x53D9C066,
    0x4D9EE063, 0x495FEDD4, 0x441CFB0D, 0x40DDF6BA,
    0xACA3D697, 0xA862DB20, 0xA521CDF9, 0xA1E0C04E,
    0xBFA7E04B, 0xBB66EDFC, 0xB625FB25, 0xB2E4F692,
    0x8AABBB2F, 0x8E6AB698, 0x8329A041, 0x87E8ADF6,
    0x99AF8DF3, 0x9D6E8044, 0x902D969D, 0x94EC9B2A,
    0xE0B30DE7, 0xE4720050, 0xE9311689, 0xEDF01B3E,
    0xF3B73B3B, 0xF776368C, 0xFA352055, 0xFEF42DE2,
    0xC6BB605F, 0xC27A6DE8, 0xCF397B31, 0xCBF87686,
    0xD5BF5683, 0xD17E5B34, 0xDC3D4DED, 0xD8FC405A,
    0x6904C0EE, 0x6DC5CD59, 0x6086DB80, 0x6447D637,
    0x7A00F632, 0x7EC1FB85, 0x7382ED5C, 0x7743E0EB,
    0x4F0CAD56, 0x4BCDA0E1, 0x468EB638, 0x424FBB8F,
    0x5C089B8A, 0x58C9963D, 0x558A80E4, 0x514B8D53,
    0x25141B9E, 0x21D51629, 0x2C9600F0, 0x28570D47,
    0x36102D42, 0x32D120F5, 0x3F92362C, 0x3B533B9B,
    0x031C7626, 0x07DD7B91, 0x0A9E6D48, 0x0E5F60FF,
    0x101840FA, 0x14D94D4D, 0x199A5B94, 0x1D5B5623,
    0xF125760E, 0xF5E47BB9, 0xF8A76D60, 0xFC6660D7,
    0xE22140D2, 0xE6E04D65, 0xEBA35BBC, 0xEF62560B,
    0xD72D1BB6, 0xD3EC1601, 0xDEAF00D8, 0xDA6E0D6F,
    0xC4292D6A, 0xC0E820DD, 0xCDAB3604, 0xC96A3BB3,
    0xBD35AD7E, 0xB9F4A0C9, 0xB4B7B610, 0xB076BBA7,
    0xAE319BA2, 0xAAF09615, 0xA7B380CC, 0xA3728D7B,
    0x9B3DC0C6, 0x9FFCCD71, 0x92BFDBA8, 0x967ED61F,
    0x8839F61A, 0x8CF8FBAD, 0x81BBED74, 0x857AE0C3,
    0x5D86A099, 0x5947AD2E, 0x5404BBF7, 0x50C5B640,
    0x4E829645, 0x4A439BF2, 0x47008D2B, 0x43C1809C,
    0x7B8ECD21, 0x7F4FC096, 0x720CD64F, 0x76CDDBF8,
    0x688AFBFD, 0x6C4BF64A, 0x6108E093, 0x65C9ED24,
    0x11967BE9, 0x1557765E, 0x18146087, 0x1CD56D30,
    0x02924D35, 0x06534082, 0x0B10565B, 0x0FD15BEC,
    0x379E1651, 0x335F1BE6, 0x3E1C0D3F, 0x3ADD0088,
    0x249A208D, 0x205B2D3A, 0x2D183BE3, 0x29D93654,
    0xC5A71679, 0xC1661BCE, 0xCC250D17, 0xC8E400A0,
    0xD6A320A5, 0xD2622D12, 0xDF213BCB, 0xDBE0367C,
    0xE3AF7BC1, 0xE76E7676, 0xEA2D60AF, 0xEEEC6D18,
    0xF0AB4D1D, 0xF46A40AA, 0xF9295673, 0xFDE85BC4,
    0x89B7CD09, 0x8D76C0BE, 0x8035D667, 0x84F4DBD0,
    0x9AB3FBD5, 0x9E72F662, 0x9331E0BB, 0x97F0ED0C,
    0xAFBFA0B1, 0xAB7EAD06, 0xA63DBBDF, 0xA2FCB668,
    0xBCBB966D, 0xB87A9BDA, 0xB5398D03, 0xB1F880B4,
]


def rk_crc32(data, init=0):
    crc = init
    tbl = RK_CRC_TABLE
    for b in bytearray(data):
        crc = ((crc << 8) & 0xFFFFFFFF) ^ tbl[((crc >> 24) ^ b) & 0xFF]
    return crc


def align(n, a):
    return (n + a - 1) & ~(a - 1)


def now_time():
    t = time.localtime()
    return struct.pack('<HBBBBB', t.tm_year, t.tm_mon, t.tm_mday,
                       t.tm_hour, t.tm_min, t.tm_sec)


def build_rktime():
    return now_time()  # 7 字节


def build_rkfw_header(boot_offset, boot_size, fw_offset, fw_size, version=1):
    """
    STRUCT_RKIMAGE_HEAD, #pragma pack(1), 共 102 字节
      0x00 UINT   uiTag
      0x04 USHORT usSize
      0x06 DWORD  dwVersion
      0x0A DWORD  dwMergeVersion
      0x0E T(7)   stReleaseTime
      0x15 UINT   emSupportChip
      0x19 DWORD  dwBootOffset
      0x1D DWORD  dwBootSize
      0x21 DWORD  dwFWOffset
      0x25 DWORD  dwFWSize
      0x29 BYTE[61] reserved
    """
    h = struct.pack(
        '<IHII',          # uiTag, usSize, dwVersion, dwMergeVersion
        RKFW_MAGIC, HEADER_SIZE, version, version,
    )
    h += build_rktime()               # 0x0E..0x14 (7 bytes)
    h += struct.pack('<I', RK32_DEVICE)   # 0x15 emSupportChip
    h += struct.pack('<II', boot_offset, boot_size)   # 0x19, 0x1D
    h += struct.pack('<II', fw_offset, fw_size)       # 0x21, 0x25
    reserved = bytearray(61)          # 0x29..0x65
    # reserved[14]=='H' (0x2F), reserved[15]=='I' (0x30) 表示 64 位扩展
    # 小于 4GB 的镜像不需要设置；若需要：
    #   reserved[14] = ord('H'); reserved[15] = ord('I')
    #   struct.pack_into('<I', reserved, 16, fw_offset_hi)
    h += bytes(reserved)

    assert len(h) == HEADER_SIZE, "RKFW header size %d != 102" % len(h)
    return h


def build_rkboot_header(entries, version=1):
    """
    STRUCT_RKBOOT_HEAD, 102 字节
      0x00 UINT   uiTag
      0x04 USHORT usSize
      0x06 DWORD  dwVersion
      0x0A DWORD  dwMergeVersion
      0x0E T(7)   stReleaseTime
      0x15 UINT   emSupportChip
      0x19 UCHAR  uc471EntryCount
      0x1A DWORD  dw471EntryOffset
      0x1E UCHAR  uc471EntrySize
      0x1F UCHAR  uc472EntryCount
      0x20 DWORD  dw472EntryOffset
      0x24 UCHAR  uc472EntrySize
      0x25 UCHAR  ucLoaderEntryCount
      0x26 DWORD  dwLoaderEntryOffset
      0x2A UCHAR  ucLoaderEntrySize
      0x2B UCHAR  ucSignFlag
      0x2C UCHAR  ucRc4Flag
      0x2D BYTE[57] reserved
    """
    entry_size = 57            # sizeof(STRUCT_RKBOOT_ENTRY)
    n = len(entries)
    entry_table_off = HEADER_SIZE   # 条目表紧接头部

    h = struct.pack('<IHII', RKBOOT_MAGIC, HEADER_SIZE, version, version)
    h += build_rktime()
    h += struct.pack('<I', RK32_DEVICE)
    # 471 条目
    h += struct.pack('<BIB', n, entry_table_off, entry_size)
    # 472 条目（不用）
    h += struct.pack('<BIB', 0, 0, 0)
    # loader 条目（禁用！）
    h += struct.pack('<BIB', 0, 0, 0)
    # ucSignFlag / ucRc4Flag
    h += struct.pack('<BB', 0, 0)
    h += bytes(57)
    assert len(h) == HEADER_SIZE, "RKBOOT header size %d != 102" % len(h)
    return h


def build_entry(name, data_offset, data_size):
    """
    STRUCT_RKBOOT_ENTRY, 57 字节
      0x00 UCHAR  ucSize
      0x01 UINT   emType
      0x05 WCHAR  szName[20]   (UTF-16LE, 40 字节)
      0x2D DWORD  dwDataOffset
      0x31 DWORD  dwDataSize
      0x35 DWORD  dwDataDelay
    """
    b = struct.pack('<BI', 57, ENTRY471)
    nm = name.encode('utf-16-le')
    if len(nm) > 40:
        raise ValueError("分区名过长: %r" % name)
    b += nm + b'\x00' * (40 - len(nm))
    b += struct.pack('<III', data_offset, data_size, 0)
    assert len(b) == 57, "entry size %d != 57" % len(b)
    return b


def build_update_img(entries, out_path):
    """
    entries: [(name, data_bytes), ...]
    """
    # 1) 计算固件数据区布局
    #    BOOT 段 = RKBOOT 头(102) + 条目表(N*57) + CRC(4)
    fw_offset = HEADER_SIZE + HEADER_SIZE + len(entries) * 57 + 4
    # 每个分区的数据偏移（顺序排列，8 字节对齐）
    layout = []
    cursor = fw_offset
    for name, data in entries:
        layout.append((name, data, cursor))
        cursor = align(cursor + len(data), 8)
    fw_size = cursor - fw_offset

    boot_offset = HEADER_SIZE
    # BOOT 段 = RKBOOT 头 + 条目表 + 4 字节 CRC（CRC 覆盖整个段除末尾 4 字节）
    boot_size = HEADER_SIZE + len(entries) * 57 + 4

    # 镜像总长度 = dwFWOffset + dwFWSize（与 CRKImage 的算法一致）
    # MD5 覆盖 [0, total-32)，最后 32 字节是 MD5
    total = fw_offset + fw_size

    # 2) 构建头部
    rkfw = build_rkfw_header(boot_offset, boot_size, fw_offset, fw_size,
                             version=1)
    rkboot = build_rkboot_header([(n, c) for n, _, c in layout])
    body = b''
    for name, data, off in layout:
        body += build_entry(name, off, len(data))
    # 数据区（按 cursor 对齐填充）
    data_area = bytearray(fw_size)
    for name, data, off in layout:
        start = off - fw_offset
        data_area[start:start + len(data)] = data

    boot_blob = rkboot + body
    crc = rk_crc32(boot_blob, 0)
    boot_blob += struct.pack('<I', crc)
    assert len(boot_blob) == boot_size, "boot_size %d != %d" % (len(boot_blob), boot_size)

    img = rkfw + boot_blob + bytes(data_area)

    # 3) 尾部 32 字节 MD5 区（见 CRKImage: fseeko64(fp,-0x20,2); fread(...,0x20,...)）
    #    前 16 字节 = MD5(覆盖 [0, total))，后 16 字节填 0
    assert len(img) == total, "body length %d != total %d" % (len(img), total)
    md5 = hashlib.md5(img).digest()
    img += md5 + b'\x00' * 16

    with open(out_path, 'wb') as f:
        f.write(img)

    return {
        'path': out_path,
        'size': len(img),
        'boot_offset': boot_offset,
        'boot_size': boot_size,
        'fw_offset': fw_offset,
        'fw_size': fw_size,
        'md5': md5.hex(),
        'entries': [(n, len(d), o) for n, d, o in layout],
    }


def verify_image(path):
    """重新解析生成的文件，验证结构可被正确读回"""
    with open(path, 'rb') as f:
        data = f.read()

    ok = True
    # RKFW
    tag, us_size, ver, merge = struct.unpack_from('<IHII', data, 0)
    if tag != RKFW_MAGIC:
        print("  [FAIL] RKFW 魔数错误")
        return False
    if us_size != HEADER_SIZE:
        print("  [FAIL] usSize=%d 应为 102" % us_size)
        ok = False
    chip, = struct.unpack_from('<I', data, 0x15)
    boot_off, boot_size, fw_off, fw_size = struct.unpack_from('<IIII', data, 0x19)
    total = fw_off + fw_size

    # 尾部 32 字节: 前 16 = MD5([0,total)), 后 16 = 0
    body = data[:total]
    tail = data[total:total + 32]
    calc = hashlib.md5(body).digest()
    if calc != tail[:16]:
        print("  [FAIL] MD5 不匹配")
        ok = False
    if tail[16:] != b'\x00' * 16:
        print("  [WARN] MD5 填充区非零")
    if len(data) != total + 32:
        print("  [FAIL] 文件长度 %d != total+32 %d" % (len(data), total + 32))
        ok = False

    # RKBOOT
    btag, bsize = struct.unpack_from('<IH', data, boot_off)
    if btag != RKBOOT_MAGIC:
        print("  [FAIL] BOOT 魔数错误 @0x%x" % boot_off)
        ok = False
    n471, e471_off, e471_sz = struct.unpack_from('<BIB', data, boot_off + 0x19)
    n472, _, _ = struct.unpack_from('<BIB', data, boot_off + 0x1F)
    nldr, _, _ = struct.unpack_from('<BIB', data, boot_off + 0x25)
    sign, rc4 = struct.unpack_from('<BB', data, boot_off + 0x2B)

    print("  条目数: 471=%d 472=%d loader=%d" % (n471, n472, nldr))
    print("  ucSignFlag=%d ucRc4Flag=%d" % (sign, rc4))
    if nldr != 0:
        print("  [WARN] 包含 loader 条目，刷写会写 bootloader！")

    # 验证 BOOT 段 CRC
    blob = data[boot_off:boot_off + boot_size]
    calc_crc = rk_crc32(blob[:-4], 0)
    stored_crc = struct.unpack('<I', blob[-4:])[0]
    if calc_crc != stored_crc:
        print("  [FAIL] RKBOOT CRC 不匹配 (calc=0x%08x stored=0x%08x)"
              % (calc_crc, stored_crc))
        ok = False
    else:
        print("  RKBOOT CRC OK (0x%08x)" % stored_crc)

    # 解析每个条目
    for i in range(n471):
        base = boot_off + e471_off + i * e471_sz
        esz, etype = struct.unpack_from('<BI', data, base)
        raw_name = data[base + 0x05: base + 0x05 + 40]
        name = raw_name.decode('utf-16-le').rstrip('\x00')
        doff, dsize, ddelay = struct.unpack_from('<III', data, base + 0x2D)
        print("   - [%d] %-16s type=%d off=0x%x size=%d delay=%d"
              % (i, name, etype, doff, dsize, ddelay))
        if doff + dsize > total:
            print("     [FAIL] 数据越界")
            ok = False

    return ok


def main():
    ap = argparse.ArgumentParser(description='生成 RKFW update.img')
    ap.add_argument('-o', '--output', required=True, help='输出 update.img')
    ap.add_argument('-e', '--entry', action='append', default=[],
                    metavar='NAME=FILE',
                    help='分区条目，可多次指定，如 -e userdata=userdata.img')
    ap.add_argument('--verify', action='store_true', default=True,
                    help='生成后自检（默认开启）')
    args = ap.parse_args()

    if not args.entry:
        ap.error('至少需要一个 -e NAME=FILE')

    entries = []
    for spec in args.entry:
        if '=' not in spec:
            ap.error('条目格式应为 NAME=FILE: %r' % spec)
        name, path = spec.split('=', 1)
        if not os.path.isfile(path):
            ap.error('文件不存在: %s' % path)
        with open(path, 'rb') as f:
            data = f.read()
        entries.append((name, data))
        print("读取 %-16s %-40s %d 字节" % (name, path, len(data)))

    info = build_update_img(entries, args.output)

    print("\n生成完成: %s" % info['path'])
    print("  总大小     : %d 字节 (%.2f MB)" % (info['size'], info['size'] / 1048576))
    print("  BOOT 段    : off=0x%x size=%d" % (info['boot_offset'], info['boot_size']))
    print("  固件数据区 : off=0x%x size=%d" % (info['fw_offset'], info['fw_size']))
    print("  MD5        : %s" % info['md5'])

    if args.verify:
        print("\n=== 自检 ===")
        if verify_image(args.output):
            print("\n  结构校验通过")
            return 0
        else:
            print("\n  结构校验失败")
            return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
