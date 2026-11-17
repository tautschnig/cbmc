package main

import "cprover"

func fill(s []int, v int) {
	cprover.Assigns(s)
	cprover.Ensures(len(s) == 0 || s[0] == v)
	for i := range s {
		s[i] = v
	}
}

func fillOther(s, t []int) {
	cprover.Requires(len(t) > 0)
	cprover.Assigns(s)
	t[0] = 1
}

func main() {
	s := make([]int, 3)
	t := []int{5}
	fill(s, 7)
	cprover.Assert(s[0] == 7, "filled")
	cprover.Assert(t[0] == 5, "framed")
	fillOther(s, t)
}
