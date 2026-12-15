# -*- coding: utf-8 -*-
from ghidra.app.decompiler import DecompInterface, DecompileOptions
rm = currentProgram.getReferenceManager()
mem = currentProgram.getMemory()
ifc = DecompInterface(); ifc.setOptions(DecompileOptions()); ifc.openProgram(currentProgram)

# BCB 结构特征：命令字符串比较。找 "boot-recovery" 所在的整个字符串池
a = mem.findBytes(currentProgram.getMinAddress(), b"boot-recovery", None, True, monitor)
print("boot-recovery @ %s" % a)
# 打印周围字符串，看是否有 BCB 常量
d = bytearray(200)
mem.getBytes(a.subtract(0x40), d)
print("context:", bytes(d).replace(b"\x00", b"|")[:200])
