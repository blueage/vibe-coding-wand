# -*- coding: utf-8 -*-
rm = currentProgram.getReferenceManager()
addr = currentProgram.getAddressFactory().getDefaultAddressSpace().getAddress(0x39528)
print("=== callers of FUN_00039528 (recovery misc setter) ===")
it = rm.getReferencesTo(addr)
n = 0
while it.hasNext():
    r = it.next()
    f = getFunctionContaining(r.getFromAddress())
    print("  %s [%s] in %s" % (r.getFromAddress(), r.getReferenceType(), f.getName() if f else "?"))
    n += 1
print("total", n)
