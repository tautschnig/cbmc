package main

import "sync/atomic"

var v atomic.Value

func main() {
	v.Store(1)
	_ = v.Load()
}
