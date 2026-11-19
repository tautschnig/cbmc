package main

import "cprover"

func consumer(ch chan int) {
	if len(ch) > 0 {
		cprover.Assert(false, "a producer filled the buffer")
	}
}

func main() {
	ch := make(chan int, 4)
	var o int
	cprover.Own(&o)
	consumer(ch)
}
