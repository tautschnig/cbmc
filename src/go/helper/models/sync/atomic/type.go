// Copyright 2022 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: Pointer keeps a *T and uses atomic
// sections of the front-end; no noCopy and alignment fields. With
// --go-modular, the other goroutines do not run: each operation but Store
// starts from an arbitrary value (shared), what they may have stored.

package atomic

import (
	"cprover/rt"
	"unsafe"
)

// A Bool is an atomic boolean value. The zero value is false.
type Bool struct {
	v uint32
}

// shared: with --go-modular, x has the value that other goroutines may
// have stored.
func (x *Bool) shared() {
	if rt.Modular() {
		rt.AtomicHavoc(unsafe.Pointer(&x.v), unsafe.Sizeof(x.v))
	}
}

// written: with --go-modular, a write of x, which was old, satisfies x's
// invariant (cprover.AtomicInvariant), if it has one.
func (x *Bool) written(old uint32) {
	if rt.Modular() {
		rt.AtomicWritten(unsafe.Pointer(&x.v), unsafe.Pointer(&old))
	}
}

// Load atomically loads and returns the value stored in x.
func (x *Bool) Load() bool {
	x.shared()
	return loadUint32(&x.v) != 0
}

// Store atomically stores val into x.
func (x *Bool) Store(val bool) {
	x.shared()
	prev := x.v
	storeUint32(&x.v, b32(val))
	x.written(prev)
}

// Swap atomically stores new into x and returns the previous value.
func (x *Bool) Swap(new bool) (old bool) {
	x.shared()
	prev := x.v
	old = swapUint32(&x.v, b32(new)) != 0
	x.written(prev)
	return
}

// CompareAndSwap executes the compare-and-swap operation for the boolean
// value x.
func (x *Bool) CompareAndSwap(old, new bool) (swapped bool) {
	x.shared()
	prev := x.v
	swapped = compareAndSwapUint32(&x.v, b32(old), b32(new))
	x.written(prev)
	return
}

// b32 returns a uint32 0 or 1 representing b.
func b32(b bool) uint32 {
	if b {
		return 1
	}
	return 0
}

// A Pointer is an atomic pointer of type *T. The zero value is a nil *T.
type Pointer[T any] struct {
	// Mention *T in a field to disallow conversion between Pointer types,
	// as the real Pointer does.
	_ [0]*T

	v *T
}

// shared: with --go-modular, x has the value that other goroutines may
// have stored: an object that they published (frozen, see rt.Publish),
// whose objects they own.
func (x *Pointer[T]) shared() {
	if rt.Modular() {
		x.v = rt.Shared[*T]()
		rt.Published(unsafe.Pointer(x.v))
	}
}

// Load atomically loads and returns the value stored in x.
func (x *Pointer[T]) Load() *T {
	x.shared()
	_ = *x
	rt.AtomicBegin()
	v := x.v
	rt.AtomicEnd()
	return v
}

// Store atomically stores val into x.
func (x *Pointer[T]) Store(val *T) {
	_ = *x
	rt.Publish(unsafe.Pointer(val))
	rt.AtomicBegin()
	x.v = val
	rt.AtomicEnd()
}

// Swap atomically stores new into x and returns the previous value.
func (x *Pointer[T]) Swap(new *T) (old *T) {
	x.shared()
	_ = *x
	rt.Publish(unsafe.Pointer(new))
	rt.AtomicBegin()
	old = x.v
	x.v = new
	rt.AtomicEnd()
	return
}

// CompareAndSwap executes the compare-and-swap operation for x.
func (x *Pointer[T]) CompareAndSwap(old, new *T) (swapped bool) {
	x.shared()
	_ = *x
	rt.AtomicBegin()
	if x.v == old {
		x.v = new
		swapped = true
	}
	rt.AtomicEnd()
	if swapped {
		rt.Publish(unsafe.Pointer(new))
	}
	return
}

