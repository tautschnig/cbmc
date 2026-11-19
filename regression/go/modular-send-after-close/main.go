package main

func closer(ch chan int) {
	close(ch)
}

func sender(ch chan int) {
	ch <- 1
}

func main() {
	ch := make(chan int, 1)
	go closer(ch)
	go sender(ch)
}
