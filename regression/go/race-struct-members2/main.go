package main

import "cprover"

type P struct {
	x int
	y int
}

func main() {
	n := cprover.Nondet[int]()
	cprover.Assume(n > 1 && n < 4)
	s := make([]P, n)
	ch := make(chan bool, 1)
	go func() {
		s[1].x = 1
		ch <- true
	}()
	s[1].x = 2
	_ = s[1].y
	<-ch
}
