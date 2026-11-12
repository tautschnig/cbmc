package main

import (
	"cprover"
	"regexp"
)

// Membership runs the nondeterministic automaton (src/go/helper/
// regexp_nfa.go). A deterministic automaton of this pattern needs 2^13
// states (the last 13 runes), far beyond the bound of 256.
var re = regexp.MustCompile(`a[ab]{12}$`)

func main() {
	var b [20]byte
	for i := range b {
		b[i] = cprover.Nondet[byte]()
		cprover.Assume(b[i] == 'a' || b[i] == 'b')
	}
	s := string(b[:])
	if re.MatchString(s) {
		cprover.Assert(s[7] == 'a', "the 13th rune from the end is a")
	}
	cprover.Assert(!re.MatchString(s), "a match")
	cprover.Assert(re.MatchString("xxabbbbbbbbbbbb"), "match at the end")
	m, err := regexp.MatchString(`^(a|b)*a(a|b){3}$`, "abbabb")
	cprover.Assert(!m && err == nil, "function form")
	m, err = regexp.MatchString(`^(a|b)*a(a|b){3}$`, "ababbb")
	cprover.Assert(m && err == nil, "function form, a match")
}
