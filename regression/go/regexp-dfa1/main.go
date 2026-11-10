package main

import (
	"cprover"
	"regexp"
)

// With --go-regexp-dfa, the helper builds an automaton from the pattern
// (src/go/helper/regexp_dfa.go), which runs on the runes of the subject:
// exact for every subject, including non-ASCII and invalid UTF-8.
var re = regexp.MustCompile(`^[a-z]+[0-9]$`)
var one = regexp.MustCompile(`^.$`)

func main() {
	var b [4]byte
	for i := range b {
		b[i] = cprover.Nondet[byte]()
	}
	s := string(b[:])
	if re.MatchString(s) {
		cprover.Assert(s[3] >= '0' && s[3] <= '9', "last is a digit")
		cprover.Assert(s[0] >= 'a' && s[0] <= 'z', "first is a letter")
	}
	if re.MatchString(s) {
		cprover.Assert(s[2] != 'q', "q can be third")
	}
	cprover.Assert(!re.MatchString("abc1\n"), "$ is the end of the text")
	cprover.Assert(one.MatchString("é"), "one rune of two bytes")
	cprover.Assert(one.MatchString("\xff"), "an invalid byte is one rune")
	cprover.Assert(!one.MatchString("\xc3\xff"), "two invalid bytes")
	if one.MatchString(s[:2]) {
		cprover.Assert(s[0] < 0x80, "a two-byte rune") // fails
	}
}
