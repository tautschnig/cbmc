// Copyright 2010 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: the environment is arbitrary where the
// program has neither read nor changed it.

package syscall

import (
	"cprover"
	"cprover/rt"
	"sync"
)

// godebug records the value of GODEBUG that the program set (or "" if it
// unset or cleared it) for internal/godebug's model.
func godebug(value string) {
	rt.AtomicBegin()
	rt.GodebugKnown = true
	rt.Godebug = value
	rt.AtomicEnd()
}

// The environment variables that the program has read or changed: a
// variable maps to its value, or to nil if it is unset. The others have
// arbitrary values (of at most 4 GiB, as the text of package fmt's
// model), unless the program cleared the environment.
var (
	envLock    sync.Mutex
	envKnown   map[string]*string
	envCleared bool
)

// lookupEnv is Getenv with envLock held.
func lookupEnv(key string) (string, bool) {
	if v, ok := envKnown[key]; ok {
		if v == nil {
			return "", false
		}
		return *v, true
	}
	if envCleared {
		return "", false
	}
	if envKnown == nil {
		envKnown = map[string]*string{}
	}
	var v *string
	if cprover.Nondet[bool]() {
		s := cprover.Nondet[string]()
		cprover.Assume(len(s) <= 1<<32)
		v = &s
	}
	envKnown[key] = v
	if v == nil {
		return "", false
	}
	return *v, true
}

func Getenv(key string) (value string, found bool) {
	if len(key) == 0 {
		return "", false
	}
	envLock.Lock()
	defer envLock.Unlock()
	return lookupEnv(key)
}

func Setenv(key, value string) error {
	if len(key) == 0 {
		return EINVAL
	}
	for i := 0; i < len(key); i++ {
		if key[i] == '=' || key[i] == 0 {
			return EINVAL
		}
	}
	for i := 0; i < len(value); i++ {
		if value[i] == 0 {
			return EINVAL
		}
	}
	envLock.Lock()
	defer envLock.Unlock()
	if envKnown == nil {
		envKnown = map[string]*string{}
	}
	envKnown[key] = &value
	if key == "GODEBUG" {
		godebug(value)
	}
	return nil
}

func Unsetenv(key string) error {
	envLock.Lock()
	defer envLock.Unlock()
	if envKnown == nil {
		envKnown = map[string]*string{}
	}
	envKnown[key] = nil
	if key == "GODEBUG" {
		godebug("")
	}
	return nil
}

func Clearenv() {
	envLock.Lock()
	defer envLock.Unlock()
	envKnown = nil
	envCleared = true
	godebug("")
}

// Environ returns the environment as "key=value" strings: arbitrary
// strings, which need not agree with the variables that the program reads.
func Environ() []string {
	return cprover.Nondet[[]string]()
}
