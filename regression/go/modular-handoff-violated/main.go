package main

import (
	"cprover"
	"sync"
)

var (
	mu    sync.Mutex
	ready bool
	buf   *[4]int
)

func producer() {
	b := new([4]int)
	for i := range b {
		b[i] = i
	}
	mu.Lock()
	if !ready {
		cprover.Give(b, &mu)
		buf = b
		ready = true
	}
	mu.Unlock()
	b[0] = 9
}

func consumer() int {
	var b *[4]int
	mu.Lock()
	if ready {
		b = buf
		cprover.Take(b, &mu)
		ready = false
	}
	mu.Unlock()
	if b == nil {
		return 0
	}
	return b[3]
}

func main() {
	cprover.LockInvariant(&mu,
		func() bool { return !ready || buf != nil && cprover.OwnedBy(buf, &mu) },
		&ready, &buf)
	if cprover.Nondet[bool]() {
		producer()
	} else {
		_ = consumer()
	}
}
