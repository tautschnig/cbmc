package main

import (
	"cprover"
	"sync"
)

type account struct {
	mu      sync.Mutex
	balance int
}

func deposit(a *account, amount int, wg *sync.WaitGroup) {
	cprover.Requires(amount > 0 && amount < 100)
	defer wg.Done()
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
	var wg sync.WaitGroup
	wg.Add(1)
	go deposit(a, 5, &wg)
	a.mu.Lock()
	cprover.Assert(a.balance >= 0, "the balance is not negative")
	a.mu.Unlock()
	wg.Wait()
	a.mu.Lock()
	cprover.Assert(a.balance == 0, "the abstract goroutine changes the balance")
	a.mu.Unlock()
}
