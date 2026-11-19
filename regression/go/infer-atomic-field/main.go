package main

import (
	"sync"
	"sync/atomic"
)

type server struct {
	mu       sync.Mutex
	sessions int
	requests int64
}

func (s *server) handle() {
	atomic.AddInt64(&s.requests, 1)
	s.mu.Lock()
	s.sessions++
	s.mu.Unlock()
}

func main() {
	s := &server{}
	go s.handle()
	s.handle()
}
