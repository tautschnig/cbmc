package main

import "cprover"

func get(p *int) (v int) {
	cprover.Requires(p == nil || *p > 0)
	cprover.Ensures(p == nil || v == *p)
	if p == nil {
		return 0
	}
	return *p
}

func incr(p *int) {
	cprover.Requires(p != nil && *p < 100)
	cprover.Assigns(p)
	cprover.Ensures(*p == cprover.Old(*p)+1)
	*p++
}

func main() {
	x := cprover.Nondet[int]()
	cprover.Assume(x > 0 && x < 100)
	p := &x
	if cprover.Nondet[bool]() {
		p = nil
	}
	v := get(p)
	cprover.Assert(p == nil || v == x, "get")
	cprover.Assert(v == 0, "get zero")
	incr(&x)
	cprover.Assert(x > 1, "incremented")
}
