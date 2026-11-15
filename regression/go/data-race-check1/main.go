// --data-race-check (goto-symex's memory model, without instrumentation):
// a write and a read of a captured variable that nothing orders race; the
// mutex orders those of y, the channel those of z.
package main

import "sync"

func main() {
	x, y, z := 0, 0, 0
	var mu sync.Mutex
	done := make(chan bool)
	go func() {
		x = 1
		mu.Lock()
		y = 1
		mu.Unlock()
		z = 1
		done <- true
	}()
	_ = x
	mu.Lock()
	_ = y
	mu.Unlock()
	<-done
	_ = z
}
