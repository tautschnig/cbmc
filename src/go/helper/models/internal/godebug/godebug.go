// Copyright 2023 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: the value of a setting is arbitrary.

// Package godebug models the standard library's internal/godebug (go1.27),
// the settings of $GODEBUG. Packages are type-checked against the real
// package (see the helper's models.go).
//
// The value of a setting comes from $GODEBUG and the defaults of the main
// module, which the program may change with os.Setenv: each call of Value
// returns an arbitrary string. The real Value panics for a setting that
// internal/godebugs does not list; only the standard library can import
// this package, and its tests check that the settings it uses are listed.
// The counters of non-default behaviour are not modelled.
package godebug

import "cprover"

// A Setting is a single setting in the $GODEBUG environment variable.
type Setting struct {
	name string
}

// New returns a new Setting for the $GODEBUG setting with the given name.
func New(name string) *Setting {
	return &Setting{name: name}
}

// Name returns the name of the setting.
func (s *Setting) Name() string {
	if s.name != "" && s.name[0] == '#' {
		return s.name[1:]
	}
	return s.name
}

// Undocumented reports whether this is an undocumented setting.
func (s *Setting) Undocumented() bool {
	return s.name != "" && s.name[0] == '#'
}

// String returns a printable form for the setting: name=value.
func (s *Setting) String() string {
	return s.Name() + "=" + s.Value()
}

// IncNonDefault increments the non-default behavior counter
// associated with the given setting.
func (s *Setting) IncNonDefault() {}

// Value returns the current value for the GODEBUG setting s: an
// arbitrary string of at most 4 GiB (as the text of package fmt's model).
func (s *Setting) Value() string {
	v := cprover.Nondet[string]()
	cprover.Assume(len(v) <= 1<<32)
	return v
}
