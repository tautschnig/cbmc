// Copyright 2014 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: no internal/reflectlite; the names of
// types in descriptions are arbitrary.

// Package context overrides the functions of the standard library's
// context (go1.27), whose source is the model otherwise, that use
// internal/reflectlite: WithValue checks that the key is comparable with
// an intrinsic, and the descriptions of contexts and values (String)
// contain an arbitrary text where the real ones contain the name of a
// type.
package context

import (
	"cprover"
	"cprover/rt"
)

// typeName stands for the name of the dynamic type of a value.
func typeName() string {
	s := cprover.Nondet[string]()
	cprover.Assume(len(s) <= 1<<32)
	return s
}

func contextName(c Context) string {
	if s, ok := c.(stringer); ok {
		return s.String()
	}
	return typeName()
}

// WithValue returns a derived context that points to the parent Context.
// In the derived context, the value associated with key is val.
func WithValue(parent Context, key, val any) Context {
	if parent == nil {
		panic("cannot create context from nil parent")
	}
	if key == nil {
		panic("nil key")
	}
	if !rt.Comparable(key) {
		panic("key is not comparable")
	}
	return &valueCtx{parent, key, val}
}

func stringify(v any) string {
	switch s := v.(type) {
	case stringer:
		return s.String()
	case string:
		return s
	case nil:
		return "<nil>"
	}
	return typeName()
}
