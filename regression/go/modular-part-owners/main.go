package main

import (
	"cprover"
	"sync"
)

type slot struct {
	v   int
	mu  sync.Mutex
	pad bool
}

func worker(s []slot) {
	s[1].mu.Lock()
	s[0].v = 5 // s[0].v is protected by s[0].mu, not s[1].mu
	s[1].mu.Unlock()
}

func main() {
	s := make([]slot, 2)
	cprover.LockInvariant(&s[0].mu, func() bool { return true }, &s[0].v)
	cprover.LockInvariant(&s[1].mu, func() bool { return true }, &s[1].v)
	worker(s)
}
