package main

import (
	"cprover"
	"sync"
)

type buffer struct {
	mu  sync.Mutex
	buf [4]int // protected by mu
}

func (b *buffer) fill(src []int) {
	b.mu.Lock()
	copy(b.buf[:], src)
	b.mu.Unlock()
}

func main() {
	b := &buffer{}
	cprover.LockInvariant(&b.mu, func() bool { return true }, &b.buf)
	cprover.Freeze(b)
	name := []byte("ab")
	copy(name, "xy") // from a string, into the goroutine's own slice
	go func() { b.fill([]int{1, 2}) }() // its own slice
	b.fill(name2ints(name))
}

func name2ints(b []byte) []int { return []int{int(b[0]), int(b[1])} }
