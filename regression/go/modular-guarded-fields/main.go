package main

import (
	"cprover"
	"errors"
	"sync"
)

// written only by the package's initialisation: immutable
var errFull = errors.New("full")

type limiter struct {
	max      int // configuration: immutable after construction
	mu       sync.Mutex
	inFlight int   // guarded by mu
	stats    stats // guarded by mu
}

type stats struct{ acquired, rejected int }

// through a pointer to a guarded field
func (s *stats) count(ok bool) {
	if ok {
		s.acquired++
	} else {
		s.rejected++
	}
}

func newLimiter(max int) *limiter {
	l := &limiter{max: max}
	cprover.LockInvariant(&l.mu,
		func() bool { return 0 <= l.inFlight && l.inFlight <= l.max },
		&l.inFlight, &l.stats)
	cprover.Freeze(l) // the rest: max, and the mutex itself
	return l
}

func (l *limiter) acquire() error {
	l.mu.Lock()
	defer l.mu.Unlock()
	if l.inFlight >= l.max {
		l.stats.count(false)
		return errFull
	}
	l.inFlight++
	l.stats.count(true)
	return nil
}

func (l *limiter) release() {
	l.mu.Lock()
	defer l.mu.Unlock()
	if l.inFlight > 0 {
		l.inFlight--
	}
}

func main() {
	l := newLimiter(2)
	if err := l.acquire(); err == nil {
		l.release()
	} else {
		_ = err.Error()
	}
}
