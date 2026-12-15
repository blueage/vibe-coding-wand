# -*- coding: utf-8 -*-
# 对照实验：找一个必然被引用的字符串（如打印格式串），验证 xref 检测是否有效
import re
mem = currentProgram.getMemory()
rm = currentProgram.getReferenceManager()

tests = [
    "filename: %s no found.",
    "Enter rockusb",
    "U-Boot 2017.09",
    "rockusb 0 ",
    "Hit any key to stop autoboot",
    "%s: Could not find misc partition",
]
for t in tests:
    pat = t.encode('latin-1')
    found = mem.findBytes(currentProgram.getMinAddress(), pat, None, True, monitor)
    if found is None:
        print("NOT FOUND: " + t); continue
    n = 0
    it = rm.getReferencesTo(found)
    while it.hasNext():
        it.next(); n += 1
    print("%-40s @ %s  xrefs=%d" % (t, found, n))
