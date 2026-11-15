// A mutex that main locks before it starts a goroutine, and unlocks after:
// no deadlock, and the unlock finds the mutex locked. The deadlock check
// lets main stop (park) at the Lock; it must not continue from there.
package main

import "sync"

func main() {
	var mu sync.Mutex
	done := make(chan bool)
	mu.Lock()
	go func() { done <- true }()
	mu.Unlock()
	<-done
}
