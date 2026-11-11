package main

import (
	"cprover"
	"regexp"
)

// With --go-regexp-dfa: word boundaries, (?m) anchors, FindAllString,
// FindAllStringIndex, ReplaceAllString and ReplaceAllLiteralString as
// automata (src/go/helper/regexp_dfa.go).
var word = regexp.MustCompile(`\bab+`)
var line = regexp.MustCompile(`(?m)^x$`)

func main() {
	cprover.Assert(word.MatchString("x ab"), "word boundary")
	cprover.Assert(!word.MatchString("xab"), "no word boundary")
	cprover.Assert(line.MatchString("a\nx\nb"), "multiline")
	all := word.FindAllStringIndex("ab abb_ab ab", -1)
	cprover.Assert(len(all) == 3 && all[0][0] == 0 && all[1][1] == 6 && all[2][0] == 10, "find all")
	strs := word.FindAllString("ab abb", 1)
	cprover.Assert(len(strs) == 1 && strs[0] == "ab", "find all n")
	cprover.Assert(word.ReplaceAllString("ab xab abbb", "<>") == "<> xab <>", "replace")
	cprover.Assert(regexp.MustCompile(`x*`).ReplaceAllLiteralString("abc", "-") == "-a-b-c-", "empty matches")
	var b [3]byte
	for i := range b {
		b[i] = cprover.Nondet[byte]()
	}
	s := string(b[:])
	r := word.ReplaceAllLiteralString(s, "")
	cprover.Assert(len(r) <= 3, "shorter")
	if len(word.FindAllStringIndex(s, -1)) == 1 {
		cprover.Assert(r != s, "replaced")
		cprover.Assert(len(r) == 0, "all of it") // fails: " ab"
	}
}
