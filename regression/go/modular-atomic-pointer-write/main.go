package main

import "sync/atomic"

type config struct {
	limit int
}

var current atomic.Pointer[config]

func reload() {
	c := &config{limit: 1}
	current.Store(c)
	c.limit = 2 // a write after the publication
}

func main() {
	go reload()
}
