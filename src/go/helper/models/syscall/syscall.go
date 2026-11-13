// Copyright 2009 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: only Errno, whose text is not modelled.

// Package syscall models the error numbers of the standard library's
// syscall (go1.27, linux/amd64). Programs are type-checked against the
// real package (see the helper's models.go); its other functions and types
// have no model, and calls of them are reported.
package syscall

import (
	"cprover"
	errorspkg "errors"
	"internal/oserror"
)

// An Errno is an unsigned number describing an error condition.
// It implements the error interface. The zero Errno is by convention
// a non-error, so code to convert from Errno to error should use:
//
//	err = nil
//	if errno != 0 {
//		err = errno
//	}
type Errno uintptr

// The error numbers the methods of Errno distinguish (as in
// zerrors_linux_amd64.go).
const (
	EACCES      = Errno(0xd)
	EAGAIN      = Errno(0xb)
	EEXIST      = Errno(0x11)
	EINTR       = Errno(0x4)
	EINVAL      = Errno(0x16)
	EMFILE      = Errno(0x18)
	ENFILE      = Errno(0x17)
	ENOENT      = Errno(0x2)
	ENOSYS      = Errno(0x26)
	ENOTEMPTY   = Errno(0x27)
	ENOTSUP     = Errno(0x5f)
	EOPNOTSUPP  = Errno(0x5f)
	EPERM       = Errno(0x1)
	ETIMEDOUT   = Errno(0x6e)
	EWOULDBLOCK = Errno(0xb)
)

// Error returns the text of the error, which is not modelled: an
// arbitrary string of at most 1 KiB (the real package takes it, of at
// most 50 bytes, from a table, whose initialisation every program using
// package os would pay for).
func (e Errno) Error() string {
	s := cprover.Nondet[string]()
	cprover.Assume(len(s) <= 1024)
	return s
}

func (e Errno) Is(target error) bool {
	switch target {
	case oserror.ErrPermission:
		return e == EACCES || e == EPERM
	case oserror.ErrExist:
		return e == EEXIST || e == ENOTEMPTY
	case oserror.ErrNotExist:
		return e == ENOENT
	case errorspkg.ErrUnsupported:
		return e == ENOSYS || e == ENOTSUP || e == EOPNOTSUPP
	}
	return false
}

func (e Errno) Temporary() bool {
	return e == EINTR || e == EMFILE || e == ENFILE || e.Timeout()
}

func (e Errno) Timeout() bool {
	return e == EAGAIN || e == EWOULDBLOCK || e == ETIMEDOUT
}
