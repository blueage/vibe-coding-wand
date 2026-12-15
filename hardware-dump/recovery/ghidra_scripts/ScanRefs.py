# -*- coding: utf-8 -*-
# 遍历所有 adrp/add 或 adrp/ldr 组合，找出指向 0x9ba00-0x9bc00 的
listing = currentProgram.getListing()
mem = currentProgram.getMemory()
hits = []
addr = currentProgram.getMinAddress()
it = listing.getInstructions(True)
while it.hasNext():
    ins = it.next()
    mnem = ins.getMnemonicString()
    if mnem == "add":
        # 检查是否 ADRP+ADD：往前一条是 adrp 同寄存器
        prev = ins.getPrevious()
        if prev is not None and prev.getMnemonicString() == "adrp":
            ops = ins.getOpObjects(2)
            if len(ops) > 0:
                try:
                    imm = ops[0].getValue()
                    refs = ins.getReferencesFrom()
                    for r in refs:
                        t = r.getToAddress().getOffset()
                        if 0x9ba00 <= t <= 0x9bc00:
                            hits.append((ins.getAddress(), t, r.getReferenceType()))
                except Exception:
                    pass
for h in hits[:20]:
    print("ADD->%x from %s [%s]" % (h[1], h[0], h[2]))
print("total hits", len(hits))
