// Copyright 2024 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: handles are canonicalised through a
// map, which is never cleaned up.

// Package unique models the standard library's unique (go1.27): Make
// returns the same handle for equal values. Programs are type-checked
// against the real package (see the helper's models.go). The real package
// releases values that no handle refers to any more; whether it did is
// not observable.
package unique

import "sync"

// Handle is a globally unique identity for some value of type T.
type Handle[T comparable] struct {
	value *T
}

// Value returns a shallow copy of the T value that produced the Handle.
func (h Handle[T]) Value() T {
	return *h.value
}

var (
	mu      sync.Mutex
	handles map[any]any // value -> *T, for values of each type T
)

// Make returns a globally unique handle for a value of type T. Handles
// are equal if and only if the values used to produce them are equal.
func Make[T comparable](value T) Handle[T] {
	mu.Lock()
	defer mu.Unlock()
	if p, ok := handles[value]; ok {
		return Handle[T]{p.(*T)}
	}
	if handles == nil {
		handles = map[any]any{}
	}
	ptr := new(T)
	*ptr = value
	handles[value] = ptr
	return Handle[T]{ptr}
}
