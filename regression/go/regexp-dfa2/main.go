package main

import (
	"cprover"
	"regexp"
)

// With --go-regexp-dfa: FindStringIndex, FindString, FindIndex, Match and
// regexp.MatchString as automata (src/go/helper/regexp_dfa.go). word is
// only used by rewritten calls, so its MustCompile is not executed.
var word = regexp.MustCompile(`a+b?`)

func main() {
	var b [4]byte
	for i := range b {
		b[i] = cprover.Nondet[byte]()
	}
	s := string(b[:])
	loc := word.FindStringIndex(s)
	if loc != nil {
		cprover.Assert(s[loc[0]] == 'a', "starts with a")
		cprover.Assert(loc[0] == 0 || s[loc[0]-1] != 'a', "leftmost")
		cprover.Assert(loc[1] == 4 || s[loc[1]-1] == 'b' || s[loc[1]] != 'a', "greedy")
	}
	cprover.Assert(word.FindString("xaab") == "aab", "find string")
	idx := word.FindIndex([]byte("zzab"))
	cprover.Assert(len(idx) == 2 && idx[0] == 2 && idx[1] == 4, "find index")
	cprover.Assert(word.Match(b[:]) == (loc != nil), "match agrees")
	ok, err := regexp.MatchString(`^\d+$`, "123")
	cprover.Assert(ok && err == nil, "function form")
	if word.FindString(s) == "ab" {
		cprover.Assert(s[0] != 'a', "may start at 0") // fails
	}
}
