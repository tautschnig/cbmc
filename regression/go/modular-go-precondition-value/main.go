package main

import "cprover"

var results [4]int

func worker(slot int, n int) {
	cprover.Requires(0 <= slot && slot < len(results) && n >= 0)
	results[slot] = n * 2
}

func other(slot int, n int) {}

func main() {
	f := worker
	if cprover.Nondet[bool]() {
		f = other
	}
	slot := cprover.Nondet[int]()
	go f(slot, 3) // slot may be out of range when f is worker
}
