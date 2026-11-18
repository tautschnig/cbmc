package main

import "cprover"

func producer(ch chan int) {
	for i := 0; i < 3; i++ {
		ch <- 2*i + 1
	}
}

func consumer(ch chan int) int {
	v := <-ch
	cprover.Assert(v%2 == 0, "even")
	return v / 2
}

func main() {
	ch := make(chan int, 1)
	cprover.ChanInvariant(ch, func(v int) bool { return v%2 == 0 && v >= 0 })
	if cprover.Nondet[bool]() {
		producer(ch)
	} else {
		cprover.Assert(consumer(ch) >= 0, "non-negative")
	}
}
