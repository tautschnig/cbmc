package main

import (
	"cprover"
	"sync/atomic"
)

var hits int64

func worker() {
	n := atomic.AddInt64(&hits, 1)
	cprover.Assert(n == 1, "only one increment")
}

func main() {
	cprover.Atomic(&hits)
	go worker()
	go worker()
}
