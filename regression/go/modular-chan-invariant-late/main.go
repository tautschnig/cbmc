package main

import "cprover"

func main() {
	ch := make(chan int, 1)
	ch <- 3 // sent before the invariant is declared (buffered)
	cprover.ChanInvariant(ch, func(v int) bool { return v%2 == 0 })
	v := <-ch
	cprover.Assert(v%2 == 0, "even")
}
