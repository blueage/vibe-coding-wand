# -*- coding: utf-8 -*-
from ghidra.app.decompiler import DecompInterface, DecompileOptions
rm = currentProgram.getReferenceManager()
mem = currentProgram.getMemory()
ifc = DecompInterface(); ifc.setOptions(DecompileOptions()); ifc.openProgram(currentProgram)

a = mem.findBytes(currentProgram.getMinAddress(), b"rockchip_get_boot_mode", None, True, monitor)
print("string @ %s" % a)
it = rm.getReferencesTo(a)
users = []
while it.hasNext():
    r = it.next()
    f = getFunctionContaining(r.getFromAddress())
    print("  xref %s [%s] in %s" % (r.getFromAddress(), r.getReferenceType(), f.getName() if f else "?"))
    if f: users.append(f)

for f in users:
    print("\n===== %s @ %s (body %d)" % (f.getName(), f.getEntryPoint(), f.getBody().getNumAddresses()))
    r = ifc.decompileFunction(f, 60, monitor)
    if r.decompileCompleted():
        c = r.getDecompiledFunction().getC()
        print(c[:2500])
