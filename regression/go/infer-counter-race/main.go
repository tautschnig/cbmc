package main

import "sync"

type counter struct {
	mu sync.Mutex
	n  int
}

func (c *counter) inc() {
	c.mu.Lock()
	c.n++
	c.mu.Unlock()
}

func (c *counter) get() int {
	c.mu.Lock()
	defer c.mu.Unlock()
	return c.n
}

func main() {
	c := &counter{}
	go c.inc()
	go func() { _ = c.get() }()
	go func() {
		if c.n < 0 { // a racy read
			panic("negative")
		}
	}()
	c.inc()
}
