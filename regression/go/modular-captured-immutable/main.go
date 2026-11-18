package main

import "cprover"

func main() {
	k := 5
	done := make(chan bool, 1)
	go func() { cprover.Assert(k == 5, "k"); done <- true }()
	<-done
}
