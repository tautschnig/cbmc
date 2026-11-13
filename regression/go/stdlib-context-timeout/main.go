// context.WithTimeout: the context is done when its timer fires (an
// AfterFunc timer, whose goroutine runs once).
package main

import (
	"context"
	"cprover"
	"time"
)

func main() {
	ctx, cancel := context.WithTimeout(context.Background(), time.Second)
	defer cancel()
	<-ctx.Done()
	cprover.Assert(ctx.Err() == context.DeadlineExceeded, "deadline")
	cprover.Assert(ctx.Err() == nil, "should fail")
}