// An Int32 is an atomic int32. The zero value is zero.
type Int32 struct {
	v int32
}

// shared: with --go-modular, x has the value that other goroutines may
// have stored.
func (x *Int32) shared() {
	if rt.Modular() {
		rt.AtomicHavoc(unsafe.Pointer(&x.v), unsafe.Sizeof(x.v))
	}
}

// written: with --go-modular, a write of x, which was old, satisfies x's
// invariant (cprover.AtomicInvariant), if it has one.
func (x *Int32) written(old int32) {
	if rt.Modular() {
		rt.AtomicWritten(unsafe.Pointer(&x.v), unsafe.Pointer(&old))
	}
}

// Load atomically loads and returns the value stored in x.
func (x *Int32) Load() int32 {
	x.shared()
	return loadInt32(&x.v)
}

// Store atomically stores val into x.
func (x *Int32) Store(val int32) {
	x.shared()
	prev := x.v
	storeInt32(&x.v, val)
	x.written(prev)
}

// Swap atomically stores new into x and returns the previous value.
func (x *Int32) Swap(new int32) (old int32) {
	x.shared()
	prev := x.v
	old = swapInt32(&x.v, new)
	x.written(prev)
	return
}

// CompareAndSwap executes the compare-and-swap operation for x.
func (x *Int32) CompareAndSwap(old, new int32) (swapped bool) {
	x.shared()
	prev := x.v
	swapped = compareAndSwapInt32(&x.v, old, new)
	x.written(prev)
	return
}

// Add atomically adds delta to x and returns the new value.
func (x *Int32) Add(delta int32) (new int32) {
	x.shared()
	prev := x.v
	new = addInt32(&x.v, delta)
	x.written(prev)
	return
}

// And atomically performs a bitwise AND operation on x using the bitmask
// provided as mask and returns the old value.
func (x *Int32) And(mask int32) (old int32) {
	x.shared()
	prev := x.v
	old = andInt32(&x.v, mask)
	x.written(prev)
	return
}

// Or atomically performs a bitwise OR operation on x using the bitmask
// provided as mask and returns the old value.
func (x *Int32) Or(mask int32) (old int32) {
	x.shared()
	prev := x.v
	old = orInt32(&x.v, mask)
	x.written(prev)
	return
}

// An Int64 is an atomic int64. The zero value is zero.
type Int64 struct {
	v int64
}

// shared: with --go-modular, x has the value that other goroutines may
// have stored.
func (x *Int64) shared() {
	if rt.Modular() {
		rt.AtomicHavoc(unsafe.Pointer(&x.v), unsafe.Sizeof(x.v))
	}
}

// written: with --go-modular, a write of x, which was old, satisfies x's
// invariant (cprover.AtomicInvariant), if it has one.
func (x *Int64) written(old int64) {
	if rt.Modular() {
		rt.AtomicWritten(unsafe.Pointer(&x.v), unsafe.Pointer(&old))
	}
}

// Load atomically loads and returns the value stored in x.
func (x *Int64) Load() int64 {
	x.shared()
	return loadInt64(&x.v)
}

// Store atomically stores val into x.
func (x *Int64) Store(val int64) {
	x.shared()
	prev := x.v
	storeInt64(&x.v, val)
	x.written(prev)
}

// Swap atomically stores new into x and returns the previous value.
func (x *Int64) Swap(new int64) (old int64) {
	x.shared()
	prev := x.v
	old = swapInt64(&x.v, new)
	x.written(prev)
	return
}

// CompareAndSwap executes the compare-and-swap operation for x.
func (x *Int64) CompareAndSwap(old, new int64) (swapped bool) {
	x.shared()
	prev := x.v
	swapped = compareAndSwapInt64(&x.v, old, new)
	x.written(prev)
	return
}

