package main

import "cprover"

func worker(in chan int, out chan int) {
	n := 0
	steps := 0
	for i := 0; i < 2; i++ {
		select {
		case v := <-in:
			n += v
		case out <- n:
		default:
		}
		steps++
	}
	cprover.Assert(steps == 2, "every iteration takes one case")
}

func main() {
	in := make(chan int, 1)
	out := make(chan int, 1)
	go worker(in, out)
	go worker(out, in)
}
