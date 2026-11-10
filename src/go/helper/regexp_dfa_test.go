package main

import (
	"math/rand"
	"regexp"
	"slices"
	"testing"
	"unicode/utf8"
)

// matchRun is the converter's run of a membership automaton.
func matchRun(d *dfa, s string) bool {
	q := d.initial[0]
	for _, r := range s {
		q = d.step(q, r)
	}
	return d.atEnd[q]
}

// findRun is the converter's runs of the automata of findDFAs.
func findRun(forward, backward *dfa, s string) []int {
	end := -1
	q := forward.initial[0]
	for i := 0; i < len(s); {
		if forward.here[q] {
			end = i
		}
		r, size := utf8.DecodeRuneInString(s[i:])
		q = forward.step(q, r)
		i += size
	}
	if forward.atEnd[q] {
		end = len(s)
	}
	if end < 0 {
		return nil
	}
	start := -1
	q = backward.initial[1]
	if end == len(s) {
		q = backward.initial[0]
	}
	for j := end; j > 0; {
		if backward.here[q] {
			start = j
		}
		r, size := utf8.DecodeLastRuneInString(s[:j])
		q = backward.step(q, r)
		j -= size
	}
	if backward.atEnd[q] {
		start = 0
	}
	return []int{start, end}
}

var dfaPatterns = []string{
	`^[a-z]+[0-9]$`, `ab`, `(?i)k`, `^a|b$`, `(?i)^go+(lang)?$|^gopher`,
	`é`, `^.$`, `^[^a]$`, `\x{fffd}`, `^\pL+$`, `a{2,3}b`, `^(ab|a)*$`,
	`x*`, `[^\n]z`, `^$`, `\Az|y\z`, `(?s).b`, `a+?`, `(a|ab)(c|bcd)`,
	`a*?b`, `(a+)(b+)?`, `(^|x)a`, `a($|b)`, `[ab]{1,3}?a`, `b*$`,
	`(?U)a+`, `(a|b)*?b`, `ab|a`, `a|ab`,
}

var dfaAlphabet = []string{"a", "b", "c", "d", "k", "K", "\u212a", "z",
	"y", "0", "9", "\n", "é", "\xe9", "\xc3", "\xff", "\xf0\x9f\x98", "g",
	"o", "l", "n", "x", "ab"}

func randomSubject(rng *rand.Rand) string {
	s := ""
	for k := rng.Intn(7); k > 0; k-- {
		s += dfaAlphabet[rng.Intn(len(dfaAlphabet))]
	}
	return s
}

// The automata agree with package regexp on random subjects, including
// non-ASCII and invalid UTF-8 bytes.
func TestRegexpDFA(t *testing.T) {
	rng := rand.New(rand.NewSource(1))
	for _, p := range dfaPatterns {
		re := regexp.MustCompile(p)
		d, ok := searchDFA(p)
		forward, backward, ok2 := findDFAs(p)
		if !ok || !ok2 {
			t.Errorf("%q: no automata", p)
			continue
		}
		for n := 0; n < 3000; n++ {
			s := randomSubject(rng)
			if got, want := matchRun(d, s), re.MatchString(s); got != want {
				t.Errorf("%q MatchString(%q): %v, want %v", p, s, got, want)
				break
			}
			got, want := findRun(forward, backward, s), re.FindStringIndex(s)
			if !slices.Equal(got, want) {
				t.Errorf("%q FindStringIndex(%q): %v, want %v", p, s, got, want)
				break
			}
		}
	}
	for _, p := range []string{`a\b`, `(?m)^a`, `\Ba`} {
		if _, ok := searchDFA(p); ok {
			t.Errorf("%q: unexpected automaton", p)
		}
	}
}
