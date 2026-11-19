package main

import (
	"cprover"
	"sync"
)

type buffer struct {
	mu  sync.Mutex
	buf [4]int // protected by mu
}

func worker(b *buffer, src []int) {
	copy(b.buf[:], src) // without the lock
}

func main() {
	b := &buffer{}
	cprover.LockInvariant(&b.mu, func() bool { return true }, &b.buf)
	cprover.Freeze(b)
	worker(b, []int{1, 2})
}
