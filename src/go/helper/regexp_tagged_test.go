package main

import (
	"math/rand"
	"regexp"
	"slices"
	"testing"
	"unicode/utf8"
)

// taggedAt is the converter's run of a tagged automaton from pos: the
// submatch positions of the leftmost-first match at pos or later, or nil.
func taggedAt(d *tdfa, s string, pos int) []int {
	regs := make([][]int, d.width)
	for j := range regs {
		regs[j] = slices.Repeat([]int{-1}, d.tags)
	}
	var best []int
	apply := func(a action, p int) []int {
		r := make([]int, d.tags)
		for k := range r {
			if a.set&(1<<k) != 0 {
				r[k] = p
			} else {
				r[k] = regs[a.src][k]
			}
		}
		return r
	}
	q := d.initial[classBefore(s, pos)]
	for i := pos; i < len(s); {
		r, size := utf8.DecodeRuneInString(s[i:])
		// As the converter finds it: through the group of r.
		k := d.groups.first[d.groups.groupOf(r)]
		if m := d.matched[q][k]; m.src >= 0 {
			best = apply(m, i)
		}
		next := make([][]int, d.width)
		for j := range next {
			next[j] = slices.Repeat([]int{-1}, d.tags)
		}
		for j, a := range d.slots[q][k] {
			next[j] = apply(a, i)
		}
		regs, q = next, d.next[q][k]
		i += size
	}
	if d.atEnd[q].src >= 0 {
		best = apply(d.atEnd[q], len(s))
	}
	return best
}

// findAllTagged is regexp's allMatches with taggedAt.
func findAllTagged(d *tdfa, s string) [][]int {
	var result [][]int
	for pos, prevMatchEnd := 0, -1; pos <= len(s); {
		m := taggedAt(d, s, pos)
		if m == nil {
			break
		}
		accept := true
		if m[1] == pos {
			if m[0] == prevMatchEnd {
				accept = false
			}
			if pos < len(s) {
				_, width := utf8.DecodeRuneInString(s[pos:])
				pos += width
			} else {
				pos = len(s) + 1
			}
		} else {
			pos = m[1]
		}
		prevMatchEnd = m[1]
		if accept {
			result = append(result, m)
		}
	}
	return result
}

// replaceAllTagged is regexp's replaceAll with taggedAt and the template's
// pieces.
func replaceAllTagged(d *tdfa, pieces []templatePiece, src string) string {
	lastMatchEnd, searchPos := 0, 0
	buf := ""
	for searchPos <= len(src) {
		a := taggedAt(d, src, searchPos)
		if a == nil {
			break
		}
		buf += src[lastMatchEnd:a[0]]
		if a[1] > lastMatchEnd || a[0] == 0 {
			for _, p := range pieces {
				if p.group < 0 {
					buf += p.literal
				} else if a[2*p.group] >= 0 {
					buf += src[a[2*p.group]:a[2*p.group+1]]
				}
			}
		}
		lastMatchEnd = a[1]
		width := 0
		if searchPos < len(src) {
			_, width = utf8.DecodeRuneInString(src[searchPos:])
		}
		if searchPos+width > a[1] {
			searchPos += width
		} else if searchPos+1 > a[1] {
			searchPos++
		} else {
			searchPos = a[1]
		}
	}
	return buf + src[lastMatchEnd:]
}

var taggedPatterns = []string{
	`(a+)(b+)?`, `(a|ab)(c|bcd)(d*)`, `((a)|b)+`, `(a*)+`, `(a*)*b`,
	`(?P<x>a)(?P<y>b?)`, `(a)|(b)`, `x(a*?)(a*)`, `(\b\w+)\s(\w+)`,
	`(?m)^(\w+)$`, `(a)(b)?(c)?`, `()`, `(a{1,2})(a{1,2}?)`, `(é|\xff)+`,
	`^(a?)*$`, `(.)(.)`, `(\pL+)(?:\[@(\pL+)='([\w-]+)'\])?`,
	`([_\p{L}][_\p{L}\p{N}]*)$`,
}

var templates = []string{`[$1|$2]`, `$0$0`, `${1}x`, `$1x`, `$$`, `$`,
	`${x}-$y`, `$9`, `$01`, `${`, `$x$`}

func TestRegexpTagged(t *testing.T) {
	rng := rand.New(rand.NewSource(2))
	for _, p := range taggedPatterns {
		re := regexp.MustCompile(p)
		d, ok := taggedDFA(p)
		if !ok {
			t.Errorf("%q: no automaton", p)
			continue
		}
		for n := 0; n < 2000; n++ {
			s := randomSubject(rng)
			if got, want := taggedAt(d, s, 0), re.FindStringSubmatchIndex(s); !slices.Equal(got, want) {
				t.Errorf("%q FindStringSubmatchIndex(%q): %v, want %v", p, s,
					got, want)
				break
			}
			got, want := findAllTagged(d, s), re.FindAllStringSubmatchIndex(s, -1)
			if !slices.EqualFunc(got, want, slices.Equal[[]int]) {
				t.Errorf("%q FindAllStringSubmatchIndex(%q): %v, want %v", p, s,
					got, want)
				break
			}
			tmpl := templates[rng.Intn(len(templates))]
			if got, want := replaceAllTagged(d, templatePieces(re, tmpl), s),
				re.ReplaceAllString(s, tmpl); got != want {
				t.Errorf("%q ReplaceAllString(%q, %q): %q, want %q", p, s, tmpl,
					got, want)
				break
			}
		}
	}
}
