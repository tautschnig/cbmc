// Copyright 2023 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: the value of a setting is read from
// $GODEBUG at each Value; the defaults are those of the toolchain.

// Package godebug models the standard library's internal/godebug (go1.27),
// the settings of $GODEBUG. Packages are type-checked against the real
// package (see the helper's models.go).
//
// A setting's value is its last occurrence in the environment variable
// GODEBUG, which changes with os.Setenv as in the real package: once the
// program has set, unset or cleared GODEBUG (package syscall's model
// records it), the value parsed from it, and an arbitrary one before.
// Otherwise it is the default, "": the main module's go.mod is assumed to
// declare go 1.27 and no godebug lines (which would change the defaults).
// Immutable settings (fips140) have arbitrary values, as their value at
// program start is not kept. The real Value panics for a setting that
// internal/godebugs does not list; only the standard library can import
// this package, and its tests check that. The counters of non-default
// behaviour are not modelled.
package godebug

import (
	"cprover"
	"cprover/rt"
)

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

// Value returns the current value for the GODEBUG setting s.
func (s *Setting) Value() string {
	name := s.Name()
	if name == "fips140" {
		v := cprover.Nondet[string]()
		cprover.Assume(len(v) <= 1<<32)
		return v
	}
	rt.AtomicBegin()
	known, env := rt.GodebugKnown, rt.Godebug
	rt.AtomicEnd()
	if !known {
		// Any value: the last setting in an arbitrary GODEBUG (parsing an
		// arbitrary text would only cost symbolic execution).
		v := cprover.Nondet[string]()
		cprover.Assume(len(v) <= 1<<32)
		return v
	}
	return lookup(env, name)
}

// lookup returns the value of the last setting of name in the GODEBUG
// string env (as the real parse, which scans backward), without a bisect
// pattern ("#..."), or "".
func lookup(env, name string) string {
	end := len(env)
	eq := -1
	for i := end - 1; i >= -1; i-- {
		if i == -1 || env[i] == ',' {
			if eq >= 0 && env[i+1:eq] == name {
				arg := env[eq+1 : end]
				for j := 0; j < len(arg); j++ {
					if arg[j] == '#' {
						return arg[:j]
					}
				}
				return arg
			}
			eq = -1
			end = i
		} else if env[i] == '=' {
			eq = i
		}
	}
	return ""
}
