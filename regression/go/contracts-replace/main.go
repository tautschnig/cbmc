package main

import "cprover"

var counter int

func divmod(a, b int) (q, r int) {
	cprover.Requires(b > 0 && a >= 0)
	cprover.Ensures(q*b+r == a && r >= 0 && r < b)
	return a / b, a % b
}

func bump(n int) int {
	cprover.Assigns(&counter)
	cprover.Ensures(counter == cprover.Old(counter)+n)
	counter += n
	return counter
}

func main() {
	a, b := cprover.Nondet[int](), cprover.Nondet[int]()
	cprover.Assume(b > 0 && a >= 0 && a < 1000 && b < 1000)
	q, r := divmod(a, b)
	cprover.Assert(r < b, "rem")
	_ = q
	bump(3)
	cprover.Assert(counter == 3, "bumped")
}
