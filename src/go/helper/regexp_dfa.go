// Matches of regular expressions with constant patterns as deterministic
// automata over runes (flag -regexp-dfa), for every back end. For a call
// X.MatchString(s) that regexpMatchCall rewrites (see regexp_smt.go), the
// helper builds the DFA of the strings of runes that contain a match of
// the pattern, and replaces the call by rt.RegexpMatchDFA(D, s), D being
// the DFA's encoding (see encodeDFA). The converter runs the DFA on the
// runes of s as `for range s` decodes them, which are those that package
// regexp matches (invalid UTF-8 as U+FFFD): exact for all subjects
// (go_convertert::convert_regexp_dfa).

package main

import (
	"regexp/syntax"
	"slices"
	"strconv"
	"strings"
	"unicode"
)

// Bounds of the automata the helper emits; larger ones keep the model.
const (
	maxDFAStates      = 256
	maxDFATransitions = 4096
)

// nfa is a Thompson automaton over rune ranges: state i has epsilon
// edges eps[i] and, if ranges[i] is not empty, an edge to next[i] on the
// runes in ranges[i] (lo, hi pairs).
type nfa struct {
	eps    [][]int
	ranges [][]rune
	next   []int
}

func (a *nfa) state() int {
	a.eps = append(a.eps, nil)
	a.ranges = append(a.ranges, nil)
	a.next = append(a.next, -1)
	return len(a.eps) - 1
}

// fragment adds re between new states and returns them, or false if re
// has an empty-width assertion.
func (a *nfa) fragment(re *syntax.Regexp) (int, int, bool) {
	in, out := a.state(), a.state()
	edge := func(ranges []rune) (int, int, bool) {
		a.ranges[in], a.next[in] = ranges, out
		return in, out, true
	}
	sub := func(re *syntax.Regexp) (int, int, bool) { return a.fragment(re) }
	switch re.Op {
	case syntax.OpNoMatch:
		return in, out, true
	case syntax.OpEmptyMatch:
		a.eps[in] = append(a.eps[in], out)
		return in, out, true
	case syntax.OpLiteral:
		cur := in
		for _, r := range re.Rune {
			ranges := []rune{r, r}
			if re.Flags&syntax.FoldCase != 0 {
				ranges = foldOrbit(r)
			}
			n := a.state()
			a.ranges[cur], a.next[cur] = ranges, n
			cur = n
		}
		a.eps[cur] = append(a.eps[cur], out)
		return in, out, true
	case syntax.OpCharClass:
		return edge(re.Rune)
	case syntax.OpAnyCharNotNL:
		return edge([]rune{0, '\n' - 1, '\n' + 1, unicode.MaxRune})
	case syntax.OpAnyChar:
		return edge([]rune{0, unicode.MaxRune})
	case syntax.OpCapture:
		i, o, ok := sub(re.Sub[0])
		a.eps[in] = append(a.eps[in], i)
		a.eps[o] = append(a.eps[o], out)
		return in, out, ok
	case syntax.OpStar, syntax.OpPlus, syntax.OpQuest:
		i, o, ok := sub(re.Sub[0])
		a.eps[in] = append(a.eps[in], i)
		a.eps[o] = append(a.eps[o], out)
		if re.Op != syntax.OpPlus {
			a.eps[in] = append(a.eps[in], out)
		}
		if re.Op != syntax.OpQuest {
			a.eps[o] = append(a.eps[o], i)
		}
		return in, out, ok
	case syntax.OpRepeat:
		// Simplify leaves only small counts; expand them.
		var parts []*syntax.Regexp
		for k := 0; k < re.Min; k++ {
			parts = append(parts, re.Sub[0])
		}
		if re.Max < 0 {
			parts = append(parts, &syntax.Regexp{Op: syntax.OpStar,
				Sub: re.Sub[:1]})
		} else {
			for k := re.Min; k < re.Max; k++ {
				parts = append(parts, &syntax.Regexp{Op: syntax.OpQuest,
					Sub: re.Sub[:1]})
			}
		}
		return sub(&syntax.Regexp{Op: syntax.OpConcat, Sub: parts})
	case syntax.OpConcat:
		cur := in
		for _, s := range re.Sub {
			i, o, ok := sub(s)
			if !ok {
				return 0, 0, false
			}
			a.eps[cur] = append(a.eps[cur], i)
			cur = o
		}
		a.eps[cur] = append(a.eps[cur], out)
		return in, out, true
	case syntax.OpAlternate:
		for _, s := range re.Sub {
			i, o, ok := sub(s)
			if !ok {
				return 0, 0, false
			}
			a.eps[in] = append(a.eps[in], i)
			a.eps[o] = append(a.eps[o], out)
		}
		return in, out, true
	}
	return 0, 0, false // empty-width assertions
}

