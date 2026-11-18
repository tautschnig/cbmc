package main

type adder interface {
	//@ ensures r >= k
	add(k int) (r int)
}

type unnamed struct{}

func (unnamed) add(int) int { return 0 }

func main() {
	var a adder = unnamed{}
	_ = a.add(1)
}
