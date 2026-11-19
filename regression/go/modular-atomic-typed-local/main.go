package main

import (
	"cprover"
	"sync/atomic"
)

type counter struct {
	n atomic.Int32
}

func worker(c *counter) {
	old := c.n.Load()
	if c.n.CompareAndSwap(old, old+1) {
		cprover.Assert(true, "")
	}
	v := c.n.Load()
	cprover.Assert(v == old+1, "nobody else changed it")
}

func main() {
	c := &counter{}
	go worker(c)
}
