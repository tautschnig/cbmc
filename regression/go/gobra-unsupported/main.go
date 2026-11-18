package main

//@ trusted
//@ ensures res == x
func id(x int) (res int) {
	return x
}

//@ requires forall i int :: 0 <= i && i < len(s) ==> s[i] > 0
func first(s []int) int {
	//@ fold P(s)
	return s[0]
}

func main() {
	_ = id(1)
	_ = first([]int{1})
}
