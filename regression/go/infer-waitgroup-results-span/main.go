package main

import (
	"cprover"
	"sync"
)

func square(x int) int { return x * x }

func main() {
	results := make([]int, 3)
	var wg sync.WaitGroup
	for i := 1; i < 2; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			results[i] = square(i)
		}()
	}
	other := make([]int, 3)
	copy(other, results) // before Wait: results[1] is in flight
	wg.Wait()
	sum := 0
	for _, r := range results {
		sum += r
	}
	cprover.Assert(sum >= 0 || sum < 0, "any")
}
