package main

import (
	"cprover"
	"sync/atomic"
)

var done atomic.Bool

func finish() {
	done.Store(false) // clears it
}

func wait() {
	if done.Load() {
		// once set, the flag stays set
		cprover.Assert(done.Load(), "still done")
	}
}

func main() {
	cprover.AtomicInvariant(&done, func(old, new bool) bool { return !old || new })
	go finish()
	go wait()
}
