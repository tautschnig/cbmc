package main

import "sync/atomic"

type stats struct {
	requests int64
}

func (s *stats) handle() {
	atomic.AddInt64(&s.requests, 1)
}

func (s *stats) reset() {
	s.requests = 0 // not atomic
}

func main() {
	s := &stats{}
	go s.handle()
	s.reset()
}
