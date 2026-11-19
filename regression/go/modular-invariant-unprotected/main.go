package main

import (
	"cprover"
	"sync"
)

type counter struct {
	mu sync.Mutex
	n  int
}

func worker(c *counter) {
	c.mu.Lock()
	cprover.Assert(false, "reachable after Lock")
	c.mu.Unlock()
}

func main() {
	c := &counter{}
	limit := 1
	cprover.LockInvariant(&c.mu, func() bool { return limit > 0 }, &c.n)
	limit = 0 // the invariant reads state that the mutex does not protect
	worker(c)
}
