package main

import "cprover"

type adder interface {
	//@ requires 0 <= k && k < 100
	//@ ensures r >= k
	add(k int) (r int)
	name() string
}

type twice struct{}

func (twice) add(n int) (s int) { return 2 * n }
func (twice) name() string     { return "twice" }

type minus struct{}

func (minus) add(k int) (r int) { return k - 1 }
func (minus) name() string     { return "minus" }

// not an adder (no name method): no specification
type other struct{}

func (other) add(k int) (r int) { return k - 1 }

func main() {
	var a adder = twice{}
	x := a.add(3)
	cprover.Assert(x >= 3, "inherited postcondition")
	var b adder = minus{}
	_ = b.add(3)
	_ = other{}.add(-1)
}
