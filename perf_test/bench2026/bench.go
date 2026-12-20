// Go 基准 — 与 AT/C/Python/R 同算法同 N
package main

import (
	"fmt"
	"time"
)

func fib(n int) int64 {
	if n < 2 {
		return int64(n)
	}
	return fib(n-1) + fib(n-2)
}

func main() {
	const N1 = 20000000
	const N2 = 20000000
	const N3 = 100000
	const N4 = 2000000

	t0 := time.Now()
	var s1 int64 = 0
	for i := int64(0); i < N1; i++ {
		s1 += i
	}
	fmt.Printf("int_loop|%d|%d\n", time.Since(t0).Microseconds(), s1)

	t0 = time.Now()
	f := 1.5
	for j := 0; j < N2; j++ {
		f += 0.25
	}
	fmt.Printf("float_loop|%d|%.1f\n", time.Since(t0).Microseconds(), f)

	t0 = time.Now()
	fb := fib(28)
	fmt.Printf("fib28|%d|%d\n", time.Since(t0).Microseconds(), fb)

	t0 = time.Now()
	s := ""
	for k := 0; k < N3; k++ {
		s = s + "x"
	}
	fmt.Printf("string_concat|%d|%d\n", time.Since(t0).Microseconds(), len(s))

	t0 = time.Now()
	arr := make([]int64, N4)
	for m := int64(0); m < N4; m++ {
		arr[m] = m
	}
	var s5 int64 = 0
	for p := int64(0); p < N4; p++ {
		s5 += arr[p]
	}
	fmt.Printf("list_ops|%d|%d\n", time.Since(t0).Microseconds(), s5)

	fmt.Println("DONE")
}
