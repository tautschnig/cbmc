package main

import (
	"cprover"
	"sync"
)

func main() {
	var wg sync.WaitGroup
	ch := make(chan int, 1)
	cprover.ChanInvariant(ch, func(v int) bool { return v > 0 })
	wg.Add(1)
	go func() {
		ch <- 1
		wg.Done()
	}()
	wg.Wait()
	cprover.Assert(<-ch > 0, "positive")
}