// foldOrbit is the ranges of the runes that r matches under case folding.
func foldOrbit(r rune) []rune {
	runes := []rune{r}
	for f := unicode.SimpleFold(r); f != r; f = unicode.SimpleFold(f) {
		runes = append(runes, f)
	}
	slices.Sort(runes)
	var ranges []rune
	for _, f := range runes {
		ranges = append(ranges, f, f)
	}
	return ranges
}

// dfa is a deterministic automaton over runes: state q goes to
// next[q][k] on the runes from bounds[k] to bounds[k+1]-1 (the last
// interval ends at unicode.MaxRune); start is 0.
type dfa struct {
	bounds    []rune
	next      [][]int
	accepting []bool
}

// searchDFA returns the DFA of the strings that contain a match of
// pattern (regexp.MatchString), if the pattern's empty-width assertions
// are beginning and end of text at the ends of the pattern or of its
// top-level alternatives (as for regLanSearch), and the DFA is within
// the bounds.
func searchDFA(pattern string) (*dfa, bool) {
	re, err := syntax.Parse(pattern, syntax.Perl)
	if err != nil {
		return nil, false
	}
	re = re.Simplify()
	for re.Op == syntax.OpCapture {
		re = re.Sub[0]
	}
	alternatives := []*syntax.Regexp{re}
	if re.Op == syntax.OpAlternate {
		alternatives = re.Sub
	}
	a := &nfa{}
	start, accept := a.state(), a.state()
	all := []rune{0, unicode.MaxRune}
	// Unanchored ends: any runes before and after.
	a.ranges[accept], a.next[accept] = all, accept
	before := a.state()
	a.ranges[before], a.next[before] = all, before
	for _, alt := range alternatives {
		for alt.Op == syntax.OpCapture {
			alt = alt.Sub[0]
		}
		parts := []*syntax.Regexp{alt}
		if alt.Op == syntax.OpConcat {
			parts = alt.Sub
		}
		begin := len(parts) > 0 && parts[0].Op == syntax.OpBeginText
		if begin {
			parts = parts[1:]
		}
		end := len(parts) > 0 && parts[len(parts)-1].Op == syntax.OpEndText
		if end {
			parts = parts[:len(parts)-1]
		}
		in, out, ok := a.fragment(&syntax.Regexp{Op: syntax.OpConcat,
			Sub: parts})
		if !ok {
			return nil, false
		}
		if begin {
			a.eps[start] = append(a.eps[start], in)
		} else {
			a.eps[start] = append(a.eps[start], before)
			a.eps[before] = append(a.eps[before], in)
		}
		if end {
			final := a.state()
			a.eps[out] = append(a.eps[out], final)
			a.eps[final] = append(a.eps[final], -1) // marks acceptance
		} else {
			a.eps[out] = append(a.eps[out], accept)
		}
	}
	return a.determinise(start, accept)
}

// closure is the sorted epsilon closure of states; final reports whether
// it contains an accepting state (accept, or one marked by -1).
func (a *nfa) closure(states []int, accept int) ([]int, bool) {
	seen := map[int]bool{}
	final := false
	var work []int
	for _, s := range states {
		if !seen[s] {
			seen[s] = true
			work = append(work, s)
		}
	}
	for len(work) > 0 {
		s := work[len(work)-1]
		work = work[:len(work)-1]
		if s == accept {
			final = true
		}
		for _, t := range a.eps[s] {
			if t < 0 {
				final = true
			} else if !seen[t] {
				seen[t] = true
				work = append(work, t)
			}
		}
	}
	result := make([]int, 0, len(seen))
	for s := range seen {
		result = append(result, s)
	}
	slices.Sort(result)
	return result, final
}

