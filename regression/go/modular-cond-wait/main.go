package main

import (
	"cprover"
	"sync"
)

type queue struct {
	mu   sync.Mutex
	cond *sync.Cond
	n    int
}

func consumer(q *queue) {
	q.mu.Lock()
	q.cond.Wait()
	cprover.Assert(false, "reachable after Wait")
	q.mu.Unlock()
}

func main() {
	q := &queue{}
	q.cond = sync.NewCond(&q.mu)
	cprover.LockInvariant(&q.mu, func() bool { return q.n >= 0 }, &q.n)
	consumer(q)
}
