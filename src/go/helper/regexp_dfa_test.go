package main

import (
	"math/rand"
	"regexp"
	"testing"
)

// The DFA agrees with package regexp on random subjects, including
// non-ASCII and invalid UTF-8 bytes.
func TestSearchDFA(t *testing.T) {
	patterns := []string{
		`^[a-z]+[0-9]$`, `ab`, `(?i)k`, `^a|b$`, `(?i)^go+(lang)?$|^gopher`,
		`é`, `^.$`, `^[^a]$`, `\x{fffd}`, `^\pL+$`, `a{2,3}b`, `^(ab|a)*$`,
		`x*`, `[^\n]z`, `^$`, `\Az|y\z`, `(?s).b`,
	}
	alphabet := []string{"a", "b", "k", "K", "\u212a", "z", "y", "0", "9",
		"\n", "é", "\xe9", "\xc3", "\xff", "g", "o", "l", "n", "x", "ab"}
	rng := rand.New(rand.NewSource(1))
	for _, p := range patterns {
		d, ok := searchDFA(p)
		if !ok {
			t.Errorf("%q: no DFA", p)
			continue
		}
		re := regexp.MustCompile(p)
		for n := 0; n < 3000; n++ {
			s := ""
			for k := rng.Intn(7); k > 0; k-- {
				s += alphabet[rng.Intn(len(alphabet))]
			}
			if d.run(s) != re.MatchString(s) {
				t.Errorf("%q on %q: DFA %v, regexp %v", p, s, d.run(s),
					re.MatchString(s))
				break
			}
		}
	}
	for _, p := range []string{`a\b`, `(?m)^a`, `a^b`} {
		if _, ok := searchDFA(p); ok {
			t.Errorf("%q: unexpected DFA", p)
		}
	}
}
