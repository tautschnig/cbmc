package main

import (
	"sync/atomic"
	"unsafe"
)

type config struct {
	limit int
}

var current unsafe.Pointer // *config

func reload(limit int) {
	atomic.StorePointer(&current, unsafe.Pointer(&config{limit: limit}))
}

func use() int {
	c := (*config)(atomic.LoadPointer(&current))
	c.limit++ // a write of a published object
	return c.limit
}

func main() {
	reload(1)
	go reload(2)
	go use()
}
