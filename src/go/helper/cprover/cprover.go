// Package cprover provides verification primitives for CBMC's Go front-end.
//
// Programs import it as "cprover". The CBMC Go front-end recognises calls to
// these functions and replaces them with the corresponding CBMC primitives;
// the bodies below are what a program gets when it is compiled and run with
// the regular Go toolchain instead (for example, as part of its own tests).
package cprover

// Assert checks that cond holds. CBMC reports a property, described by
// description (which must be a constant string), that fails if cond can be
// false. When run with the Go toolchain, a false cond panics.
func Assert(cond bool, description string) {
	if !cond {
		panic("assertion failed: " + description)
	}
}

// Candidate(c) reports whether the candidate invariant c (a constant
// string), which an assumption and an assertion of the program guard as
// !Candidate(c) || ..., is kept: CBMC decides which candidates hold
// together (Houdini), and drops the others. The annotations that
// cbmc-go-helper -infer generates use it. When run with the Go toolchain,
// it reports true.
func Candidate(c string) bool { return true }

// Assume restricts verification to executions in which cond holds. When run
// with the Go toolchain, a false cond panics.
func Assume(cond bool) {
	if !cond {
		panic("assumption violated")
	}
}

// Nondet returns an arbitrary value of type T: CBMC considers every value
// of T. When run with the Go toolchain, it returns the zero value of T.
func Nondet[T any]() T {
	var zero T
	return zero
}

// Requires states a precondition of the function whose body starts with
// it (with other calls of Requires and Ensures): CBMC checks it at calls
// (with --replace-call-with-contract) and assumes it when it checks the
// function (with --enforce-contract). It must be side-effect free. When
// run with the Go toolchain, a false cond panics.
func Requires(cond bool) {
	if !cond {
		panic("precondition violated")
	}
}

// Ensures states a postcondition of the function whose body starts with
// it: CBMC checks it when the function returns (with --enforce-contract)
// and assumes it at calls (with --replace-call-with-contract). Named
// results denote the values returned; Old(x) the value of x on entry.
// When run with the Go toolchain, it has no effect.
func Ensures(cond bool) {}

// Old is, in the argument of Ensures, the value of x on entry to the
// function. When run with the Go toolchain, it returns x.
func Old[T any](x T) T {
	return x
}

// Assigns states, in the first statements of a function (with Requires
// and Ensures), the objects that the function may write besides its own
// variables and the objects it allocates: for a pointer, the object it
// points to; for a slice, its elements. When run with the Go toolchain, it
// has no effect.
func Assigns(targets ...any) {}

// Invariant states, as one of the first statements of the body of a for
// loop with a condition, an invariant of the loop: it holds before the
// condition is evaluated, on entry and after each iteration. CBMC checks
// and uses it with --apply-loop-contracts. When run with the Go
// toolchain, it has no effect.
func Invariant(cond bool) {}

// Decreases states, with Invariant, a measure of the loop, which each
// iteration decreases: the loop terminates. When run with the Go
// toolchain, it has no effect.
func Decreases(measure int) {}

// LockInvariant declares that the mutex m (a *sync.Mutex) protects the
// objects that the pointers protected point to (at most 4), with the
// invariant inv: CBMC checks that inv holds now and at each m.Unlock(), and
// assumes it after each m.Lock(). With --go-modular, the protected objects
// get arbitrary values there (other goroutines may have changed them while
// they held m): a goroutine's function can then be verified alone, without
// the others. The protected objects are owned by m (see Own): CBMC checks
// that they are only accessed with m held. A field written &x.f in the
// call protects only that part of x's object (the rest keeps its owner:
// see Freeze). When run with the Go toolchain, it has no effect.
func LockInvariant(m any, inv func() bool, protected ...any) {}

// LockInvariantCheck(m, check): the next LockInvariant of m is checked by
// calling check (which asserts the conjuncts of the invariant one by one,
// as for the candidates that cbmc-go-helper -infer generates) rather than
// by asserting the invariant. When run with the Go toolchain, it has no
// effect.
func LockInvariantCheck(m any, check func()) {}