func (a *nfa) determinise(start, accept int) (*dfa, bool) {
	// The elementary intervals of the edges' ranges.
	cuts := map[rune]bool{0: true}
	for _, ranges := range a.ranges {
		for i := 0; i+1 < len(ranges); i += 2 {
			cuts[ranges[i]] = true
			if ranges[i+1] < unicode.MaxRune {
				cuts[ranges[i+1]+1] = true
			}
		}
	}
	d := &dfa{}
	for c := range cuts {
		d.bounds = append(d.bounds, c)
	}
	slices.Sort(d.bounds)
	key := func(states []int) string {
		var b strings.Builder
		for _, s := range states {
			b.WriteString(strconv.Itoa(s))
			b.WriteByte(',')
		}
		return b.String()
	}
	index := map[string]int{}
	var sets [][]int
	add := func(states []int, final bool) int {
		k := key(states)
		if q, ok := index[k]; ok {
			return q
		}
		index[k] = len(sets)
		sets = append(sets, states)
		d.accepting = append(d.accepting, final)
		return len(sets) - 1
	}
	initial, final := a.closure([]int{start}, accept)
	add(initial, final)
	for q := 0; q < len(sets); q++ {
		if len(sets) > maxDFAStates {
			return nil, false
		}
		row := make([]int, len(d.bounds))
		for k, lo := range d.bounds {
			var targets []int
			for _, s := range sets[q] {
				ranges := a.ranges[s]
				for i := 0; i+1 < len(ranges); i += 2 {
					if ranges[i] <= lo && lo <= ranges[i+1] {
						targets = append(targets, a.next[s])
						break
					}
				}
			}
			states, final := a.closure(targets, accept)
			row[k] = add(states, final)
		}
		d.next = append(d.next, row)
	}
	return d, d.transitions() <= maxDFATransitions
}

// ranges is, for state q, the transitions as (lo, hi, target) triples of
// maximal intervals.
func (d *dfa) ranges(q int) [][3]int {
	var result [][3]int
	for k, lo := range d.bounds {
		hi := rune(unicode.MaxRune)
		if k+1 < len(d.bounds) {
			hi = d.bounds[k+1] - 1
		}
		t := d.next[q][k]
		if n := len(result); n > 0 && result[n-1][2] == t {
			result[n-1][1] = int(hi)
			continue
		}
		result = append(result, [3]int{int(lo), int(hi), t})
	}
	return result
}

func (d *dfa) transitions() int {
	n := 0
	for q := range d.next {
		n += len(d.ranges(q))
	}
	return n
}

// encodeDFA is the text the converter reads: the number of states, then
// for each state its acceptance (0 or 1), its number of transitions and
// the transitions as lo hi target (all decimal, separated by spaces).
// State 0 is the start.
func encodeDFA(d *dfa) string {
	fields := []string{strconv.Itoa(len(d.next))}
	for q := range d.next {
		acc := "0"
		if d.accepting[q] {
			acc = "1"
		}
		rs := d.ranges(q)
		fields = append(fields, acc, strconv.Itoa(len(rs)))
		for _, r := range rs {
			fields = append(fields, strconv.Itoa(r[0]), strconv.Itoa(r[1]),
				strconv.Itoa(r[2]))
		}
	}
	return strings.Join(fields, " ")
}

// run reports whether d accepts the runes of s (as range decodes them);
// for tests.
func (d *dfa) run(s string) bool {
	q := 0
	for _, r := range s {
		for _, t := range d.ranges(q) {
			if rune(t[0]) <= r && r <= rune(t[1]) {
				q = t[2]
				break
			}
		}
	}
	return d.accepting[q]
}
