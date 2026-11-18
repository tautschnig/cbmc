package main

import (
	"cprover"
	"sync"
)

func main() {
	var mu sync.Mutex
	var x int16
	done := make(chan bool)
	go func() {
		cprover.Own(&x)
		x = 1
		mu.Lock()
		cprover.Give(&x, &mu)
		mu.Unlock()
		done <- true
	}()
	go func() {
		mu.Lock()
		x = 2
		mu.Unlock()
		done <- true
	}()
	<-done
	<-done
}
