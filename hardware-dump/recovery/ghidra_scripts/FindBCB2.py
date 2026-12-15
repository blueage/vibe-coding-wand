# -*- coding: utf-8 -*-
# 查找 uboot 中引用 BCB 相关字符串的位置
targets = [
    "WARNING: Unable to load the BCB",
    "bootonce-bootloader",
    "Could not write to misc partition",
    "misc partition too small",
    "Could not read from misc partition",
    "boot-recovery",
    "reboot-bootloader",
]

mem = currentProgram.getMemory()
rm = currentProgram.getReferenceManager()

for t in targets:
    pat = t.encode('latin-1')
    found = mem.findBytes(currentProgram.getMinAddress(), pat, None, True, monitor)
    if found is None:
        print("NOT FOUND: " + t)
        continue
    print("\n=== %s @ %s ===" % (t, found))
    it = rm.getReferencesTo(found)
    any_ref = False
    while it.hasNext():
        r = it.next()
        any_ref = True
        frm = r.getFromAddress()
        fn = getFunctionContaining(frm)
        fnname = (fn.getName() + "@" + str(fn.getEntryPoint())) if fn else "?"
        print("   xref %s [%s] func=%s" % (frm, r.getReferenceType(), fnname))
    if not any_ref:
        print("   (no xrefs)")
