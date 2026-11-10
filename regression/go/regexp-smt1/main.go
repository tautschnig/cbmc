package main

import (
	"cprover"
	"regexp"
)

// Under --z3, the helper translates the pattern into an SMT-LIB regular
// expression (src/go/helper/regexp_smt.go): exact for ASCII subjects.
var re = regexp.MustCompile(`^[a-z]+[0-9]$`)

func main() {
	var b [4]byte
	for i := range b {
		b[i] = cprover.Nondet[byte]()
		cprover.Assume(b[i] < 0x80)
	}
	s := string(b[:])
	if re.MatchString(s) {
		cprover.Assert(s[3] >= '0' && s[3] <= '9', "last is a digit")
		cprover.Assert(s[0] >= 'a' && s[0] <= 'z', "first is a letter")
	}
	if re.MatchString(s) {
		cprover.Assert(s[2] != 'q', "q can be third")
	}
	cprover.Assert(re.MatchString("abc1"), "a match")
	cprover.Assert(!re.MatchString("abc1\n"), "$ is the end of the text")
}
