package main

import (
	"cprover"
	"sync/atomic"
)

type config struct {
	limit int
}

var current atomic.Pointer[config]

func reload(limit int) {
	c := &config{limit: limit}
	current.Store(c)
}

func use() int {
	if c := current.Load(); c != nil {
		return c.limit
	}
	return 0
}

func main() {
	go reload(cprover.Nondet[int]())
	go use()
}
