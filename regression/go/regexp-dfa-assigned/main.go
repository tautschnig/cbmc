package main

import (
	"cprover"
	"regexp"
	"sync"
)

// With the automata: variables assigned regexp.MustCompile(P) rather than
// declared with it, in init or lazily (src/go/helper/regexp_rewrite.go,
// regexpOps). They may be nil where they are used, where the method
// panics (or returns nil, for FindAll and Split with n == 0).
var Digits *regexp.Regexp // exported, assigned in init
var lazy *regexp.Regexp
var once sync.Once

// early is initialised before init runs: Digits is still nil.
var early = len(Digits.FindAllString("12", 0))

func init() {
	Digits = regexp.MustCompile(`^[0-9]+$`)
}

func letters() *regexp.Regexp {
	once.Do(func() { lazy = regexp.MustCompile(`^[a-z]+$`) })
	return lazy
}

func main() {
	var b [3]byte
	for i := range b {
		b[i] = cprover.Nondet[byte]()
	}
	s := string(b[:])
	cprover.Assert(early == 0, "nil with n == 0")
	if Digits.MatchString(s) {
		cprover.Assert(s[0] >= '0' && s[0] <= '9', "a digit")
	}
	cprover.Assert(!Digits.MatchString(s), "no number")
	if cprover.Nondet[bool]() {
		letters()
	}
	cprover.Assert(lazy.MatchString("ab"), "set if not nil")
}