// Add atomically adds delta to x and returns the new value.
func (x *Int64) Add(delta int64) (new int64) {
	x.shared()
	prev := x.v
	new = addInt64(&x.v, delta)
	x.written(prev)
	return
}

// And atomically performs a bitwise AND operation on x using the bitmask
// provided as mask and returns the old value.
func (x *Int64) And(mask int64) (old int64) {
	x.shared()
	prev := x.v
	old = andInt64(&x.v, mask)
	x.written(prev)
	return
}

// Or atomically performs a bitwise OR operation on x using the bitmask
// provided as mask and returns the old value.
func (x *Int64) Or(mask int64) (old int64) {
	x.shared()
	prev := x.v
	old = orInt64(&x.v, mask)
	x.written(prev)
	return
}

// An Uint32 is an atomic uint32. The zero value is zero.
type Uint32 struct {
	v uint32
}

// shared: with --go-modular, x has the value that other goroutines may
// have stored.
func (x *Uint32) shared() {
	if rt.Modular() {
		rt.AtomicHavoc(unsafe.Pointer(&x.v), unsafe.Sizeof(x.v))
	}
}

// written: with --go-modular, a write of x, which was old, satisfies x's
// invariant (cprover.AtomicInvariant), if it has one.
func (x *Uint32) written(old uint32) {
	if rt.Modular() {
		rt.AtomicWritten(unsafe.Pointer(&x.v), unsafe.Pointer(&old))
	}
}

// Load atomically loads and returns the value stored in x.
func (x *Uint32) Load() uint32 {
	x.shared()
	return loadUint32(&x.v)
}

// Store atomically stores val into x.
func (x *Uint32) Store(val uint32) {
	x.shared()
	prev := x.v
	storeUint32(&x.v, val)
	x.written(prev)
}

// Swap atomically stores new into x and returns the previous value.
func (x *Uint32) Swap(new uint32) (old uint32) {
	x.shared()
	prev := x.v
	old = swapUint32(&x.v, new)
	x.written(prev)
	return
}

// CompareAndSwap executes the compare-and-swap operation for x.
func (x *Uint32) CompareAndSwap(old, new uint32) (swapped bool) {
	x.shared()
	prev := x.v
	swapped = compareAndSwapUint32(&x.v, old, new)
	x.written(prev)
	return
}

// Add atomically adds delta to x and returns the new value.
func (x *Uint32) Add(delta uint32) (new uint32) {
	x.shared()
	prev := x.v
	new = addUint32(&x.v, delta)
	x.written(prev)
	return
}

// And atomically performs a bitwise AND operation on x using the bitmask
// provided as mask and returns the old value.
func (x *Uint32) And(mask uint32) (old uint32) {
	x.shared()
	prev := x.v
	old = andUint32(&x.v, mask)
	x.written(prev)
	return
}

// Or atomically performs a bitwise OR operation on x using the bitmask
// provided as mask and returns the old value.
func (x *Uint32) Or(mask uint32) (old uint32) {
	x.shared()
	prev := x.v
	old = orUint32(&x.v, mask)
	x.written(prev)
	return
}

// An Uint64 is an atomic uint64. The zero value is zero.
type Uint64 struct {
	v uint64
}

// shared: with --go-modular, x has the value that other goroutines may
// have stored.
func (x *Uint64) shared() {
	if rt.Modular() {
		rt.AtomicHavoc(unsafe.Pointer(&x.v), unsafe.Sizeof(x.v))
	}
}

// written: with --go-modular, a write of x, which was old, satisfies x's
// invariant (cprover.AtomicInvariant), if it has one.
func (x *Uint64) written(old uint64) {
	if rt.Modular() {
		rt.AtomicWritten(unsafe.Pointer(&x.v), unsafe.Pointer(&old))
	}
}

// Load atomically loads and returns the value stored in x.
func (x *Uint64) Load() uint64 {
	x.shared()
	return loadUint64(&x.v)
}

