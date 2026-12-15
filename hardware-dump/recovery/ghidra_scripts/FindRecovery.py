# -*- coding: utf-8 -*-
from ghidra.app.decompiler import DecompInterface, DecompileOptions
rm = currentProgram.getReferenceManager()
mem = currentProgram.getMemory()
ifc = DecompInterface(); ifc.setOptions(DecompileOptions()); ifc.openProgram(currentProgram)

# 找 "recovery" 分区名 和 "misc" 分区名的引用
for t in ["recovery", "misc", "boot-recovery"]:
    a = mem.findBytes(currentProgram.getMinAddress(), t.encode(), None, True, monitor)
    while a is not None:
        it = rm.getReferencesTo(a)
        found = []
        while it.hasNext():
            r = it.next()
            f = getFunctionContaining(r.getFromAddress())
            found.append((r.getFromAddress(), f.getName() if f else "?"))
        if found:
            print('"%s" @ %s -> %s' % (t, a, found[:3]))
        a = mem.findBytes(a.add(1), t.encode(), None, True, monitor)
