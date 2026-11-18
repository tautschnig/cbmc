package main

import "cprover"

func main() {
	x := 0
	done := make(chan bool, 1)
	go func() {
		x = 1 // the variable is the main goroutine's
		done <- true
	}()
	<-done
	cprover.Assert(x == 0 || x == 1, "x")
}
