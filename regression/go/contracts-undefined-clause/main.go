package main

import "cprover"

func get(p *int) int {
	cprover.Requires(*p > 0)
	return *p
}

func main() {
	get(nil)
}
