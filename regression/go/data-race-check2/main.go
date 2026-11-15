// --data-race-check: gc's race detector takes a close of a channel as a
// write of it and a send as a read (runtime/chan.go), so an unordered close
// and send race; a receive does not.
package main

func main() {
	c := make(chan int, 1)
	go func() {
		c <- 1
	}()
	close(c)
}
