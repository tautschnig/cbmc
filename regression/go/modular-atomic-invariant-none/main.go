package main

import (
	"cprover"
	"sync/atomic"
)

var done atomic.Bool

func finish() {
	done.Store(true)
}

func wait() {
	if done.Load() {
		// once set, the flag stays set
		cprover.Assert(done.Load(), "still done")
	}
}

func main() {
	go finish()
	go wait()
}
