package main

import "cprover"

type counter struct{ n int }

func (c *counter) inc() {
	cprover.Requires(c != nil && c.n < 100)
	cprover.Assigns(&c.n)
	cprover.Ensures(c.n == cprover.Old(c.n)+1)
	c.n++
}

type incer interface{ inc() }

func main() {
	c := &counter{}
	c.inc()
	var i incer = c
	i.inc()
	cprover.Assert(c.n == 2, "two")
}
