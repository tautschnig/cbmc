// A goroutine polls len(c), which does not synchronise with the send it
// observes, so main's write of v races with the goroutine's (gc's race
// detector reports it). --go-race-check finds it; with shadow memory, the
// check says it is incomplete, and --go-race-observations finds the race.
package main

import "runtime"

func main() {
	v := 0
	c := make(chan int, 10)
	go func() {
		v = 1
		c <- 1
	}()
	for len(c) == 0 {
		runtime.Gosched()
	}
	v = 2
	_ = v
}
