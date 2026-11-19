package main

import "sync"

var (
	mu    sync.Mutex
	total int
)

func add(n int) {
	mu.Lock()
	total += n
	mu.Unlock()
}

func main() {
	for i := 0; i < 2; i++ {
		go add(i)
	}
	go func() { total++ }() // without the mutex
	add(5)
}
