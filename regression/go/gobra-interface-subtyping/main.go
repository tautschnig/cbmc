package main

type adder interface {
	//@ requires 0 <= k && k < 100
	//@ ensures r >= k
	add(k int) (r int)
}

// a weaker precondition, a stronger postcondition: a behavioural subtype
type twice struct{}

//@ requires n >= 0 && n < 1000
//@ ensures s == 2*n
func (twice) add(n int) (s int) { return 2 * n }

// a stronger precondition: not a behavioural subtype
type big struct{}

//@ requires n >= 10 && n < 1000
//@ ensures s == n
func (big) add(n int) (s int) { return n }

// a weaker postcondition: not a behavioural subtype
type zero struct{}

//@ requires n >= 0 && n < 100
//@ ensures s >= 0
func (zero) add(n int) (s int) { return 0 }

func main() {
	var a adder = twice{}
	_ = a.add(3)
	a = big{}
	_ = a.add(30)
	a = zero{}
	_ = a.add(3)
}
