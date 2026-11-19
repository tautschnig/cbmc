package main

import (
	"cprover"
	"sync"
)

type result struct {
	name  string
	score int
	ok    bool
}

func main() {
	results := make([]result, 3)
	var wg sync.WaitGroup
	for i := 0; i < 3; i++ {
		wg.Add(1)
		go func(k int) {
			defer wg.Done()
			results[k] = result{name: "x", score: k, ok: true}
		}(i)
	}
	wg.Wait()
	n := 0
	for _, r := range results {
		if r.ok {
			n++
		}
	}
	cprover.Assert(n <= 3, "at most 3")
}
