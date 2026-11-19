package main

import (
	"cprover"
	"sync"
)

func square(x int) int { return x * x }

func main() {
	results := make([]int, 2)
	var wg sync.WaitGroup
	for i := 0; i < 2; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			results[i] = square(i)
		}()
	}
	sum0 := results[0] // before Wait
	cprover.Assume(sum0 != 12345)
	wg.Wait()
	sum := 0
	for _, r := range results {
		sum += r
	}
	cprover.Assert(sum >= 0 || sum < 0, "any")
}
