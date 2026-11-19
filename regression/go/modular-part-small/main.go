package main

import (
	"cprover"
	"sync"
)

type small struct {
	n int32
}

var mu sync.Mutex

func worker(c *small) {
	mu.Lock()
	if c.n < 99 {
		c.n++
	}
	mu.Unlock()
}

func main() {
	c := &small{}
	cprover.LockInvariant(&mu, func() bool { return c.n >= 0 && c.n < 100 }, &c.n)
	go worker(c)
	worker(c)
}
