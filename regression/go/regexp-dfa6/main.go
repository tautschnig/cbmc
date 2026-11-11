package main

import (
	"cprover"
	"regexp"
	"strings"
)

// With --go-regexp-dfa: ReplaceAllStringFunc and ReplaceAllFunc, whose
// function is called where regexp calls it (src/go/helper/regexp_rewrite.go).
var word = regexp.MustCompile(`[a-z]+`)

func main() {
	calls := 0
	upper := func(s string) string {
		calls++
		return strings.ToUpper(s)
	}
	cprover.Assert(word.ReplaceAllStringFunc("ab 1 cd", upper) == "AB 1 CD", "func")
	cprover.Assert(calls == 2, "called per match")
	b := word.ReplaceAllFunc([]byte("x-y"), func(m []byte) []byte {
		return append(m, '!')
	})
	cprover.Assert(string(b) == "x!!y!", "bytes func (repl writes into src)")
	defer func() {
		r := recover()
		cprover.Assert(r != nil, "nil func panics")
	}()
	var f func(string) string
	var s [2]byte
	for i := range s {
		s[i] = cprover.Nondet[byte]()
	}
	cprover.Assume(s[0] == 'q')
	_ = word.ReplaceAllStringFunc(string(s[:]), f)
	cprover.Assert(false, "not reached")
}
