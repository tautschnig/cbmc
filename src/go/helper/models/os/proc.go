// Copyright 2009 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: the arguments and the identities of
// the process are arbitrary.

package os

import "cprover"

// Args hold the command-line arguments, starting with the program name:
// arbitrary strings, at least one (Linux 5.18 and later supply an empty
// program name if a process is started without arguments).
var Args = arguments()

func arguments() []string {
	args := nondet[[]string]()
	assume(len(args) >= 1)
	return args
}

// Exit causes the current program to exit with the given status code.
// The program terminates immediately; deferred functions are not run.
func Exit(code int) {
	cprover.Assume(false)
}

// id is an arbitrary non-negative identity.
func id() int {
	n := nondet[int]()
	assume(n >= 0)
	return n
}

// Getuid returns the numeric user id of the caller.
func Getuid() int { return id() }

// Geteuid returns the numeric effective user id of the caller.
func Geteuid() int { return id() }

// Getgid returns the numeric group id of the caller.
func Getgid() int { return id() }

// Getegid returns the numeric effective group id of the caller.
func Getegid() int { return id() }

// Getpid returns the process id of the caller.
func Getpid() int { return id() }

// Getppid returns the process id of the caller's parent.
func Getppid() int { return id() }

// Getgroups returns a list of the numeric ids of groups that the caller
// belongs to.
func Getgroups() ([]int, error) {
	if fails() {
		return nil, NewSyscallError("getgroups", errno())
	}
	return nondet[[]int](), nil
}

// Getpagesize returns the underlying system's memory page size: an
// arbitrary power of two.
func Getpagesize() int {
	n := nondet[int]()
	assume(n > 0 && n&(n-1) == 0)
	return n
}
