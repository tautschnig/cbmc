package main

import (
	"sync"
	"sync/atomic"
)

var total int64

func main() {
	var done int32
	var wg sync.WaitGroup
	for i := 0; i < 2; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			atomic.AddInt64(&total, 1)
			atomic.StoreInt32(&done, 1)
		}()
	}
	wg.Wait()
	_ = atomic.LoadInt32(&done)
}
