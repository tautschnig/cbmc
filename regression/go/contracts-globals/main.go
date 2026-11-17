package main

import "cprover"

var total int

func add(n int) {
	cprover.Assigns(&total)
	cprover.Ensures(total == n)
	total += n
}

func main() {
	add(3)
}
