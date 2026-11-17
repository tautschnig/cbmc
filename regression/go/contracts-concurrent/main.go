package main

import (
	"cprover"
	"sync"
)

var mu sync.Mutex
var n int

func locked() {
	cprover.Assigns(&n)
	mu.Lock()
	n++
	mu.Unlock()
}

func main() {
	locked()
}
