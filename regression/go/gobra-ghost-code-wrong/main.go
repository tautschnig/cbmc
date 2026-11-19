package main

/*@
ghost
decreases
pure func double(x int) int {
	return 2 * x
}
@*/

//@ ghost var calls int

//@ requires 0 <= n && n < 1000 && k >= 0
//@ requires acc(&calls)
//@ ensures res == double(n) + 1
//@ ensures calls == old(calls) + k
func scale(n int /*@, ghost k int @*/) (res int) {
	//@ ghost calls += k
	return 2 * n
}

func main() {
	r := scale(3 /*@, 1 @*/)
	//@ assert r == double(3)
}
