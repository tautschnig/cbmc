// Copyright 2009 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: the state is a flag that atomic
// sections update; blocking waits until the lock is free
// (rt.AtomicBeginWhen: only the executions in which it is acquired
// continue); fatal errors are those of the runtime.

// Package sync models the standard library's package sync (go1.27):
// Mutex, RWMutex, WaitGroup, Once, OnceFunc, OnceValue, OnceValues, Cond,
// Map and Pool. Blocking is rt.AtomicBeginWhen, so that deadlocks are
// reported.
package sync

import (
	"cprover/rt"
	"unsafe"
)

// A Locker represents an object that can be locked and unlocked.
type Locker interface {
	Lock()
	Unlock()
}

// A Mutex is a mutual exclusion lock. The zero value is an unlocked mutex.
type Mutex struct {
	locked bool
	// always 0: the layout of RWMutex's state (see rt.Environment)
	readers int
}

// Lock locks m. If the lock is already in use, the calling goroutine blocks
// until the mutex is available.
func (m *Mutex) Lock() {
	_ = *m // a nil m panics outside the atomic section
	rt.AtomicBeginWhen(!m.locked)
	m.locked = true
	rt.AtomicEnd()
	// after the atomic section, which must not write shared objects (it
	// blocks): the goroutine holds m
	rt.LockAcquired(unsafe.Pointer(m))
}

// TryLock tries to lock m and reports whether it succeeded.
func (m *Mutex) TryLock() bool {
	_ = *m
	rt.AtomicBegin()
	// (with --go-modular, another goroutine may hold m)
	ok := !m.locked && !(rt.Modular() && rt.NondetBool())
	if ok {
		m.locked = true
		rt.LockAcquired(unsafe.Pointer(m))
	}
	// A failing TryLock does not synchronise with what it observes.
	rt.AtomicObserve(!ok)
	rt.AtomicEnd()
	return ok
}

// Unlock unlocks m. It is a run-time error if m is not locked on entry to
// Unlock.
func (m *Mutex) Unlock() {
	_ = *m
	rt.AtomicBegin()
	if !m.locked {
		rt.Fatal("sync: unlock of unlocked mutex")
	}
	rt.LockReleased(unsafe.Pointer(m))
	m.locked = false
	rt.AtomicEnd()
}
