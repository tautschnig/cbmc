package main

import "cprover"

func count(n int) (c int) {
	cprover.Requires(n >= 0)
	cprover.Ensures(c == n)
	for i := 0; i < n; i++ {
		cprover.Invariant(0 <= i && i <= n && c == i+1)
		cprover.Decreases(n - i)
		c++
	}
	return c
}

func main() {
	count(cprover.Nondet[int]())
}
