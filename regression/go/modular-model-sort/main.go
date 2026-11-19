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
	sort.Ints(b.buf[:]) // without the lock
}

func main() {
	b := &buffer{}
	cprover.LockInvariant(&b.mu, func() bool { return true }, &b.buf)
	cprover.Freeze(b)
	worker(b)
}
