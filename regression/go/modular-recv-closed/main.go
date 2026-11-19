package main

import "cprover"

func closer(ch chan int) {
	close(ch)
}

func receiver(ch chan int) {
	v, ok := <-ch
	if !ok {
		cprover.Assert(v != 0, "a closed channel yields a value")
	}
}

func main() {
	ch := make(chan int, 1)
	go closer(ch)
	go receiver(ch)
}
