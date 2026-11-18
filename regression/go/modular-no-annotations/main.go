package main

import "cprover"

var x int

func worker() { x = 1 }

func main() {
	go worker()
	cprover.Assert(x == 0, "x unchanged")
}
