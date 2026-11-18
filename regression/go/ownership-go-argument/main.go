package main

import "cprover"

type job struct{ n int }

func worker(j *job, done chan bool) {
	cprover.Acquire(j)
	j.n++
	done <- true
}

func main() {
	done := make(chan bool, 1)
	j := &job{}
	cprover.Own(j)
	j.n = 1
	cprover.Release(j)
	go worker(j, done)
	<-done
}
