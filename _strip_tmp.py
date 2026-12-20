# 移除运行时汇编的主入口和临时函数导出。
import io, re
p = '_atl_build.asm'
s = io.open(p, encoding='utf-8', newline='').read()
i = s.index('; ===== __atl_main =====')
j = s.index('section .data', i)
s = s[:i] + s[j:]
s = re.sub(r'^global __atl_func_\d+[ \t]*\r?\n', '', s, flags=re.M)
io.open(p, 'w', encoding='utf-8', newline='').write(s)
print('壳删除完成')
