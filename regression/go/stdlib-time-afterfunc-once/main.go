// A one-shot timer fires once: its goroutine has no loop (see the time
// model's spawn), so this needs no unwinding of the timer.
package main

import (
	"cprover"
	"time"
)

func main() {
	fired := make(chan bool, 2)
	time.AfterFunc(time.Millisecond, func() { fired <- true })
	<-fired
	select {
	case <-fired:
		cprover.Assert(false, "fired twice")
	default:
	}
}
