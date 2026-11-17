package main

import "cprover"

func f(x int) int {
	y := x + 1
	cprover.Ensures(y > x)
	return y
}

func main() {
	f(1)
}
