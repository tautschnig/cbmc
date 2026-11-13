package main

import (
	"math/rand"
	"regexp"
	"slices"
	"testing"
	"unicode/utf8"
)

// The converter's runs of the automata (go_convertert::convert_regexp_dfa),
// which these tests compare with package regexp.

// classBefore is the class of the rune before position i of s.
func classBefore(s string, i int) int {
	if i == 0 {
		return classBoundary
	}
	r, _ := utf8.DecodeLastRuneInString(s[:i])
	return runeClass(r)
}

// classAfter is the class of the rune at position i of s.
func classAfter(s string, i int) int {
	if i == len(s) {
		return classBoundary
	}
	r, _ := utf8.DecodeRuneInString(s[i:])
	return runeClass(r)
}

// findAt is the leftmost-first match of s that starts at pos or later.
func findAt(forward, backward *dfa, s string, pos int) (int, int) {
	end := findEnd(forward, s, pos)
	if end < 0 {
		return -1, -1
	}
	start := -1
	q := backward.initial[classAfter(s, end)]
	for j := end; j > pos; {
		r, size := utf8.DecodeLastRuneInString(s[:j])
		next, matched := backward.step(q, r)
		if matched {
			start = j
		}
		q = next
		j -= size
	}
	if backward.atEnd[q][classBefore(s, pos)] {
		start = pos
	}
	return start, end
}

// lastMatchBackward is the converter's backward run of n (of reverseNFA)
// from end down to pos in s: the leftmost position with a match, or -1.
func (n *nfaRun) lastMatchBackward(s string, pos, end int) int {
	start := -1
	j := end
	n.run(classAfter(s, end), func(yield func(r rune, size int) bool) {
		for j > pos {
			r, size := utf8.DecodeLastRuneInString(s[:j])
			if !yield(r, size) {
				return
			}
			j -= size
		}
	}, classBefore(s, pos), func(int) { start = j })
	return start
}

// findAtNFA is findAt with the backward run of the nondeterministic
// automaton of the reversed pattern (reverseNFA).
func findAtNFA(forward *dfa, backward *nfaRun, s string, pos int) (int, int) {
	end := findEnd(forward, s, pos)
	if end < 0 {
		return -1, -1
	}
	return backward.lastMatchBackward(s, pos, end), end
}

// findEnd is where the leftmost-first match at pos or later ends (the
// last match of the forward automaton), or -1.
func findEnd(forward *dfa, s string, pos int) int {
	end := -1
	q := forward.initial[classBefore(s, pos)]
	for i := pos; i < len(s); {
		r, size := utf8.DecodeRuneInString(s[i:])
		next, matched := forward.step(q, r)
		if matched {
			end = i
		}
		q = next
		i += size
	}
	if forward.atEnd[q][classBoundary] {
		end = len(s)
	}
	return end
}

// findAll is regexp's allMatches with findAt.
func findAll(forward, backward *dfa, s string, n int) [][]int {
	if n < 0 {
		n = len(s) + 1
	}
	var result [][]int
	for pos, i, prevMatchEnd := 0, 0, -1; i < n && pos <= len(s); {
		a0, a1 := findAt(forward, backward, s, pos)
		if a1 < 0 {
			break
		}
		accept := true
		if a1 == pos {
			if a0 == prevMatchEnd {
				accept = false
			}
			if pos < len(s) {
				_, width := utf8.DecodeRuneInString(s[pos:])
				pos += width
			} else {
				pos = len(s) + 1
			}
		} else {
			pos = a1
		}
		prevMatchEnd = a1
		if accept {
			result = append(result, []int{a0, a1})
			i++
		}
	}
	return result
}

