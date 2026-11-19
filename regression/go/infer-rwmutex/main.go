package main

import "sync"

type cache struct {
	mu      sync.RWMutex
	entries int
}

func (c *cache) lookup() int {
	c.mu.RLock()
	defer c.mu.RUnlock()
	return c.entries
}

func (c *cache) add() {
	c.mu.Lock()
	c.entries++
	c.mu.Unlock()
}

func main() {
	c := &cache{}
	go c.lookup()
	go c.add()
	c.lookup()
}
