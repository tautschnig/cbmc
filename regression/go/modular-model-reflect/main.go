package main

import (
	"cprover"
	"reflect"
	"sync"
)

type counter struct {
	mu sync.Mutex
	n  int
}

func worker(c *counter) {
	reflect.ValueOf(&c.n).Elem().SetInt(5) // without the lock
}

func main() {
	c := &counter{}
	cprover.LockInvariant(&c.mu, func() bool { return true }, &c.n)
	cprover.Freeze(c)
	worker(c)
}
