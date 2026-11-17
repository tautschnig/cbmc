package main

import "cprover"

func set(p *int, q *int) {
	cprover.Requires(p != nil && q != nil)
	cprover.Assigns(p)
	*p = 1
	*q = 2
}

func main() {
	x, y := 0, 0
	set(&x, &y)
}
