package main

type job struct{ n int }

func producer(ch chan *job) {
	j := &job{n: 1}
	ch <- j // hands j over: the producer does not touch it afterwards
}

func consumer(ch chan *job) {
	j := <-ch
	j.n++
}

func main() {
	ch := make(chan *job, 1)
	go producer(ch)
	go consumer(ch)
}
