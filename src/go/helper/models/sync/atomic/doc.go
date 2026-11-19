// Copyright 2011 The Go Authors. All rights reserved.
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file of the Go distribution.
// Changes for CBMC's Go front-end: each operation is an atomic section of
// the front-end; the documentation is shortened. With --go-modular, each
// function checks its access (rt.AtomicAccess, see cprover.Atomic); the
// methods of the atomic types call the unchecked versions (such as
// addInt32), as only they access their values.

// Package atomic models the standard library's package sync/atomic
// (go1.27): the functions on integers and on unsafe.Pointer, and the types
// Bool, Int32, Int64, Uint32, Uint64, Uintptr, Pointer and Value.
// Operations are sequentially consistent, as the Go memory model specifies
// for them.
package atomic

import (
	"cprover/rt"
	"unsafe"
)

// SwapInt32 atomically stores new into *addr and returns the previous *addr
// value.
func SwapInt32(addr *int32, new int32) (old int32) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return swapInt32(addr, new)
}

func swapInt32(addr *int32, new int32) (old int32) {
	_ = *addr // a nil addr panics outside the atomic section
	rt.AtomicBegin()
	old = *addr
	*addr = new
	rt.AtomicEnd()
	return
}

// CompareAndSwapInt32 executes the compare-and-swap operation for a int32
// value.
func CompareAndSwapInt32(addr *int32, old, new int32) (swapped bool) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return compareAndSwapInt32(addr, old, new)
}

func compareAndSwapInt32(addr *int32, old, new int32) (swapped bool) {
	_ = *addr
	rt.AtomicBegin()
	if *addr == old {
		*addr = new
		swapped = true
	}
	rt.AtomicEnd()
	return
}

// AddInt32 atomically adds delta to *addr and returns the new value.
func AddInt32(addr *int32, delta int32) (new int32) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return addInt32(addr, delta)
}

func addInt32(addr *int32, delta int32) (new int32) {
	_ = *addr
	rt.AtomicBegin()
	*addr += delta
	new = *addr
	rt.AtomicEnd()
	return
}

// AndInt32 atomically performs a bitwise AND operation on *addr using the
// bitmask provided as mask and returns the old value.
func AndInt32(addr *int32, mask int32) (old int32) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return andInt32(addr, mask)
}

func andInt32(addr *int32, mask int32) (old int32) {
	_ = *addr
	rt.AtomicBegin()
	old = *addr
	*addr = old & mask
	rt.AtomicEnd()
	return
}

// OrInt32 atomically performs a bitwise OR operation on *addr using the
// bitmask provided as mask and returns the old value.
func OrInt32(addr *int32, mask int32) (old int32) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return orInt32(addr, mask)
}

func orInt32(addr *int32, mask int32) (old int32) {
	_ = *addr
	rt.AtomicBegin()
	old = *addr
	*addr = old | mask
	rt.AtomicEnd()
	return
}

// LoadInt32 atomically loads *addr.
func LoadInt32(addr *int32) (val int32) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), false)
	return loadInt32(addr)
}

func loadInt32(addr *int32) (val int32) {
	_ = *addr
	rt.AtomicBegin()
	val = *addr
	rt.AtomicEnd()
	return
}

// StoreInt32 atomically stores val into *addr.
func StoreInt32(addr *int32, val int32) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	storeInt32(addr, val)
}

func storeInt32(addr *int32, val int32) {
	_ = *addr
	rt.AtomicBegin()
	*addr = val
	rt.AtomicEnd()
}

// SwapInt64 atomically stores new into *addr and returns the previous *addr
// value.
func SwapInt64(addr *int64, new int64) (old int64) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return swapInt64(addr, new)
}

func swapInt64(addr *int64, new int64) (old int64) {
	_ = *addr // a nil addr panics outside the atomic section
	rt.AtomicBegin()
	old = *addr
	*addr = new
	rt.AtomicEnd()
	return
}

// CompareAndSwapInt64 executes the compare-and-swap operation for a int64
// value.
func CompareAndSwapInt64(addr *int64, old, new int64) (swapped bool) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return compareAndSwapInt64(addr, old, new)
}

func compareAndSwapInt64(addr *int64, old, new int64) (swapped bool) {
	_ = *addr
	rt.AtomicBegin()
	if *addr == old {
		*addr = new
		swapped = true
	}
	rt.AtomicEnd()
	return
}

