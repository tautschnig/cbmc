package main

import "cprover"

type job struct{ n int }

func producer(ch chan *job) {
	j := &job{n: 1}
	j.n = 2
	cprover.GiveTo(j, ch)
	ch <- j
	j.n = 3
}

func consumer(ch chan *job) int {
	j := <-ch
	cprover.TakeFrom(j, ch)
	j.n++
	return j.n
}

func main() {
	ch := make(chan *job, 1)
	cprover.ChanInvariant(ch, func(j *job) bool { return j != nil && cprover.OwnedBy(j, ch) })
	if cprover.Nondet[bool]() {
		producer(ch)
	} else {
		_ = consumer(ch)
	}
}
