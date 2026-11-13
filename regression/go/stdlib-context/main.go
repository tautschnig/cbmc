// Package context from source: cancellation reaches derived contexts;
// values are found by key.
package main

import (
	"context"
	"cprover"
	"errors"
)

type key struct{}

func main() {
	ctx, cancel := context.WithCancel(context.Background())
	child := context.WithValue(ctx, key{}, 42)
	cprover.Assert(child.Value(key{}) == 42, "value")
	cprover.Assert(child.Value("other") == nil, "no value")
	cprover.Assert(child.Err() == nil, "not yet cancelled")
	cancel()
	<-child.Done()
	err := child.Err()
	cprover.Assert(errors.Is(err, context.Canceled), "cancelled")
	cprover.Assert(context.Cause(child) == context.Canceled, "cause")
	cprover.Assert(err == nil, "should fail")
}
