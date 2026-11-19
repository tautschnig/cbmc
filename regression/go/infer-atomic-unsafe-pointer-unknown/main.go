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
	var p unsafe.Pointer = unsafe.Pointer(&config{limit: limit})
	atomic.StorePointer(&current, p)
}

func use() int {
	c := (*config)(atomic.LoadPointer(&current))
	return c.limit // only allocations are stored: not nil
}

func main() {
	reload(1)
	go reload(2)
	go use()
}
