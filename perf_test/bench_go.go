// bench_go.go - Go benchmark, same workloads as bench_atv1.at
// Build: go build -o bench_go.exe bench_go.go
package main

import (
	"fmt"
	"time"
)

//go:noinline
func empty() int64 { return 0 }

func fib(n int64) int64 {
	if n <= 1 {
		return n
	}
	return fib(n-1) + fib(n-2)
}

func nowMs() float64 { return float64(time.Now().UnixNano()) / 1e6 }

func emit(name string, t1, t2 float64) { fmt.Printf("PERF %s=%.1f\n", name, t2-t1) }

func main() {
	var t1, t2 float64

	// [1] fib(32)
	t1 = nowMs()
	f := fib(32)
	t2 = nowMs()
	emit("fib32", t1, t2)

	// [2] int loop 1e7
	t1 = nowMs()
	var sum int64
	for i := int64(0); i < 10000000; i++ {
		sum += i
	}
	t2 = nowMs()
	emit("sum1e7", t1, t2)

	// [3] mul+mod 1e6
	t1 = nowMs()
	var r3 int64
	for i := int64(0); i < 1000000; i++ {
		r3 = (r3*7 + 13) % 1000003
	}
	t2 = nowMs()
	emit("mulmod1e6", t1, t2)

	// [4] double add 1e6
	t1 = nowMs()
	var f4 float64
	for i := int64(0); i < 1000000; i++ {
		f4 += 1.5
	}
	t2 = nowMs()
	emit("dbladd1e6", t1, t2)

	// [5] branch 1e7
	t1 = nowMs()
	var a5, b5 int64
	for i := int64(0); i < 10000000; i++ {
		if i%2 == 0 {
			a5 += i
		} else {
			b5 += i
		}
	}
	t2 = nowMs()
	emit("branch1e7", t1, t2)

	// [6] empty call 1e6
	t1 = nowMs()
	var x6 int64
	for i := int64(0); i < 1000000; i++ {
		x6 += empty()
	}
	t2 = nowMs()
	emit("call1e6", t1, t2)

	// [7] str concat 3e4 (naive +=)
	t1 = nowMs()
	var s string
	for i := 0; i < 30000; i++ {
		s += "a"
	}
	t2 = nowMs()
	emit("concat3e4", t1, t2)

	// [8] list add 1e5 + walk (slice)
	t1 = nowMs()
	arr := make([]int64, 0, 100000)
	for i := int64(0); i < 100000; i++ {
		arr = append(arr, i)
	}
	var s8 int64
	for _, v := range arr {
		s8 += v
	}
	t2 = nowMs()
	emit("list1e5", t1, t2)

	// [9] dict insert+find 1e4 (map)
	t1 = nowMs()
	m := make(map[string]int64)
	for i := int64(0); i < 10000; i++ {
		m[fmt.Sprintf("key%d", i)] = i
	}
	hits := 0
	for i := int64(0); i < 10000; i++ {
		if _, ok := m[fmt.Sprintf("key%d", i)]; ok {
			hits++
		}
	}
	t2 = nowMs()
	emit("dict1e4", t1, t2)

	// [10] nested loop 500x500
	t1 = nowMs()
	var s10 int64
	for i := int64(0); i < 500; i++ {
		for j := int64(0); j < 500; j++ {
			s10 += i * j
		}
	}
	t2 = nowMs()
	emit("nest250k", t1, t2)

	fmt.Printf("checksum: %d %d %d %d %d %d %d %d\n", f, sum, r3, a5+b5, x6, s8, s10, hits)
	fmt.Printf("dblcheck: %.1f slen=%d\n", f4, len(s))
}
