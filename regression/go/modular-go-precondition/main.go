package main

import "cprover"

var results [4]int

func worker(slot int, n int) {
	cprover.Requires(0 <= slot && slot < len(results) && n >= 0)
	results[slot] = n * 2
}

func main() {
	go worker(1, 5)
	slot := cprover.Nondet[int]()
	if cprover.Nondet[bool]() {
		go worker(slot, 3) // slot may be out of range
	}
}
