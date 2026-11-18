package main

type box struct{ n int }

func worker(b *box) { b.n = 1 }

func main() {
	b := &box{}
	go worker(b) // b is not handed over: main and the goroutine both access it
	b.n = 2
}