// AddInt64 atomically adds delta to *addr and returns the new value.
func AddInt64(addr *int64, delta int64) (new int64) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return addInt64(addr, delta)
}

func addInt64(addr *int64, delta int64) (new int64) {
	_ = *addr
	rt.AtomicBegin()
	*addr += delta
	new = *addr
	rt.AtomicEnd()
	return
}

// AndInt64 atomically performs a bitwise AND operation on *addr using the
// bitmask provided as mask and returns the old value.
func AndInt64(addr *int64, mask int64) (old int64) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return andInt64(addr, mask)
}

func andInt64(addr *int64, mask int64) (old int64) {
	_ = *addr
	rt.AtomicBegin()
	old = *addr
	*addr = old & mask
	rt.AtomicEnd()
	return
}

// OrInt64 atomically performs a bitwise OR operation on *addr using the
// bitmask provided as mask and returns the old value.
func OrInt64(addr *int64, mask int64) (old int64) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return orInt64(addr, mask)
}

func orInt64(addr *int64, mask int64) (old int64) {
	_ = *addr
	rt.AtomicBegin()
	old = *addr
	*addr = old | mask
	rt.AtomicEnd()
	return
}

// LoadInt64 atomically loads *addr.
func LoadInt64(addr *int64) (val int64) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), false)
	return loadInt64(addr)
}

func loadInt64(addr *int64) (val int64) {
	_ = *addr
	rt.AtomicBegin()
	val = *addr
	rt.AtomicEnd()
	return
}

// StoreInt64 atomically stores val into *addr.
func StoreInt64(addr *int64, val int64) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	storeInt64(addr, val)
}

func storeInt64(addr *int64, val int64) {
	_ = *addr
	rt.AtomicBegin()
	*addr = val
	rt.AtomicEnd()
}

// SwapUint32 atomically stores new into *addr and returns the previous *addr
// value.
func SwapUint32(addr *uint32, new uint32) (old uint32) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return swapUint32(addr, new)
}

func swapUint32(addr *uint32, new uint32) (old uint32) {
	_ = *addr // a nil addr panics outside the atomic section
	rt.AtomicBegin()
	old = *addr
	*addr = new
	rt.AtomicEnd()
	return
}

// CompareAndSwapUint32 executes the compare-and-swap operation for a uint32
// value.
func CompareAndSwapUint32(addr *uint32, old, new uint32) (swapped bool) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return compareAndSwapUint32(addr, old, new)
}

func compareAndSwapUint32(addr *uint32, old, new uint32) (swapped bool) {
	_ = *addr
	rt.AtomicBegin()
	if *addr == old {
		*addr = new
		swapped = true
	}
	rt.AtomicEnd()
	return
}

// AddUint32 atomically adds delta to *addr and returns the new value.
func AddUint32(addr *uint32, delta uint32) (new uint32) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return addUint32(addr, delta)
}

func addUint32(addr *uint32, delta uint32) (new uint32) {
	_ = *addr
	rt.AtomicBegin()
	*addr += delta
	new = *addr
	rt.AtomicEnd()
	return
}

// AndUint32 atomically performs a bitwise AND operation on *addr using the
// bitmask provided as mask and returns the old value.
func AndUint32(addr *uint32, mask uint32) (old uint32) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return andUint32(addr, mask)
}

func andUint32(addr *uint32, mask uint32) (old uint32) {
	_ = *addr
	rt.AtomicBegin()
	old = *addr
	*addr = old & mask
	rt.AtomicEnd()
	return
}

// OrUint32 atomically performs a bitwise OR operation on *addr using the
// bitmask provided as mask and returns the old value.
func OrUint32(addr *uint32, mask uint32) (old uint32) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return orUint32(addr, mask)
}

func orUint32(addr *uint32, mask uint32) (old uint32) {
	_ = *addr
	rt.AtomicBegin()
	old = *addr
	*addr = old | mask
	rt.AtomicEnd()
	return
}

// LoadUint32 atomically loads *addr.
func LoadUint32(addr *uint32) (val uint32) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), false)
	return loadUint32(addr)
}

