// Copyright 2009 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: models of a few functions.

// Package runtime models functions of the standard library's runtime
// (go1.27). Programs are type-checked against the real package (see the
// helper's models.go); calls of the functions declared nowhere here are
// reported. Every interleaving of goroutines is explored anyway, so
// yielding, the number of processors and garbage collection change
// nothing that a program observes, except the results of GOMAXPROCS,
// which are arbitrary. The stack (frames.go) is not modelled: callers and
// frames are arbitrary.
package runtime

import "cprover"

// Gosched yields the processor, allowing other goroutines to run.
func Gosched() {}

// GC runs a garbage collection.
func GC() {}

// GOMAXPROCS sets the maximum number of CPUs that can be executing
// simultaneously and returns the previous setting.
func GOMAXPROCS(n int) int {
	prev := cprover.Nondet[int]()
	cprover.Assume(prev >= 1)
	return prev
}

// Caller reports file and line number information about function
// invocations on the calling goroutine's stack, which is not modelled:
// arbitrary values, or ok false (as when the information is not
// available).
func Caller(skip int) (pc uintptr, file string, line int, ok bool) {
	if !cprover.Nondet[bool]() {
		return 0, "", 0, false
	}
	file = cprover.Nondet[string]()
	cprover.Assume(len(file) <= 1<<32)
	line = cprover.Nondet[int]()
	cprover.Assume(line >= 0)
	return cprover.Nondet[uintptr](), file, line, true
}
