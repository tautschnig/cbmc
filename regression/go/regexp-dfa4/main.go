package main

import (
	"cprover"
	"regexp"
)

// With --go-regexp-dfa: submatches (FindStringSubmatch and its Index and
// All variants) and ReplaceAllString with $ expansions, by a tagged
// automaton (src/go/helper/regexp_tagged.go).
var kv = regexp.MustCompile(`(\w+)=(\d*)`)

func main() {
	m := kv.FindStringSubmatch("x a=12 b")
	cprover.Assert(len(m) == 3 && m[0] == "a=12" && m[1] == "a" && m[2] == "12", "submatch")
	idx := kv.FindStringSubmatchIndex("b=")
	cprover.Assert(len(idx) == 6 && idx[4] == 2 && idx[5] == 2, "empty group")
	cprover.Assert(kv.FindStringSubmatch("none") == nil, "no match")
	all := kv.FindAllStringSubmatch("a=1 b=2", -1)
	cprover.Assert(len(all) == 2 && all[1][2] == "2", "all submatches")
	cprover.Assert(kv.ReplaceAllString("a=1 b=2", "$2:$1") == "1:a 2:b", "expand")
	cprover.Assert(kv.ReplaceAllString("a=1", "${1}x$$") == "ax$", "braces and $$")
	var b [3]byte
	for i := range b {
		b[i] = cprover.Nondet[byte]()
	}
	s := string(b[:])
	if g := kv.FindStringSubmatch(s); g != nil {
		cprover.Assert(len(g[1]) > 0, "a key")
		cprover.Assert(g[0] == g[1]+"="+g[2], "whole match")
		cprover.Assert(g[2] == "", "no digits") // fails: "a=1"
	}
}
