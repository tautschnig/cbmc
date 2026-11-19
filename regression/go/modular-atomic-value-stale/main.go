package main

import (
	"cprover"
	"sync/atomic"
)

var current atomic.Value

func main() {
	current.Store(1)
	go current.Store(2)
	v := current.Load().(int)
	cprover.Assert(v == 1, "the goroutine's own store")
}
