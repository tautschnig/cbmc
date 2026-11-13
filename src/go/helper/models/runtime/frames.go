// Copyright 2011 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: the stack is not modelled.

package runtime

import "cprover"

// text is an arbitrary string, of at most 4 GiB (as the text of package
// fmt's model).
func text() string {
	s := cprover.Nondet[string]()
	cprover.Assume(len(s) <= 1<<32)
	return s
}

// Frames may be used to get function/file/line information for a
// slice of PC values returned by [Callers].
type Frames struct {
	// callers is a slice of PCs that have not yet been expanded to frames.
	callers []uintptr
}

// Frame is the information returned by [Frames] for each call frame.
type Frame struct {
	PC        uintptr
	Func      *Func
	Function  string
	File      string
	Line      int
	startLine int
	Entry     uintptr
}

// Callers fills the slice pc with the return program counters of function
// invocations on the calling goroutine's stack, which is not modelled: an
// arbitrary number of arbitrary counters.
func Callers(skip int, pc []uintptr) int {
	n := cprover.Nondet[int]()
	cprover.Assume(0 <= n && n <= len(pc))
	src := cprover.Nondet[[]uintptr]()
	cprover.Assume(len(src) == n)
	return copy(pc, src)
}

// CallersFrames takes a slice of PCs returned by [Callers] and
// prepares to return function/file/line information.
func CallersFrames(callers []uintptr) *Frames {
	return &Frames{callers: callers}
}

// Next returns a [Frame] representing the next call frame in the slice
// of PC values, and whether there are more frames: an arbitrary frame for
// the next counter, which the real one may expand into several frames
// (of inlined calls).
func (ci *Frames) Next() (frame Frame, more bool) {
	if len(ci.callers) == 0 {
		return Frame{}, false
	}
	frame = Frame{PC: ci.callers[0], Function: text(), File: text(),
		Line: cprover.Nondet[int](), Entry: cprover.Nondet[uintptr]()}
	if cprover.Nondet[bool]() {
		frame.Func = &Func{name: frame.Function, entry: frame.Entry}
	}
	if cprover.Nondet[bool]() {
		ci.callers = ci.callers[1:]
	}
	return frame, len(ci.callers) > 0
}

// A Func represents a Go function in the running binary.
type Func struct {
	name  string
	entry uintptr
}

// FuncForPC returns a *[Func] describing the function that contains the
// given program counter address, or else nil: an arbitrary one.
func FuncForPC(pc uintptr) *Func {
	if cprover.Nondet[bool]() {
		return nil
	}
	return &Func{name: text(), entry: cprover.Nondet[uintptr]()}
}

// Name returns the name of the function.
func (f *Func) Name() string {
	if f == nil {
		return ""
	}
	return f.name
}

// Entry returns the entry address of the function.
func (f *Func) Entry() uintptr {
	if f == nil {
		return 0
	}
	return f.entry
}

// FileLine returns the file name and line number of the source code
// corresponding to the program counter pc: arbitrary.
func (f *Func) FileLine(pc uintptr) (file string, line int) {
	return text(), cprover.Nondet[int]()
}

// Stack formats a stack trace of the calling goroutine into buf and
// returns the number of bytes written to buf: arbitrary bytes.
func Stack(buf []byte, all bool) int {
	n := cprover.Nondet[int]()
	cprover.Assume(0 <= n && n <= len(buf))
	s := text()
	cprover.Assume(len(s) == n)
	return copy(buf, s)
}

// NumGoroutine returns the number of goroutines that currently exist.
func NumGoroutine() int {
	n := cprover.Nondet[int]()
	cprover.Assume(n >= 1)
	return n
}

// NumCPU returns the number of logical CPUs usable by the current process.
func NumCPU() int {
	n := cprover.Nondet[int]()
	cprover.Assume(n >= 1)
	return n
}

// GOROOT returns the root of the Go tree: arbitrary.
func GOROOT() string { return text() }

// Version returns the Go tree's version string: arbitrary.
func Version() string { return text() }

// KeepAlive marks its argument as currently reachable.
func KeepAlive(x any) {}
