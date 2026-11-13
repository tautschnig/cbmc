// What --go-race-observations gives up: observations whose results the
// goroutine's own operations determine have arbitrary results too, so
// assertions that hold in every run fail with it.
package main

import (
	"cprover"
	"sync"
)

func main() {
	c := make(chan int, 1)
	c <- 1
	cprover.Assert(len(c) == 1, "own send counted")
	d := make(chan int, 1)
	sent := false
	select {
	case d <- 1:
		sent = true
	default:
	}
	cprover.Assert(sent, "empty buffer is not full")
	var mu sync.Mutex
	cprover.Assert(mu.TryLock(), "free mutex")
}
