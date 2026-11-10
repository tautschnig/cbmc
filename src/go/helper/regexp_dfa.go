// Matches of regular expressions with constant patterns as deterministic
// automata over runes (flag -regexp-dfa), for every back end. For the calls
// that regexpCall rewrites (see regexp_smt.go), the helper builds automata
// from the pattern and replaces the call by one of the runtime's
// intrinsics (rt.RegexpMatchDFA and others) with the automata's encoding
// (see encodeDFA). The converter runs them on the runes of the subject as
// `for range` decodes them, which are those that package regexp matches
// (invalid UTF-8 as U+FFFD): exact for all subjects
// (go_convertert::convert_regexp_dfa).
//
// Membership (MatchString, Match) uses the automaton of the strings that
// contain a match. Positions (FindStringIndex, FindString, FindIndex)
// follow RE2: a forward automaton over ordered sets of threads, whose
// order is the priority of package regexp's leftmost-first semantics,
// finds where the match ends; an automaton of the reversed pattern, run
// backwards from there, finds the leftmost start of a match that ends
// there, which is where that match starts.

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

// nstate is a state of a Thompson automaton: an edge to next on the runes
// in ranges (lo, hi pairs) if ranges is not empty; epsilon edges eps, in
// the order of their priority; an assertion (beginning or end of text) that
// guards eps; or the match.
type nstate struct {
	ranges []rune
	next   int
	eps    []int
	assert syntax.EmptyOp
	match  bool
}

type nfa struct{ states []nstate }

func (a *nfa) state() int {
	a.states = append(a.states, nstate{next: -1})
	return len(a.states) - 1
}

func (a *nfa) link(from, to int) {
	a.states[from].eps = append(a.states[from].eps, to)
}

// fragment adds re between two new states and returns them, or false if
// re has an assertion other than beginning or end of text.
func (a *nfa) fragment(re *syntax.Regexp) (int, int, bool) {
	in, out := a.state(), a.state()
	switch re.Op {
	case syntax.OpNoMatch:
		return in, out, true
	case syntax.OpEmptyMatch:
		a.link(in, out)
		return in, out, true
	case syntax.OpBeginText, syntax.OpEndText:
		a.states[in].assert = syntax.EmptyBeginText
		if re.Op == syntax.OpEndText {
			a.states[in].assert = syntax.EmptyEndText
		}
		a.link(in, out)
		return in, out, true
	case syntax.OpLiteral:
		cur := in
		for _, r := range re.Rune {
			ranges := []rune{r, r}
			if re.Flags&syntax.FoldCase != 0 {
				ranges = foldOrbit(r)
			}
			n := a.state()
			a.states[cur].ranges, a.states[cur].next = ranges, n
			cur = n
		}
		a.link(cur, out)
		return in, out, true
	case syntax.OpCharClass:
		a.states[in].ranges, a.states[in].next = re.Rune, out
		return in, out, len(re.Rune) > 0
	case syntax.OpAnyCharNotNL:
		a.states[in].ranges = []rune{0, '\n' - 1, '\n' + 1, unicode.MaxRune}
		a.states[in].next = out
		return in, out, true
	case syntax.OpAnyChar:
		a.states[in].ranges, a.states[in].next = []rune{0, unicode.MaxRune}, out
		return in, out, true
	case syntax.OpCapture:
		i, o, ok := a.fragment(re.Sub[0])
		a.link(in, i)
		a.link(o, out)
		return in, out, ok
	case syntax.OpStar, syntax.OpPlus, syntax.OpQuest:
		i, o, ok := a.fragment(re.Sub[0])
		// Priority: the greedy choice takes (or repeats) the operand first.
		choose := func(from int) {
			if re.Flags&syntax.NonGreedy == 0 {
				a.link(from, i)
				a.link(from, out)
			} else {
				a.link(from, out)
				a.link(from, i)
			}
		}
		switch re.Op {
		case syntax.OpStar:
			choose(in)
			choose(o)
		case syntax.OpPlus:
			a.link(in, i)
			choose(o)
		case syntax.OpQuest:
			choose(in)
			a.link(o, out)
		}
		return in, out, ok
	case syntax.OpRepeat:
		// Simplify leaves only small counts; expand them.
		var parts []*syntax.Regexp
		for k := 0; k < re.Min; k++ {
			parts = append(parts, re.Sub[0])
		}
		flags := re.Flags & syntax.NonGreedy
		if re.Max < 0 {
			parts = append(parts, &syntax.Regexp{Op: syntax.OpStar,
				Flags: flags, Sub: re.Sub[:1]})
		} else {
			// x{n,m} is x^n (x(x(...)?)?)?, nested for the priorities.
			var tail *syntax.Regexp
			for k := re.Min; k < re.Max; k++ {
				body := re.Sub[0]
				if tail != nil {
					body = &syntax.Regexp{Op: syntax.OpConcat,
						Sub: []*syntax.Regexp{re.Sub[0], tail}}
				}
				tail = &syntax.Regexp{Op: syntax.OpQuest, Flags: flags,
					Sub: []*syntax.Regexp{body}}
			}
			if tail != nil {
				parts = append(parts, tail)
			}
		}
		i, o, ok := a.fragment(&syntax.Regexp{Op: syntax.OpConcat, Sub: parts})
		a.link(in, i)
		a.link(o, out)
		return in, out, ok
	case syntax.OpConcat:
		cur := in
		for _, s := range re.Sub {
			i, o, ok := a.fragment(s)
			if !ok {
				return 0, 0, false
			}
			a.link(cur, i)
			cur = o
		}
		a.link(cur, out)
		return in, out, true
	case syntax.OpAlternate:
		for _, s := range re.Sub {
			i, o, ok := a.fragment(s)
			if !ok {
				return 0, 0, false
			}
			a.link(in, i)
			a.link(o, out)
		}
		return in, out, true
	}
	return 0, 0, false // beginning or end of line, word boundaries
}

