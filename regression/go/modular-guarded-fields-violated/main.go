package main

import (
	"cprover"
	"sync"
)

type limiter struct {
	max      int
	mu       sync.Mutex
	inFlight int
	stats    stats
}

type stats struct{ acquired, rejected int }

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
	cprover.Freeze(l)
	return l
}

// release without the check of inFlight > 0
func (l *limiter) release() {
	l.mu.Lock()
	defer l.mu.Unlock()
	l.inFlight--
}

// reads inFlight without the mutex
func (l *limiter) busy() bool { return l.inFlight > 0 }

// counts without the mutex (through a pointer to the field)
func (l *limiter) note() { l.stats.count(true) }

// writes the configuration
func (l *limiter) resize(max int) { l.max = max }

func main() {
	l := newLimiter(2)
	switch cprover.Nondet[int]() {
	case 0:
		l.release()
	case 1:
		_ = l.busy()
	case 2:
		l.resize(3)
	case 3:
		l.note()
	}
}
