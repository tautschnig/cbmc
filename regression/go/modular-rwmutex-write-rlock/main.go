package main

import (
	"cprover"
	"sync"
)

type table struct {
	mu   sync.RWMutex
	hits int
}

func (t *table) get() {
	t.mu.RLock()
	t.hits++ // a write with the read lock only
	t.mu.RUnlock()
}

func main() {
	t := &table{}
	cprover.LockInvariant(&t.mu, func() bool { return true }, &t.hits)
	cprover.Freeze(t)
	go t.get()
}
