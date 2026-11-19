package main

import (
	"cprover"
	"slices"
)

type config struct{ keys []int }

func worker(c *config) {
	slices.Sort(c.keys) // writes the frozen array
}

func main() {
	c := &config{keys: []int{2, 1}}
	cprover.Freeze(c)
	cprover.Freeze(&c.keys[0])
	go worker(c)
}
