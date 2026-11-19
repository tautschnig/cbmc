package main

type job struct{ n int }

func producer(ch chan *job) {
	j := &job{n: 1}
	ch <- j
	j.n = 5 // still writes it after the send: a race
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
