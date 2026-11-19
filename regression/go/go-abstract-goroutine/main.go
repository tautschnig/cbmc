package main

import (
	"cprover"
	"sync"
)

type account struct {
	mu      sync.Mutex
	balance int
}

func deposit(a *account, amount int) {
	cprover.Requires(amount > 0 && amount < 100)
	a.mu.Lock()
	if a.balance < 1000 {
		a.balance += amount
	}
	a.mu.Unlock()
}

func main() {
	a := &account{}
	cprover.LockInvariant(&a.mu, func() bool { return a.balance >= 0 },
		&a.balance)
	go deposit(a, 5)
	a.mu.Lock()
	cprover.Assert(a.balance >= 0, "the balance is not negative")
	cprover.Assert(a.balance == 0, "the other goroutine changes the balance")
	a.mu.Unlock()
}
