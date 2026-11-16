package main

// Larger than 16,384 bits: the array theory represents the keys.
type BigKey [300]*int

func main() {
	m := make(map[BigKey]int)
	var k BigKey
	ch := make(chan bool, 1)
	go func() {
		m[k] = 1
		ch <- true
	}()
	k[299] = new(int)
	<-ch
}
