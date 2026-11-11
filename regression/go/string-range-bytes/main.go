package main

import "cprover"

// A range loop over a string that is not a constant runs over the byte
// indices and executes the body where a code point starts (go_convert.cpp,
// convert_range).
func main() {
	s := "a\xffé☺"
	var idx [8]int
	var runes [8]rune
	n := 0
	for i, r := range s {
		if r == 'a' {
			continue
		}
		idx[n], runes[n] = i, r
		n++
	}
	cprover.Assert(n == 3 && idx[0] == 1 && runes[0] == 0xFFFD && idx[1] == 2 &&
		runes[1] == 'é' && idx[2] == 4 && runes[2] == '☺', "values")

	n = 0
outer:
	for range s {
		for range s {
			n++
			if n == 2 {
				continue outer
			}
			if n == 5 {
				break outer
			}
		}
	}
	cprover.Assert(n == 5, "labelled continue and break")

	var b [6]byte
	for i := range b {
		b[i] = cprover.Nondet[byte]()
	}
	last := -1
	count := 0
	for i := range string(b[:]) {
		cprover.Assert(i > last, "increasing")
		last = i
		count++
	}
	cprover.Assert(count >= 3 && count <= 6, "code points") // fails: 4 + 2 bytes
}
