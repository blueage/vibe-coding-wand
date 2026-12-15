# -*- coding: utf-8 -*-
fm = currentProgram.getFunctionManager()
# 检查 0x9ba9f 附近是否有函数
a = currentProgram.getAddressFactory().getDefaultAddressSpace().getAddress(0x9ba9f)
f = getFunctionContaining(a)
print("function containing 0x9ba9f: %s" % (f.getName() if f else "NONE (data region)"))

# 统计有多少函数，以及最小的函数地址
it = fm.getFunctions(True)
mn = None; mx = None; cnt = 0
while it.hasNext():
    fn = it.next(); cnt += 1
    o = fn.getEntryPoint().getOffset()
    if mn is None or o < mn: mn = o
    if mx is None or o > mx: mx = o
print("functions=%d  min=0x%x  max=0x%x" % (cnt, mn, mx))