// reversed is re with its concatenations and literals reversed and the
// beginning and end of text swapped: its matches are the reversed matches
// of re.
func reversed(re *syntax.Regexp) *syntax.Regexp {
	r := *re
	switch re.Op {
	case syntax.OpBeginText:
		r.Op = syntax.OpEndText
	case syntax.OpEndText:
		r.Op = syntax.OpBeginText
	case syntax.OpLiteral:
		r.Rune = slices.Clone(re.Rune)
		slices.Reverse(r.Rune)
	}
	r.Sub = nil
	for _, s := range re.Sub {
		r.Sub = append(r.Sub, reversed(s))
	}
	if re.Op == syntax.OpConcat {
		slices.Reverse(r.Sub)
	}
	return &r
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

// closure follows the epsilon edges from the kernel states in the order
// of their priority, the assertions only where they hold (at the beginning
// or end of the text). It returns the states with rune edges reached, and
// whether the match is reached. If ordered, the states reached after the
// match (of lower priority) are dropped, and the order is kept; otherwise
// the states are sorted.
func (a *nfa) closure(kernel []int, begin, end, ordered bool) ([]int, bool) {
	seen := map[int]bool{}
	var list []int
	match := false
	var visit func(s int)
	visit = func(s int) {
		if seen[s] || (ordered && match) {
			return
		}
		seen[s] = true
		st := &a.states[s]
		switch {
		case st.match:
			match = true
			return
		case st.assert == syntax.EmptyBeginText && !begin,
			st.assert == syntax.EmptyEndText && !end:
			return
		}
		if len(st.ranges) > 0 {
			list = append(list, s)
		}
		for _, t := range st.eps {
			visit(t)
		}
	}
	for _, s := range kernel {
		visit(s)
	}
	if !ordered {
		slices.Sort(list)
	}
	return list, match
}

// dfa is a deterministic automaton over runes: state q goes to
// next[q][k] on the runes from bounds[k] to bounds[k+1]-1 (the last
// interval ends at unicode.MaxRune). A run starts in initial[0] at a
// boundary of the text (where the beginning-of-text assertions of a
// forward automaton, and the end-of-text ones of a reverse automaton,
// hold), else in initial[1]. here[q] reports a match at the current
// position, before the boundary; atEnd[q] a match at the boundary.
type dfa struct {
	bounds    []rune
	next      [][]int
	here      []bool
	atEnd     []bool
	initial   [2]int
	absorbing bool // the first state that matches here accepts forever
}

// pattern parses pattern as regexp.Compile does.
func parsePattern(pattern string) (*syntax.Regexp, bool) {
	re, err := syntax.Parse(pattern, syntax.Perl)
	if err != nil {
		return nil, false
	}
	return re.Simplify(), true
}

// searchDFA returns the automaton of the strings that contain a match of
// pattern (regexp.MatchString), if the pattern has no assertions other than
// the beginning and end of text and the automaton is within the bounds.
func searchDFA(pattern string) (*dfa, bool) {
	re, ok := parsePattern(pattern)
	if !ok {
		return nil, false
	}
	a, start, ok := buildNFA(re, true)
	if !ok {
		return nil, false
	}
	return a.determinise([]int{start}, nil, false, true)
}

// findDFAs returns the forward automaton whose last match position is
// where the leftmost-first match of pattern ends, and the automaton of
// the reversed pattern, anchored, whose last match position (run
// backwards from that end) is where it starts (see the file comment).
func findDFAs(pattern string) (*dfa, *dfa, bool) {
	re, ok := parsePattern(pattern)
	if !ok {
		return nil, nil, false
	}
	a, start, ok := buildNFA(re, true)
	if !ok {
		return nil, nil, false
	}
	forward, ok := a.determinise([]int{start}, nil, true, false)
	if !ok {
		return nil, nil, false
	}
	r, rstart, ok := buildNFA(reversed(re), false)
	if !ok {
		return nil, nil, false
	}
	backward, ok := r.determinise([]int{rstart}, []int{rstart}, false, false)
	return forward, backward, ok
}

// buildNFA returns the automaton of re and its start, preceded, if
// unanchored, by a loop over all runes of the lowest priority.
func buildNFA(re *syntax.Regexp, unanchored bool) (*nfa, int, bool) {
	a := &nfa{}
	in, out, ok := a.fragment(re)
	if !ok {
		return nil, 0, false
	}
	match := a.state()
	a.states[match].match = true
	a.link(out, match)
	if !unanchored {
		return a, in, true
	}
	start, loop := a.state(), a.state()
	a.link(start, in)
	a.link(start, loop)
	a.states[loop].ranges = []rune{0, unicode.MaxRune}
	a.states[loop].next = start
	return a, start, true
}

// determinise builds the automaton from the kernel of a run starting at a
// boundary, and, if inner is not nil, of one starting elsewhere. With
// ordered, states are ordered sets (leftmost-first priorities); with
// absorbing, the first match accepts the rest of the text.
func (a *nfa) determinise(boundary, inner []int, ordered, absorbing bool) (
	*dfa, bool) {
	cuts := map[rune]bool{0: true}
	for _, st := range a.states {
		for i := 0; i+1 < len(st.ranges); i += 2 {
			cuts[st.ranges[i]] = true
			if st.ranges[i+1] < unicode.MaxRune {
				cuts[st.ranges[i+1]+1] = true
			}
		}
	}
	d := &dfa{absorbing: absorbing}
	for c := range cuts {
		d.bounds = append(d.bounds, c)
	}
	slices.Sort(d.bounds)
	index := map[string]int{}
	var lists [][]int
	// A state: its threads after the closure, whether it matches here, and
	// at the boundary (a closure that also passes the boundary's
	// assertions).
	add := func(kernel []int, begin bool) int {
		list, here := a.closure(kernel, begin, false, ordered)
		_, atEnd := a.closure(kernel, begin, true, ordered)
		if absorbing && here {
			list, atEnd = nil, true
		}
		var b strings.Builder
		for _, s := range list {
			b.WriteString(strconv.Itoa(s))
			b.WriteByte(',')
		}
		b.WriteString(strconv.FormatBool(here) + strconv.FormatBool(atEnd))
		k := b.String()
		if q, ok := index[k]; ok {
			return q
		}
		index[k] = len(lists)
		lists = append(lists, list)
		d.here = append(d.here, here)
		d.atEnd = append(d.atEnd, atEnd)
		return len(lists) - 1
	}
	d.initial[0] = add(boundary, true)
	d.initial[1] = d.initial[0]
	if inner != nil {
		d.initial[1] = add(inner, false)
	}
	for q := 0; q < len(lists); q++ {
		if len(lists) > maxDFAStates {
			return nil, false
		}
		row := make([]int, len(d.bounds))
		for k, lo := range d.bounds {
			var targets []int
			if absorbing && d.here[q] {
				row[k] = q // accepts forever
				continue
			}
			for _, s := range lists[q] {
				ranges := a.states[s].ranges
				for i := 0; i+1 < len(ranges); i += 2 {
					if ranges[i] <= lo && lo <= ranges[i+1] {
						targets = append(targets, a.states[s].next)
						break
					}
				}
			}
			row[k] = add(targets, false)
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

// step is the state after q on r.
func (d *dfa) step(q int, r rune) int {
	for _, t := range d.ranges(q) {
		if rune(t[0]) <= r && r <= rune(t[1]) {
			return t[2]
		}
	}
	panic("the intervals cover all runes")
}

// encodeDFA is the text the converter reads (decimal numbers separated by
// spaces): the number of states, the two initial states, then for each
// state whether it matches here and at the boundary (0 or 1), its number
// of transitions and the transitions as lo hi target.
func encodeDFA(d *dfa) string {
	flag := func(b bool) string {
		if b {
			return "1"
		}
		return "0"
	}
	fields := []string{strconv.Itoa(len(d.next)), strconv.Itoa(d.initial[0]),
		strconv.Itoa(d.initial[1])}
	for q := range d.next {
		rs := d.ranges(q)
		fields = append(fields, flag(d.here[q]), flag(d.atEnd[q]),
			strconv.Itoa(len(rs)))
		for _, r := range rs {
			fields = append(fields, strconv.Itoa(r[0]), strconv.Itoa(r[1]),
				strconv.Itoa(r[2]))
		}
	}
	return strings.Join(fields, " ")
}
