# -*- coding: utf-8 -*-
# 统计函数分布，看代码在哪些地址区间
fm = currentProgram.getFunctionManager()
it = fm.getFunctions(True)
ranges = {}
total = 0
while it.hasNext():
    f = it.next()
    total += 1
    a = f.getEntryPoint().getOffset()
    bucket = (a // 0x10000) * 0x10000
    ranges[bucket] = ranges.get(bucket, 0) + 1
print("函数总数: %d" % total)
for k in sorted(ranges):
    print("  0x%05x-0x%05x: %d 个函数" % (k, k+0x10000, ranges[k]))
