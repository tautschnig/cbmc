package main

import (
	"cprover"
	"sync/atomic"
)

var hits int64

func worker() {
	atomic.AddInt64(&hits, 1)
	if hits > 10 { // not atomic
		hits = 0
	}
}

func main() {
	cprover.Atomic(&hits)
	go worker()
}
