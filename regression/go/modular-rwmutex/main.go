package main

import (
	"cprover"
	"sync"
)

type table struct {
	mu   sync.RWMutex
	size int
	max  int
}

func (t *table) get() int {
	t.mu.RLock()
	defer t.mu.RUnlock()
	cprover.Assert(t.size <= t.max, "invariant after RLock")
	return t.size
}

func (t *table) grow() {
	t.mu.Lock()
	if t.size < t.max {
		t.size++
	}
	t.mu.Unlock()
}

func main() {
	t := &table{max: 4}
	cprover.LockInvariant(&t.mu, func() bool { return t.size >= 0 && t.size <= t.max }, &t.size, &t.max)
	cprover.Freeze(t)
	go t.get()
	go t.grow()
}