// Store atomically stores val into x.
func (x *Uint64) Store(val uint64) {
	x.shared()
	prev := x.v
	storeUint64(&x.v, val)
	x.written(prev)
}

// Swap atomically stores new into x and returns the previous value.
func (x *Uint64) Swap(new uint64) (old uint64) {
	x.shared()
	prev := x.v
	old = swapUint64(&x.v, new)
	x.written(prev)
	return
}

// CompareAndSwap executes the compare-and-swap operation for x.
func (x *Uint64) CompareAndSwap(old, new uint64) (swapped bool) {
	x.shared()
	prev := x.v
	swapped = compareAndSwapUint64(&x.v, old, new)
	x.written(prev)
	return
}

// Add atomically adds delta to x and returns the new value.
func (x *Uint64) Add(delta uint64) (new uint64) {
	x.shared()
	prev := x.v
	new = addUint64(&x.v, delta)
	x.written(prev)
	return
}

// And atomically performs a bitwise AND operation on x using the bitmask
// provided as mask and returns the old value.
func (x *Uint64) And(mask uint64) (old uint64) {
	x.shared()
	prev := x.v
	old = andUint64(&x.v, mask)
	x.written(prev)
	return
}

// Or atomically performs a bitwise OR operation on x using the bitmask
// provided as mask and returns the old value.
func (x *Uint64) Or(mask uint64) (old uint64) {
	x.shared()
	prev := x.v
	old = orUint64(&x.v, mask)
	x.written(prev)
	return
}

// An Uintptr is an atomic uintptr. The zero value is zero.
type Uintptr struct {
	v uintptr
}

// shared: with --go-modular, x has the value that other goroutines may
// have stored.
func (x *Uintptr) shared() {
	if rt.Modular() {
		rt.AtomicHavoc(unsafe.Pointer(&x.v), unsafe.Sizeof(x.v))
	}
}

// written: with --go-modular, a write of x, which was old, satisfies x's
// invariant (cprover.AtomicInvariant), if it has one.
func (x *Uintptr) written(old uintptr) {
	if rt.Modular() {
		rt.AtomicWritten(unsafe.Pointer(&x.v), unsafe.Pointer(&old))
	}
}

// Load atomically loads and returns the value stored in x.
func (x *Uintptr) Load() uintptr {
	x.shared()
	return loadUintptr(&x.v)
}

// Store atomically stores val into x.
func (x *Uintptr) Store(val uintptr) {
	x.shared()
	prev := x.v
	storeUintptr(&x.v, val)
	x.written(prev)
}

// Swap atomically stores new into x and returns the previous value.
func (x *Uintptr) Swap(new uintptr) (old uintptr) {
	x.shared()
	prev := x.v
	old = swapUintptr(&x.v, new)
	x.written(prev)
	return
}

// CompareAndSwap executes the compare-and-swap operation for x.
func (x *Uintptr) CompareAndSwap(old, new uintptr) (swapped bool) {
	x.shared()
	prev := x.v
	swapped = compareAndSwapUintptr(&x.v, old, new)
	x.written(prev)
	return
}

// Add atomically adds delta to x and returns the new value.
func (x *Uintptr) Add(delta uintptr) (new uintptr) {
	x.shared()
	prev := x.v
	new = addUintptr(&x.v, delta)
	x.written(prev)
	return
}

// And atomically performs a bitwise AND operation on x using the bitmask
// provided as mask and returns the old value.
func (x *Uintptr) And(mask uintptr) (old uintptr) {
	x.shared()
	prev := x.v
	old = andUintptr(&x.v, mask)
	x.written(prev)
	return
}

// Or atomically performs a bitwise OR operation on x using the bitmask
// provided as mask and returns the old value.
func (x *Uintptr) Or(mask uintptr) (old uintptr) {
	x.shared()
	prev := x.v
	old = orUintptr(&x.v, mask)
	x.written(prev)
	return
}
