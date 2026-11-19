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
	if !c.mu.TryLock() {
		cprover.Assert(false, "TryLock failed (another goroutine holds mu)")
		return
	}
	c.n = 1
	c.mu.Unlock()
}

func main() {
	c := &counter{}
	cprover.LockInvariant(&c.mu, func() bool { return true }, &c.n)
	worker(c)
}
