# Python benchmark, same workloads as bench_atv1.at
# Run: python bench_py.py
import time


def fib(n):
    return n if n <= 1 else fib(n - 1) + fib(n - 2)


def empty():
    return 0


def ms():
    return time.perf_counter() * 1000


def emit(name, t1, t2):
    print("PERF %s=%.1f" % (name, t2 - t1))


# [1] fib(32)
t1 = ms(); f = fib(32); t2 = ms(); emit("fib32", t1, t2)

# [2] int loop 1e7
t1 = ms(); s = 0
for i in range(10000000):
    s += i
t2 = ms(); emit("sum1e7", t1, t2)

# [3] mul+mod 1e6
t1 = ms(); r3 = 0
for i in range(1000000):
    r3 = (r3 * 7 + 13) % 1000003
t2 = ms(); emit("mulmod1e6", t1, t2)

# [4] double add 1e6
t1 = ms(); f4 = 0.0
for i in range(1000000):
    f4 += 1.5
t2 = ms(); emit("dbladd1e6", t1, t2)

# [5] branch 1e7
t1 = ms(); a5 = 0; b5 = 0
for i in range(10000000):
    if i % 2 == 0:
        a5 += i
    else:
        b5 += i
t2 = ms(); emit("branch1e7", t1, t2)

# [6] empty call 1e6
t1 = ms(); x6 = 0
for i in range(1000000):
    x6 += empty()
t2 = ms(); emit("call1e6", t1, t2)

# [7] str concat 3e4 (naive +=, CPython in-place opt applies)
t1 = ms(); st = ""
for i in range(30000):
    st += "a"
t2 = ms(); emit("concat3e4", t1, t2)

# [8] list add 1e5 + walk
t1 = ms(); l = []
for i in range(100000):
    l.append(i)
s8 = sum(l)
t2 = ms(); emit("list1e5", t1, t2)

# [9] dict insert+find 1e4
t1 = ms(); d = {}
for i in range(10000):
    d["key%d" % i] = i
hits = 0
for i in range(10000):
    if ("key%d" % i) in d:
        hits += 1
t2 = ms(); emit("dict1e4", t1, t2)

# [10] nested loop 500x500
t1 = ms(); s10 = 0
for i in range(500):
    for j in range(500):
        s10 += i * j
t2 = ms(); emit("nest250k", t1, t2)

print("checksum: %d %d %d %d %d %d %d %d" % (f, s, r3, a5 + b5, x6, s8, s10, hits))
print("dblcheck: %.1f slen=%d" % (f4, len(st)))
