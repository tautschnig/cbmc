package main

import "cprover"

type pool struct{ slots [4]int }

func (p *pool) run(slot int) {
	cprover.Requires(0 <= slot && slot < 4)
	_ = slot
}

func main() {
	p := &pool{}
	go p.run(7) // violates run's precondition
}
