package main

type adder interface {
	//@ ensures r >= k
	add(k int) (r int)
}

type own struct{}

//@ ensures r > k
func (own) add(k int) (r int) { return k + 1 }

type unnamed struct{}

func (unnamed) add(int) int { return 0 }

func main() {
	var a adder = own{}
	_ = a.add(1)
	a = unnamed{}
	_ = a.add(1)
}
