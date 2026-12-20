# Python 基准 — 与 AT/C/Go/R 同算法同 N
import time

def fib(n):
    return n if n < 2 else fib(n-1) + fib(n-2)

N1 = 20000000
N2 = 20000000
N3 = 100000
N4 = 2000000

t0 = time.perf_counter()
s1 = 0
for i in range(N1):
    s1 += i
print(f"int_loop|{int((time.perf_counter()-t0)*1e6)}|{s1}")

t0 = time.perf_counter()
f = 1.5
for _ in range(N2):
    f += 0.25
print(f"float_loop|{int((time.perf_counter()-t0)*1e6)}|{f:.1f}")

t0 = time.perf_counter()
fb = fib(28)
print(f"fib28|{int((time.perf_counter()-t0)*1e6)}|{fb}")

t0 = time.perf_counter()
s = ""
for _ in range(N3):
    s = s + "x"
print(f"string_concat|{int((time.perf_counter()-t0)*1e6)}|{len(s)}")

t0 = time.perf_counter()
arr = []
for m in range(N4):
    arr.append(m)
s5 = 0
for p in range(len(arr)):
    s5 += arr[p]
print(f"list_ops|{int((time.perf_counter()-t0)*1e6)}|{s5}")

print("DONE")
