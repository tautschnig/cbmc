package main

var total int

//@ requires n >= 0 && n < 1000
//@ requires acc(&total)
//@ ensures total == old(total) + n
//@ ensures n > 0 ==> total > old(total)
func add(n int) {
	total += n
}

//@ requires n >= 0
//@ ensures c == n
func count(n int) (c int) {
	//@ invariant 0 <= i && i <= n && c == i
	//@ decreases n - i
	for i := 0; i < n; i++ {
		c++
	}
	return c
}

func main() {
	add(5)
	_ = count(3)
}
