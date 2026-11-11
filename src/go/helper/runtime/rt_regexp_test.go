package rt

// Checks of the helpers of the regexp automata against package regexp.

import (
	"bytes"
	"regexp"
	"slices"
	"testing"
)

func TestRegexpSplit(t *testing.T) {
	for _, p := range []string{`a`, `a*`, `,`, `\b`, `x*`, `^`, `$`, `b+|`} {
		re := regexp.MustCompile(p)
		for _, s := range []string{"", "a", "aa", "bab", "a,b,,c", "xax",
			"abba", ",", "b"} {
			for _, n := range []int{-1, 0, 1, 2, 3} {
				var sp RegexpSplitter
				for _, m := range re.FindAllStringIndex(s, n) {
					sp = RegexpSplitAdd(sp, s, n, m[0], m[1])
				}
				got := RegexpSplitEnd(sp, s, n)
				if want := re.Split(s, n); !slices.Equal(got, want) {
					t.Errorf("%q Split(%q, %d): %q, want %q", p, s, n, got, want)
				}
			}
		}
	}
}

func TestRegexpSubmatchBytes(t *testing.T) {
	re := regexp.MustCompile(`(a)|(b)`)
	b := []byte("xb")
	got := RegexpSubmatchBytes(b, re.FindSubmatchIndex(b))
	want := re.FindSubmatch(b)
	if !slices.EqualFunc(got, want, bytes.Equal) || got[1] != nil ||
		cap(got[0]) != cap(want[0]) {
		t.Errorf("FindSubmatch: %q, want %q", got, want)
	}
	if RegexpSubmatchBytes(b, nil) != nil {
		t.Errorf("FindSubmatch of no match is not nil")
	}
}
