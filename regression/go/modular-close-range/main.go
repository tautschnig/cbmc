package main

import "cprover"

func producer(ch chan int) {
	for i := 0; i < 2; i++ {
		ch <- i
	}
	close(ch)
}

func consumer(ch chan int, done chan bool) {
	count := 0
	for range ch {
		count++
	}
	cprover.Assert(count >= 0, "count is local")
	done <- true
}

func main() {
	ch := make(chan int, 2)
	done := make(chan bool, 1)
	go producer(ch)
	go consumer(ch, done)
	<-done
}
