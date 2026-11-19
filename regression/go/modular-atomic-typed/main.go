package main

import (
	"cprover"
	"sync/atomic"
)

type stats struct {
	hits atomic.Int64
	open atomic.Bool
}

func worker(s *stats) {
	if s.open.Load() {
		n := s.hits.Add(1)
		cprover.Assert(n > 0, "positive after an increment")
	}
}

func main() {
	s := &stats{}
	s.open.Store(true)
	go worker(s)
	worker(s)
}
