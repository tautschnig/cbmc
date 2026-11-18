package main

import "cprover"

//@ pure
//@ ensures r == a + b
func add(a, b int) (r int) {
	return a + b
}

var calls int

//@ pure
func counted(a int) int {
	calls++
	return a
}

func main() {
	x := cprover.Nondet[int]()
	//@ assume x > 0 && x < 100
	//@ ghost old := x
	x = add(x, 1)
	//@ assert x == old+1
	_ = counted(x)
}
