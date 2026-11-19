package main

import (
	"cprover"
	"sync/atomic"
)

type config struct {
	limit int
}

var current atomic.Value

func reload(limit int) {
	c := &config{limit: limit}
	if limit < 0 {
		c = nil
	}
	current.Store(c)
}

func use() int {
	c, ok := current.Load().(*config)
	if !ok {
		return 0
	}
	return c.limit // the frozen object that a goroutine published
}

func main() {
	reload(1)
	go reload(cprover.Nondet[int]())
	go use()
	use()
}
