"""
在 p01_uboot.img 中定位引用指定字符串的代码。

ATF 在 0x800，uboot 在其后。字符串集中在 0x96e00+ 的 rodata。
只需扫描代码段，把 ADRP+ADD/ADRP+LDR 解析成目标地址，与字符串偏移比对。

不依赖精确加载基址：对每个 ADRP 用"页面基址 + 低 12 位"得到**镜像内绝对偏移**，
只要 ADRP 的 page 与 ADD 的 imm 拼出的地址落在镜像内，就认为命。
"""
import os, struct, sys
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_LITTLE_ENDIAN

IMG = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
    os.path.dirname(__file__), '..', '..', 'backups', 'p01_uboot.img')

data = open(IMG, 'rb').read()
SIZE = 0x100000
blk = data[:SIZE]

md = Cs(CS_ARCH_ARM64, CS_MODE_LITTLE_ENDIAN)
md.detail = True
md.skipdata = True   # 遇到数据区不停，继续线性解码

# 代码区间：跳过 LOADER 头和 ATF 头部，扫描到 rodata 前
CODE_START = 0x1000
CODE_END = 0x96000

TARGETS = {
    'bootonce-bootloader': blk.find(b'bootonce-bootloader'),
    'boot-recovery': blk.find(b'boot-recovery'),
    'WARNING: Unable to load the BCB.': blk.find(b'WARNING: Unable to load the BCB.'),
    'Could not write to misc partition': blk.find(b'Could not write to misc partition'),
    'Could not read from misc partition': blk.find(b'Could not read from misc partition'),
    'misc partition too small.': blk.find(b'misc partition too small.'),
}


def reg_name(op):
    return op.reg


def main():
    code = blk[CODE_START:CODE_END]
    insns = list(md.disasm(code, CODE_START))
    print(f"反汇编得到 {len(insns)} 条指令 ({CODE_START:#x}..{CODE_END:#x})", file=sys.stderr)

    # 建立 ADRP 目标表: (地址) -> page_base
    adrp = {}
    for ins in insns:
        if ins.mnemonic == 'adrp':
            try:
                dst = ins.operands[0].reg
                imm = ins.operands[1].imm
                adrp[ins.address] = (dst, imm)
            except Exception:
                pass
    print(f"ADRP 指令 {len(adrp)} 条", file=sys.stderr)

    refs = {}
    for idx, ins in enumerate(insns):
        if ins.mnemonic != 'add' or len(ins.operands) != 3:
            continue
        src, dst, imm_op = ins.operands
        if imm_op.type != 2:  # ARM64_OP_IMM
            continue
        # 向前找最近的 adrp 写同一寄存器
        for back in range(idx - 1, max(idx - 8, -1), -1):
            a = insns[back]
            if a.address not in adrp:
                continue
            reg, page = adrp[a.address]
            if reg != src.reg:
                continue
            target = page + imm_op.imm
            if 0 <= target < SIZE:
                refs.setdefault(target, []).append((a.address, ins.address))
            break

    print(f"\n共解析出 {len(refs)} 个字符串引用目标\n", file=sys.stderr)

    for name, off in TARGETS.items():
        if off < 0:
            print(f"[未找到字符串] {name}")
            continue
        hits = refs.get(off, [])
        print(f"{name}")
        print(f"    字符串偏移 0x{off:x}，引用 {len(hits)} 处")
        for adrp_a, add_a in hits[:8]:
            print(f"        adrp@0x{adrp_a:x}  add@0x{add_a:x}")
        print()


if __name__ == '__main__':
    main()
