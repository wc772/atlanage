import io, re
p = '_atl_build.asm'
s = io.open(p, encoding='utf-8', newline='').read()

# 移除运行时的默认根表，由应用或 GC 模块提供 __atl_gc_roots。
i = s.find('global __atl_gc_roots')
if i >= 0:
    j = s.find('section', i)
    if j > i:
        s = s[:i] + s[j:]

defs = set()
for ln in s.splitlines(True):
    t = ln.strip()
    m = re.match(r'^([A-Za-z_.][A-Za-z0-9_.]*):\s', t)
    if m:
        defs.add(m.group(1))
out = []
for ln in s.splitlines(True):
    t = ln.strip()
    m = re.match(r'^extern\s+([A-Za-z_.][A-Za-z0-9_.]*)\s*$', t)
    if m and m.group(1) in defs:
        continue
    out.append(ln)
io.open(p, 'w', encoding='utf-8', newline='').write(''.join(out))
print('extern-dedup done')
