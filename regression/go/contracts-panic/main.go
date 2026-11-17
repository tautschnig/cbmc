package main

import "cprover"

func div(a, b int) (q int) {
	cprover.Ensures(true)
	return a / b
}

func main() {
	div(cprover.Nondet[int](), cprover.Nondet[int]())
}
