// A Ticker fires repeatedly, in order; a one-shot timer fires once.
package main

import (
	"cprover"
	"time"
)

func main() {
	start := time.Now()
	tk := time.NewTicker(time.Second)
	t1 := <-tk.C
	t2 := <-tk.C
	tk.Stop()
	cprover.Assert(!t2.Before(t1), "ticks in order")
	cprover.Assert(time.Since(start) >= 2*time.Second, "two periods")
	// A late tick may come less than a period after the previous one
	// (the runtime catches up with the ticker's schedule).
	cprover.Assert(t2.Sub(t1) >= time.Second, "should fail: a period apart")

	fired := make(chan bool, 2)
	time.AfterFunc(time.Millisecond, func() { fired <- true })
	<-fired
	select {
	case <-fired:
		cprover.Assert(false, "fired twice")
	default:
	}
}
