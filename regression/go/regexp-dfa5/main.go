package main

import (
	"bytes"
	"cprover"
	"regexp"
)

// With --go-regexp-dfa: the []byte variants that return bytes (Find,
// FindAll, FindSubmatch, FindAllSubmatch, ReplaceAll, ReplaceAllLiteral) and
// Split (src/go/helper/regexp_rewrite.go).
var kv = regexp.MustCompile(`(\w+)=(\d*)`)
var sep = regexp.MustCompile(`,\s*`)

func main() {
	b := []byte("x a=12 b=")
	cprover.Assert(bytes.Equal(kv.Find(b), []byte("a=12")), "find")
	f := kv.Find(b)
	cprover.Assert(cap(f) == 4, "capacity of a match")
	all := kv.FindAll(b, -1)
	cprover.Assert(len(all) == 2 && string(all[1]) == "b=", "find all")
	sm := kv.FindSubmatch([]byte("k=7"))
	cprover.Assert(len(sm) == 3 && string(sm[1]) == "k" && string(sm[2]) == "7", "submatch")
	asm := kv.FindAllSubmatch(b, -1)
	cprover.Assert(len(asm) == 2 && len(asm[1][2]) == 0, "all submatches")
	cprover.Assert(string(kv.ReplaceAll(b, []byte("<$2>"))) == "x <12> <>", "replace template")
	cprover.Assert(string(kv.ReplaceAllLiteral(b, []byte("$1"))) == "x $1 $1", "replace literal")
	cprover.Assert(kv.ReplaceAll([]byte("zz"), []byte("-")) != nil, "kept")
	parts := sep.Split("a, b,c", -1)
	cprover.Assert(len(parts) == 3 && parts[1] == "b" && parts[2] == "c", "split")
	cprover.Assert(len(sep.Split("a,b,c", 2)) == 2, "split n")
	var s [3]byte
	for i := range s {
		s[i] = cprover.Nondet[byte]()
	}
	p := sep.Split(string(s[:]), -1)
	cprover.Assert(len(p) >= 1 && len(p) <= 4, "parts")
	cprover.Assert(len(p) == 1, "no comma") // fails
}