// replaceAll is regexp's replaceAll with findAt and a literal repl.
func replaceAll(forward, backward *dfa, src, repl string) string {
	lastMatchEnd, searchPos := 0, 0
	buf := ""
	for searchPos <= len(src) {
		a0, a1 := findAt(forward, backward, src, searchPos)
		if a1 < 0 {
			break
		}
		buf += src[lastMatchEnd:a0]
		if a1 > lastMatchEnd || a0 == 0 {
			buf += repl
		}
		lastMatchEnd = a1
		width := 0
		if searchPos < len(src) {
			_, width = utf8.DecodeRuneInString(src[searchPos:])
		}
		if searchPos+width > a1 {
			searchPos += width
		} else if searchPos+1 > a1 {
			searchPos++
		} else {
			searchPos = a1
		}
	}
	return buf + src[lastMatchEnd:]
}

var dfaPatterns = []string{
	`^[a-z]+[0-9]$`, `ab`, `(?i)k`, `^a|b$`, `(?i)^go+(lang)?$|^gopher`,
	`é`, `^.$`, `^[^a]$`, `\x{fffd}`, `^\pL+$`, `a{2,3}b`, `^(ab|a)*$`,
	`x*`, `[^\n]z`, `^$`, `\Az|y\z`, `(?s).b`, `a+?`, `(a|ab)(c|bcd)`,
	`a*?b`, `(a+)(b+)?`, `(^|x)a`, `a($|b)`, `[ab]{1,3}?a`, `b*$`,
	`(?U)a+`, `(a|b)*?b`, `ab|a`, `a|ab`, `\bab`, `a\b`, `\Ba`, `\b`,
	`(?m)^a`, `(?m)a$`, `(?m)^$`, `(?m)^\w+$`, `\w+\b`, `\B`, `(?m)$`,
	// Classes of many intervals (see alphabet), as in go-cmp.
	`^(\p{L}|_)(\p{L}|\p{N}|_)*$`, `[_\p{L}][_\p{L}\p{N}]*$`,
	`^[_\p{L}][_\p{L}\p{N}]*(\.[_\p{L}][_\p{L}\p{N}]*)*$`, `\p{Greek}\PL`,
}

var dfaAlphabet = []string{"a", "b", "c", "d", "k", "K", "\u212a", "z",
	"y", "0", "9", "\n", "é", "\xe9", "\xc3", "\xff", "\xf0\x9f\x98", "g",
	"o", "l", "n", "x", "ab", " ", "_", ".", "\u03bb", "\u0661", "\u4e2d",
	"\U0001d400", "\u00aa", "\u02c1", "[", "@", "'", "=", "]", "-"}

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
		member, ok := searchNFA(p)
		forward, backward, ok2 := findDFAs(p)
		reverse, ok3 := reverseNFA(p)
		ok2 = ok2 && ok3
		if !ok || !ok2 {
			t.Errorf("%q: no automata", p)
			continue
		}
		for n := 0; n < 3000; n++ {
			s := randomSubject(rng)
			if got, want := member.matchRun(s), re.MatchString(s); got != want {
				t.Errorf("%q MatchString(%q): %v, want %v", p, s, got, want)
				break
			}
			var got []int
			if a0, a1 := findAt(forward, backward, s, 0); a1 >= 0 {
				got = []int{a0, a1}
			}
			if want := re.FindStringIndex(s); !slices.Equal(got, want) {
				t.Errorf("%q FindStringIndex(%q): %v, want %v", p, s, got, want)
				break
			}
			var gotNFA []int
			if a0, a1 := findAtNFA(forward, reverse, s, 0); a1 >= 0 {
				gotNFA = []int{a0, a1}
			}
			if want := re.FindStringIndex(s); !slices.Equal(gotNFA, want) {
				t.Errorf("%q FindStringIndex(%q) backward NFA: %v, want %v", p, s,
					gotNFA, want)
				break
			}
			all, wantAll := findAll(forward, backward, s, -1),
				re.FindAllStringIndex(s, -1)
			if !slices.EqualFunc(all, wantAll, slices.Equal[[]int]) {
				t.Errorf("%q FindAllStringIndex(%q): %v, want %v", p, s, all,
					wantAll)
				break
			}
			if got, want := replaceAll(forward, backward, s, "<>"),
				re.ReplaceAllLiteralString(s, "<>"); got != want {
				t.Errorf("%q ReplaceAllLiteralString(%q): %q, want %q", p, s, got,
					want)
				break
			}
		}
	}
}
