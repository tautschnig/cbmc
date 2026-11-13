// The stack of goroutines is not modelled: callers and frames are
// arbitrary, as are the numbers of processors and goroutines.
package main

import (
	"cprover"
	"runtime"
	"strings"
)

func caller() (string, bool) {
	pc := make([]uintptr, 4)
	n := runtime.Callers(1, pc)
	cprover.Assert(0 <= n && n <= 4, "count")
	frames := runtime.CallersFrames(pc[:n])
	f, more := frames.Next()
	return f.Function, more
}

func main() {
	name, _ := caller()
	cprover.Assert(!strings.HasPrefix(name, "main."), "arbitrary name")
	cprover.Assert(runtime.NumCPU() >= 1, "processors")
	cprover.Assert(runtime.NumGoroutine() >= 1, "goroutines")
	if fn := runtime.FuncForPC(0); fn != nil {
		_ = fn.Name()
	}
	var nilFunc *runtime.Func
	cprover.Assert(nilFunc.Name() == "", "nil function")
}