func loadUint32(addr *uint32) (val uint32) {
	_ = *addr
	rt.AtomicBegin()
	val = *addr
	rt.AtomicEnd()
	return
}

// StoreUint32 atomically stores val into *addr.
func StoreUint32(addr *uint32, val uint32) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	storeUint32(addr, val)
}

func storeUint32(addr *uint32, val uint32) {
	_ = *addr
	rt.AtomicBegin()
	*addr = val
	rt.AtomicEnd()
}

// SwapUint64 atomically stores new into *addr and returns the previous *addr
// value.
func SwapUint64(addr *uint64, new uint64) (old uint64) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return swapUint64(addr, new)
}

func swapUint64(addr *uint64, new uint64) (old uint64) {
	_ = *addr // a nil addr panics outside the atomic section
	rt.AtomicBegin()
	old = *addr
	*addr = new
	rt.AtomicEnd()
	return
}

// CompareAndSwapUint64 executes the compare-and-swap operation for a uint64
// value.
func CompareAndSwapUint64(addr *uint64, old, new uint64) (swapped bool) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return compareAndSwapUint64(addr, old, new)
}

func compareAndSwapUint64(addr *uint64, old, new uint64) (swapped bool) {
	_ = *addr
	rt.AtomicBegin()
	if *addr == old {
		*addr = new
		swapped = true
	}
	rt.AtomicEnd()
	return
}

// AddUint64 atomically adds delta to *addr and returns the new value.
func AddUint64(addr *uint64, delta uint64) (new uint64) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return addUint64(addr, delta)
}

func addUint64(addr *uint64, delta uint64) (new uint64) {
	_ = *addr
	rt.AtomicBegin()
	*addr += delta
	new = *addr
	rt.AtomicEnd()
	return
}

// AndUint64 atomically performs a bitwise AND operation on *addr using the
// bitmask provided as mask and returns the old value.
func AndUint64(addr *uint64, mask uint64) (old uint64) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return andUint64(addr, mask)
}

func andUint64(addr *uint64, mask uint64) (old uint64) {
	_ = *addr
	rt.AtomicBegin()
	old = *addr
	*addr = old & mask
	rt.AtomicEnd()
	return
}

// OrUint64 atomically performs a bitwise OR operation on *addr using the
// bitmask provided as mask and returns the old value.
func OrUint64(addr *uint64, mask uint64) (old uint64) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return orUint64(addr, mask)
}

func orUint64(addr *uint64, mask uint64) (old uint64) {
	_ = *addr
	rt.AtomicBegin()
	old = *addr
	*addr = old | mask
	rt.AtomicEnd()
	return
}

// LoadUint64 atomically loads *addr.
func LoadUint64(addr *uint64) (val uint64) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), false)
	return loadUint64(addr)
}

func loadUint64(addr *uint64) (val uint64) {
	_ = *addr
	rt.AtomicBegin()
	val = *addr
	rt.AtomicEnd()
	return
}

// StoreUint64 atomically stores val into *addr.
func StoreUint64(addr *uint64, val uint64) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	storeUint64(addr, val)
}

func storeUint64(addr *uint64, val uint64) {
	_ = *addr
	rt.AtomicBegin()
	*addr = val
	rt.AtomicEnd()
}

// SwapUintptr atomically stores new into *addr and returns the previous *addr
// value.
func SwapUintptr(addr *uintptr, new uintptr) (old uintptr) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return swapUintptr(addr, new)
}

func swapUintptr(addr *uintptr, new uintptr) (old uintptr) {
	_ = *addr // a nil addr panics outside the atomic section
	rt.AtomicBegin()
	old = *addr
	*addr = new
	rt.AtomicEnd()
	return
}

// CompareAndSwapUintptr executes the compare-and-swap operation for a uintptr
// value.
func CompareAndSwapUintptr(addr *uintptr, old, new uintptr) (swapped bool) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return compareAndSwapUintptr(addr, old, new)
}

func compareAndSwapUintptr(addr *uintptr, old, new uintptr) (swapped bool) {
	_ = *addr
	rt.AtomicBegin()
	if *addr == old {
		*addr = new
		swapped = true
	}
	rt.AtomicEnd()
	return
}

// AddUintptr atomically adds delta to *addr and returns the new value.
func AddUintptr(addr *uintptr, delta uintptr) (new uintptr) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return addUintptr(addr, delta)
}

