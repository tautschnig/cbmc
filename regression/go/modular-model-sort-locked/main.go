package main

import (
	"cprover"
	"sort"
	"sync"
)

type buffer struct {
	mu  sync.Mutex
	buf [4]int // protected by mu
}

func worker(b *buffer) {
	b.mu.Lock()
	sort.Ints(b.buf[:])
	b.mu.Unlock()
}

func main() {
	b := &buffer{}
	cprover.LockInvariant(&b.mu, func() bool { return true }, &b.buf)
	cprover.Freeze(b)
	worker(b)
}
