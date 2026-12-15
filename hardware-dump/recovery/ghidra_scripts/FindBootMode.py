# -*- coding: utf-8 -*-
# 查找 boot mode 相关字符串及其引用
mem = currentProgram.getMemory()
rm = currentProgram.getReferenceManager()
listing = currentProgram.getListing()

tests = [
    "boot mode: recovery",
    "boot mode:",
    "entering recovery mode",
    "Boot from Recovery partition",
    "recovery (key)",
    "recovery (misc)",
    "recovery (cmd)",
    "androidboot.mode=charger",
    "Enter U-Boot charging mode",
    "rockchip_get_boot_mode",
    "recovery_key",
]

for t in tests:
    pat = t.encode('latin-1')
    a = mem.findBytes(currentProgram.getMinAddress(), pat, None, True, monitor)
    if a is None:
        print("%-34s NOT FOUND" % t); continue
    n = 0
    refs = []
    it = rm.getReferencesTo(a)
    while it.hasNext():
        r = it.next(); n += 1
        f = getFunctionContaining(r.getFromAddress())
        refs.append("%s(%s)" % (r.getFromAddress(), f.getName() if f else "?"))
    print("%-34s @ %s  xrefs=%d  %s" % (t, a, n, " ".join(refs[:4])))
