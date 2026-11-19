package main

import (
	"cprover"
	"sync/atomic"
)

var n int64

func worker() {
	atomic.AddInt64(&n, 1)
	cprover.Assert(atomic.LoadInt64(&n) == 1, "only one increment")
}

func main() {
	var o int
	cprover.Own(&o)
	worker()
}
