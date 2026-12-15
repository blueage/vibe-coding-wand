# -*- coding: utf-8 -*-
mem = currentProgram.getMemory()
rm = currentProgram.getReferenceManager()
listing = currentProgram.getListing()

def show(t):
    pat = t.encode('latin-1')
    a = mem.findBytes(currentProgram.getMinAddress(), pat, None, True, monitor)
    if a is None:
        print("NOT FOUND " + t); return
    print("\n### %s @ %s" % (t, a))
    it = rm.getReferencesTo(a)
    while it.hasNext():
        r = it.next()
        print("   from %s [%s]" % (r.getFromAddress(), r.getReferenceType()))
        # 打印该地址周围指令
        start = r.getFromAddress().subtract(8)
        for off in range(0, 24, 4):
            cu = listing.getCodeUnitAt(start.add(off))
            if cu is not None:
                print("      %s  %s" % (start.add(off), cu.toString()))

show("filename: %s no found.")
show("WARNING: Unable to load the BCB")
