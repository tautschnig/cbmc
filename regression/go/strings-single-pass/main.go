package main

import (
	"cprover"
	"strings"
)

// The models of Count, Split (genSplit) and Replace find the occurrences
// in a single pass over the start positions (src/go/helper/models/strings).
func main() {
	var b [6]byte
	for i := range b {
		b[i] = cprover.Nondet[byte]()
	}
	s := string(b[:])
	p := strings.Split(s, ",")
	cprover.Assert(len(p) == strings.Count(s, ",")+1, "pieces")
	cprover.Assert(strings.Join(p, ",") == s, "join")
	cprover.Assert(strings.Count(s, "ab") <= 3, "count")
	cprover.Assert(strings.Replace("a,b,c", ",", ";", 1) == "a;b,c", "replace one")
	cprover.Assert(len(strings.SplitN(s, ",", 2)) <= 2, "split n")
	cprover.Assert(len(p) == 1, "no comma") // fails
}