// Ownership: CBMC checks each access of the program to an object that a
// goroutine or a mutex owns: the goroutine must own it, or hold the mutex.
// Own(p): the current goroutine owns *p (it must not be owned by another
// goroutine or a mutex); Share(p): *p is no longer checked; Give(p, m):
// the mutex m (a *sync.Mutex) owns *p, which the goroutine owned; Take(p,
// m): the goroutine, which holds m, takes *p from m. The objects of
// LockInvariant are owned by their mutex. When run with the Go toolchain,
// they have no effect.
func Own(p any)     {}
func Share(p any)   {}
func Give(p, m any) {}
func Take(p, m any) {}

// Freeze(p): *p, which the goroutine owns, is immutable from now on:
// every goroutine may read it, and a write is reported. For an object
// with fields that a lock invariant protects, the rest of the object
// (such as a configuration, and the mutex itself). When run with the Go
// toolchain, it has no effect.
func Freeze(p any) {}

// Atomic(p): *p (a variable, or a field such as &x.f), which the
// goroutine owns or nobody owns, is accessed with the functions of
// sync/atomic only from now on: with --go-modular, each of them starts
// from a value that other goroutines may have stored, and any other
// access is reported. The functions of sync/atomic on a variable that the
// goroutine owns (or a mutex it holds) are ordinary accesses. When run
// with the Go toolchain, it has no effect.
func Atomic(p any) {}

// AtomicInvariant(p, inv): the atomic variable *p (accessed with the
// functions of sync/atomic, or of an atomic type such as atomic.Int64,
// whose value is then the integer, or bool for atomic.Bool), with inv a
// func(old, new V) bool for its value type V, changes only as
// inv(old, new) allows, which must be reflexive and transitive (such as old <= new for
// a counter that only grows): each atomic write asserts it, and, with
// --go-modular, a value that other goroutines may have stored satisfies
// it from the value that the goroutine saw last. When run with the Go
// toolchain, it has no effect.
func AtomicInvariant(p any, inv any) {}

// AtomicDone(p): the goroutines that accessed *p (of Atomic) are done (it
// waited for them): *p is the goroutine's again, with the value that they
// stored. When run with the Go toolchain, it has no effect.
func AtomicDone(p any) {}

// Environment is the body of the environment of an abstract goroutine
// (--go-abstract-goroutine, which generates the calls): it acts as any
// goroutine that keeps the lock invariants. When run with the Go
// toolchain, it has no effect.
func Environment() {}

// GiveElement(&s[i], &wg): the goroutine gives the element s[i], which it
// owns, to the goroutine that it starts next, which takes it with
// TakeElement(&s[i]) and calls wg.Done when it is done; after wg.Wait(),
// the element is the goroutine's again, with the value that the other
// goroutine wrote (with --go-modular: an arbitrary value). When run with
// the Go toolchain, they have no effect.
func GiveElement(p any, wg any) {}
func TakeElement(p any)         {}

// ChanInvariant declares the invariant inv (a func(T) bool) of the values
// sent on the channel ch (a chan T): CBMC checks it at each send, and,
// with --go-modular (where the other goroutines do not run), a receive
// yields an arbitrary value that satisfies it. When run with the Go
// toolchain, it has no effect.
func ChanInvariant(ch any, inv any) {}

// Release(p): *p, which the goroutine owns, is in flight (for example to
// a goroutine it starts); Acquire(p): the goroutine owns *p, in flight.
// OwnedBy(p, m) and Owned(p), for invariants: whether the mutex m, or the
// goroutine, owns *p. LockTransfers(m, p, ...): other goroutines, while
// they hold m, may change the owners of *p, ... (with --go-modular, after
// m.Lock(), an object the goroutine does not own has an arbitrary owner
// other than the goroutine). When run with the Go toolchain, Release,
// Acquire and LockTransfers have no effect, and OwnedBy and Owned report
// true.
func Release(p any)                       {}
func Acquire(p any)                       {}
func OwnedBy(p, m any) bool               { return true }
func Owned(p any) bool                    { return true }
func LockTransfers(m any, objects ...any) {}

// GiveTo(p, ch): the channel ch owns *p, which the goroutine owned (and
// sends, with a value that refers to it); TakeFrom(p, ch): the goroutine,
// which received the value, takes *p from ch. With an invariant of ch
// such as cprover.OwnedBy(v, ch), a goroutine verified alone
// (--go-modular) receives values whose objects ch owns. When run with the
// Go toolchain, they have no effect.
func GiveTo(p, ch any)   {}
func TakeFrom(p, ch any) {}
