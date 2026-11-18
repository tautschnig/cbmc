package main

import "cprover"

func producer(ch chan int) {
	for i := 0; i < 3; i++ {
		ch <- 2 * i
	}
}

func main() {
	ch := make(chan int, 1)
	cprover.ChanInvariant(ch, func(v int) bool { return v%2 == 0 && v >= 0 })
	go producer(ch)
	for i := 0; i < 3; i++ {
		v := <-ch
		cprover.Assert(v%2 == 0, "even")
	}
}
