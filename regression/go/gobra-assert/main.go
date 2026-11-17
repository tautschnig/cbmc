package main

import "cprover"

func main() {
	x := cprover.Nondet[int]()
	cprover.Assume(x > 0 && x < 10)
	y := x * 2
	//@ assert y > x
	//@ assert y > 2 ==> x > 1
	z := y + 1
	//@ assert z == 2*x
	_ = z
}