func addUintptr(addr *uintptr, delta uintptr) (new uintptr) {
	_ = *addr
	rt.AtomicBegin()
	*addr += delta
	new = *addr
	rt.AtomicEnd()
	return
}

// AndUintptr atomically performs a bitwise AND operation on *addr using the
// bitmask provided as mask and returns the old value.
func AndUintptr(addr *uintptr, mask uintptr) (old uintptr) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return andUintptr(addr, mask)
}

func andUintptr(addr *uintptr, mask uintptr) (old uintptr) {
	_ = *addr
	rt.AtomicBegin()
	old = *addr
	*addr = old & mask
	rt.AtomicEnd()
	return
}

// OrUintptr atomically performs a bitwise OR operation on *addr using the
// bitmask provided as mask and returns the old value.
func OrUintptr(addr *uintptr, mask uintptr) (old uintptr) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	return orUintptr(addr, mask)
}

func orUintptr(addr *uintptr, mask uintptr) (old uintptr) {
	_ = *addr
	rt.AtomicBegin()
	old = *addr
	*addr = old | mask
	rt.AtomicEnd()
	return
}

// LoadUintptr atomically loads *addr.
func LoadUintptr(addr *uintptr) (val uintptr) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), false)
	return loadUintptr(addr)
}

func loadUintptr(addr *uintptr) (val uintptr) {
	_ = *addr
	rt.AtomicBegin()
	val = *addr
	rt.AtomicEnd()
	return
}

// StoreUintptr atomically stores val into *addr.
func StoreUintptr(addr *uintptr, val uintptr) {
	rt.AtomicAccess(unsafe.Pointer(addr), unsafe.Sizeof(*addr), true)
	storeUintptr(addr, val)
}

func storeUintptr(addr *uintptr, val uintptr) {
	_ = *addr
	rt.AtomicBegin()
	*addr = val
	rt.AtomicEnd()
}

// SwapPointer atomically stores new into *addr and returns the previous
// *addr value.
func SwapPointer(addr *unsafe.Pointer, new unsafe.Pointer) (old unsafe.Pointer) {
	rt.AtomicPointerAccess(unsafe.Pointer(addr), true)
	rt.PublishPointer(unsafe.Pointer(addr), new)
	return swapPointer(addr, new)
}

func swapPointer(addr *unsafe.Pointer, new unsafe.Pointer) (old unsafe.Pointer) {
	_ = *addr
	rt.AtomicBegin()
	old = *addr
	*addr = new
	rt.AtomicEnd()
	return
}

// CompareAndSwapPointer executes the compare-and-swap operation for a
// unsafe.Pointer value.
func CompareAndSwapPointer(addr *unsafe.Pointer, old, new unsafe.Pointer) (swapped bool) {
	rt.AtomicPointerAccess(unsafe.Pointer(addr), true)
	swapped = compareAndSwapPointer(addr, old, new)
	if swapped {
		rt.PublishPointer(unsafe.Pointer(addr), new)
	}
	return
}

func compareAndSwapPointer(addr *unsafe.Pointer, old, new unsafe.Pointer) (swapped bool) {
	_ = *addr
	rt.AtomicBegin()
	if *addr == old {
		*addr = new
		swapped = true
	}
	rt.AtomicEnd()
	return
}

// LoadPointer atomically loads *addr.
func LoadPointer(addr *unsafe.Pointer) (val unsafe.Pointer) {
	rt.AtomicPointerAccess(unsafe.Pointer(addr), false)
	return loadPointer(addr)
}

func loadPointer(addr *unsafe.Pointer) (val unsafe.Pointer) {
	_ = *addr
	rt.AtomicBegin()
	val = *addr
	rt.AtomicEnd()
	return
}

// StorePointer atomically stores val into *addr.
func StorePointer(addr *unsafe.Pointer, val unsafe.Pointer) {
	rt.AtomicPointerAccess(unsafe.Pointer(addr), true)
	rt.PublishPointer(unsafe.Pointer(addr), val)
	storePointer(addr, val)
}

func storePointer(addr *unsafe.Pointer, val unsafe.Pointer) {
	_ = *addr
	rt.AtomicBegin()
	*addr = val
	rt.AtomicEnd()
}
