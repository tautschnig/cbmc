package main

import (
	"cprover"
	"sync"
)

var mu sync.Mutex
var balance int // protected by mu: balance >= 0

func deposit(n int) {
	cprover.Assume(n >= 0 && n < 1000)
	mu.Lock()
	if balance <= 1000000-n {
		balance += n
	}
	mu.Unlock()
}

func withdraw(n int) bool {
	cprover.Assume(n >= 0)
	mu.Lock()
	defer mu.Unlock()
	if balance >= n {
		balance -= n
		return true
	}
	return false
}

func main() {
	cprover.LockInvariant(&mu, func() bool { return balance >= 0 && balance < 1000000 }, &balance)
	// each goroutine's function alone: no go statements
	if cprover.Nondet[bool]() {
		deposit(cprover.Nondet[int]())
	} else {
		withdraw(cprover.Nondet[int]())
	}
}
