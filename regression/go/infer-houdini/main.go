package main

import (
	"cprover"
	"sync"
)

type window struct {
	mu sync.Mutex
	lo int
	hi int
}

func (w *window) widen() {
	w.mu.Lock()
	if w.lo <= w.hi && w.hi < 100 {
		w.hi++
	}
	w.mu.Unlock()
}

func (w *window) width() int {
	w.mu.Lock()
	defer w.mu.Unlock()
	n := w.hi - w.lo
	cprover.Assert(n >= 0, "the window is not empty")
	return n
}

func main() {
	w := &window{}
	go w.widen()
	go w.width()
}
