// Matches of regular expressions with constant patterns as deterministic
// automata over runes (flag -regexp-dfa), for every back end. For the calls
// that regexpCall rewrites (see regexp_rewrite.go), the helper builds automata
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
// The size of an automaton is that of its run's step (see dfa.size).
const (
	maxDFAStates = 256
	maxDFASize   = 4096
)

// nstate is a state of a Thompson automaton: an edge to next on the runes
// in ranges (lo, hi pairs) if ranges is not empty; epsilon edges eps, in
// the order of their priority; an assertion (an empty-width operator of
// regexp/syntax) that guards eps; or the match. A state of a capture
// group's start or end records the position in a tag (see
// regexp_tagged.go).
type nstate struct {
	ranges []rune
	next   int
	eps    []int
	assert syntax.EmptyOp
	match  bool
	tag    int // the capture position this state records, or -1
}

type nfa struct{ states []nstate }

func (a *nfa) state() int {
	a.states = append(a.states, nstate{next: -1, tag: -1})
	return len(a.states) - 1
}

func (a *nfa) link(from, to int) {
	a.states[from].eps = append(a.states[from].eps, to)
}

// fragment adds re between two new states and returns them, or false if
// it cannot (an empty character class).
func (a *nfa) fragment(re *syntax.Regexp) (int, int, bool) {
	in, out := a.state(), a.state()
	switch re.Op {
	case syntax.OpNoMatch:
		return in, out, true
	case syntax.OpEmptyMatch:
		a.link(in, out)
		return in, out, true
	case syntax.OpBeginText, syntax.OpEndText, syntax.OpBeginLine,
		syntax.OpEndLine, syntax.OpWordBoundary, syntax.OpNoWordBoundary:
		a.states[in].assert = map[syntax.Op]syntax.EmptyOp{
			syntax.OpBeginText:      syntax.EmptyBeginText,
			syntax.OpEndText:        syntax.EmptyEndText,
			syntax.OpBeginLine:      syntax.EmptyBeginLine,
			syntax.OpEndLine:        syntax.EmptyEndLine,
			syntax.OpWordBoundary:   syntax.EmptyWordBoundary,
			syntax.OpNoWordBoundary: syntax.EmptyNoWordBoundary,
		}[re.Op]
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
		a.states[in].tag, a.states[out].tag = 2*re.Cap, 2*re.Cap+1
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
	return 0, 0, false
}

// reversed is re with its concatenations and literals reversed and the
// beginnings and ends of text and lines swapped: its matches are the
// reversed matches of re (word boundaries are symmetric).
func reversed(re *syntax.Regexp) *syntax.Regexp {
	r := *re
	switch re.Op {
	case syntax.OpBeginText:
		r.Op = syntax.OpEndText
	case syntax.OpEndText:
		r.Op = syntax.OpBeginText
	case syntax.OpBeginLine:
		r.Op = syntax.OpEndLine
	case syntax.OpEndLine:
		r.Op = syntax.OpBeginLine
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

// The context of a position, for the assertions: the class of the rune
// before it and of the rune after it.
const (
	classBoundary = iota // no rune: the beginning or end of the text
	classWord            // a word character of \b: [0-9A-Za-z_]
	classNewline         // '\n'
	classOther
	classes
)

// runeClass is the class of rune r.
func runeClass(r rune) int {
	switch {
	case r == '\n':
		return classNewline
	case '0' <= r && r <= '9', 'A' <= r && r <= 'Z', 'a' <= r && r <= 'z',
		r == '_':
		return classWord
	}
	return classOther
}

// holds reports whether assertion op holds between runes of the classes
// before and after.
func holds(op syntax.EmptyOp, before, after int) bool {
	switch op {
	case syntax.EmptyBeginText:
		return before == classBoundary
	case syntax.EmptyEndText:
		return after == classBoundary
	case syntax.EmptyBeginLine:
		return before == classBoundary || before == classNewline
	case syntax.EmptyEndLine:
		return after == classBoundary || after == classNewline
	case syntax.EmptyWordBoundary:
		return (before == classWord) != (after == classWord)
	case syntax.EmptyNoWordBoundary:
		return (before == classWord) == (after == classWord)
	}
	return true
}

// closure follows the epsilon edges from the kernel states in the order
// of their priority, the assertions only where they hold between runes of
// the classes before and after. It returns the states with rune edges
// reached, and whether the match is reached. If ordered, the states
// reached after the match (of lower priority) are dropped, and the order
// is kept; otherwise the states are sorted.
func (a *nfa) closure(kernel []int, before, after int, ordered bool) ([]int,
	bool) {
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
		if st.match {
			match = true
			return
		}
		if st.assert != 0 && !holds(st.assert, before, after) {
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

// dfa is a deterministic automaton over runes. A state is the kernel of
// the threads (before the closure, which needs the next rune for the
// assertions) and the class of the previous rune. On a rune in the
// interval from bounds[k] to bounds[k+1]-1 (the last interval ends at
// unicode.MaxRune), state q goes to next[q][k], and matched[q][k] reports
// a match at the position before the rune. atEnd[q][c] reports a match at
// the position where the run stops, if the rune after it (in the run's
// direction) has class c (classBoundary at the end of the text). A run
// starts in initial[c], c being the class of the rune before the start.
type dfa struct {
	bounds  []rune
	next    [][]int
	matched [][]bool
	atEnd   [][classes]bool
	initial [classes]int
	groups  alphabet // of next and matched (see alphabet)
}

// parsePattern parses pattern as regexp.Compile does.
func parsePattern(pattern string) (*syntax.Regexp, bool) {
	re, err := syntax.Parse(pattern, syntax.Perl)
	if err != nil {
		return nil, false
	}
	return re.Simplify(), true
}

// searchDFA returns the automaton of the strings that contain a match of
// pattern (regexp.MatchString), if it is within the bounds.
func searchDFA(pattern string) (*dfa, bool) {
	re, ok := parsePattern(pattern)
	if !ok {
		return nil, false
	}
	a, start, ok := buildNFA(re, true)
	if !ok {
		return nil, false
	}
	return a.determinise(start, false, true)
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
	forward, ok := a.determinise(start, true, false)
	if !ok {
		return nil, nil, false
	}
	r, rstart, ok := buildNFA(reversed(re), false)
	if !ok {
		return nil, nil, false
	}
	backward, ok := r.determinise(rstart, false, false)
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

// determinise builds the automaton of runs from start. With ordered,
// threads are ordered (leftmost-first priorities); with absorbing, the
// first match accepts the rest of the text (a state of no threads that
// matches everywhere).
func (a *nfa) determinise(start int, ordered, absorbing bool) (*dfa, bool) {
	// The classes the assertions distinguish: a class stands for all that
	// they do not distinguish from it (fewer states and intervals).
	var line, word bool
	for _, st := range a.states {
		switch st.assert {
		case syntax.EmptyBeginLine, syntax.EmptyEndLine:
			line = true
		case syntax.EmptyWordBoundary, syntax.EmptyNoWordBoundary:
			word = true
		}
	}
	norm := func(c int) int {
		switch {
		case c == classWord && !word, c == classNewline && !line:
			return classOther
		}
		return c
	}
	// Intervals: the edges' ranges, and the classes of runes.
	cuts := map[rune]bool{0: true}
	if line {
		cuts['\n'], cuts['\n'+1] = true, true
	}
	if word {
		for _, c := range []rune{'0', '9' + 1, 'A', 'Z' + 1, '_', '_' + 1, 'a',
			'z' + 1} {
			cuts[c] = true
		}
	}
	for _, st := range a.states {
		for i := 0; i+1 < len(st.ranges); i += 2 {
			cuts[st.ranges[i]] = true
			if st.ranges[i+1] < unicode.MaxRune {
				cuts[st.ranges[i+1]+1] = true
			}
		}
	}
	d := &dfa{}
	for c := range cuts {
		d.bounds = append(d.bounds, c)
	}
	slices.Sort(d.bounds)
	type key struct {
		kernel string
		before int
	}
	index := map[key]int{}
	var kernels [][]int
	var befores []int
	const accepting = -1 // the kernel of the absorbing state
	add := func(kernel []int, before int) int {
		var b strings.Builder
		for _, s := range kernel {
			b.WriteString(strconv.Itoa(s))
			b.WriteByte(',')
		}
		k := key{b.String(), norm(before)}
		if len(kernel) == 1 && kernel[0] == accepting {
			k.before = 0
		}
		if q, ok := index[k]; ok {
			return q
		}
		index[k] = len(kernels)
		kernels = append(kernels, kernel)
		befores = append(befores, k.before)
		return len(kernels) - 1
	}
	for c := 0; c < classes; c++ {
		d.initial[c] = add([]int{start}, c)
	}
	for q := 0; q < len(kernels); q++ {
		if len(kernels) > maxDFAStates {
			return nil, false
		}
		kernel, before := kernels[q], befores[q]
		isAccepting := len(kernel) == 1 && kernel[0] == accepting
		var atEnd [classes]bool
		for c := 0; c < classes; c++ {
			atEnd[c] = isAccepting
			if !isAccepting {
				_, atEnd[c] = a.closure(kernel, before, norm(c), ordered)
			}
		}
		d.atEnd = append(d.atEnd, atEnd)
		row := make([]int, len(d.bounds))
		matched := make([]bool, len(d.bounds))
		for k, lo := range d.bounds {
			if isAccepting {
				row[k], matched[k] = q, true
				continue
			}
			after := norm(runeClass(lo))
			list, match := a.closure(kernel, before, after, ordered)
			matched[k] = match
			if absorbing && match {
				row[k] = add([]int{accepting}, 0)
				continue
			}
			var targets []int
			for _, s := range list {
				ranges := a.states[s].ranges
				for i := 0; i+1 < len(ranges); i += 2 {
					if ranges[i] <= lo && lo <= ranges[i+1] {
						targets = append(targets, a.states[s].next)
						break
					}
				}
			}
			if ordered {
				// The first occurrence has the priority.
				seen := map[int]bool{}
				targets = slices.DeleteFunc(targets, func(t int) bool {
					dup := seen[t]
					seen[t] = true
					return dup
				})
			} else {
				slices.Sort(targets)
				targets = slices.Compact(targets)
			}
			row[k] = add(targets, after)
		}
		d.next = append(d.next, row)
		d.matched = append(d.matched, matched)
	}
	d.groups = d.alphabet()
	return d, d.size() <= maxDFASize
}

// alphabet is a partition of the runes into groups on which every state
// of an automaton has the same transition: the maximal intervals of runes
// of the same group, and for each group the index of one of its bounds.
// A run's step finds the group of the rune once, and then each state's
// transition on the group (rather than each state's on the rune, where
// classes such as \pL have many intervals).
type alphabet struct {
	intervals []symbolRange
	first     []int
}

// symbolRange is a maximal interval of runes of one group.
type symbolRange struct {
	lo, hi rune
	group  int
}

// newAlphabet is the alphabet of the bounds, where the transitions of the
// intervals of bounds k are the same if keys gives the same text for k.
func newAlphabet(bounds []rune, key func(k int) string) alphabet {
	var a alphabet
	groups := map[string]int{}
	for k, lo := range bounds {
		text := key(k)
		g, ok := groups[text]
		if !ok {
			g = len(a.first)
			groups[text] = g
			a.first = append(a.first, k)
		}
		hi := rune(unicode.MaxRune)
		if k+1 < len(bounds) {
			hi = bounds[k+1] - 1
		}
		if n := len(a.intervals); n > 0 && a.intervals[n-1].group == g {
			a.intervals[n-1].hi = hi
			continue
		}
		a.intervals = append(a.intervals, symbolRange{lo, hi, g})
	}
	return a
}

// groupOf is the group of r.
func (a alphabet) groupOf(r rune) int {
	i, _ := slices.BinarySearchFunc(a.intervals, r,
		func(s symbolRange, r rune) int {
			switch {
			case s.hi < r:
				return -1
			case s.lo > r:
				return 1
			}
			return 0
		})
	return a.intervals[i].group
}

// encode appends the alphabet's text to fields: the number of groups and
// of intervals, then the intervals as lo hi group.
func (a alphabet) encode(fields []string) []string {
	fields = append(fields, strconv.Itoa(len(a.first)),
		strconv.Itoa(len(a.intervals)))
	for _, s := range a.intervals {
		fields = append(fields, strconv.Itoa(int(s.lo)), strconv.Itoa(int(s.hi)),
			strconv.Itoa(s.group))
	}
	return fields
}

// alphabet is the alphabet of d.
func (d *dfa) alphabet() alphabet {
	return newAlphabet(d.bounds, func(k int) string {
		var b strings.Builder
		for q := range d.next {
			b.WriteString(strconv.Itoa(d.next[q][k]))
			b.WriteString(strconv.FormatBool(d.matched[q][k]))
			b.WriteByte(';')
		}
		return b.String()
	})
}

// exceptions is the number of groups on which the transition of each
// state is not its most common one, the size of a choice of a value by
// state and group (go_alphabett::by_transition), at most, if the same
// texts of key give the same value.
func (a alphabet) exceptions(states int, key func(q, k int) string) int {
	n := 0
	for q := 0; q < states; q++ {
		count := map[string]int{}
		common := 0
		for _, k := range a.first {
			text := key(q, k)
			count[text]++
			common = max(common, count[text])
		}
		n += len(a.first) - common
	}
	return n
}

// size is that of a step of a run of d: finding the group of the rune,
// then the state's next state and whether there is a match.
func (d *dfa) size() int {
	return len(d.groups.intervals) + 2*d.groups.exceptions(len(d.next),
		func(q, k int) string {
			return strconv.Itoa(d.next[q][k]) + strconv.FormatBool(d.matched[q][k])
		})
}

// step is the state after q on r, and whether there is a match before r,
// as the converter finds them (through the group of r).
func (d *dfa) step(q int, r rune) (int, bool) {
	k := d.groups.first[d.groups.groupOf(r)]
	return d.next[q][k], d.matched[q][k]
}

// encodeDFA is the text the converter reads (decimal numbers separated by
// spaces): the number of states, the initial states by class (boundary,
// word, newline, other), the alphabet (see alphabet.encode), then for each
// state its atEnd flags by class (0 or 1) and its transitions by group as
// target matched.
func encodeDFA(d *dfa) string {
	flag := func(b bool) string {
		if b {
			return "1"
		}
		return "0"
	}
	fields := []string{strconv.Itoa(len(d.next))}
	for _, q := range d.initial {
		fields = append(fields, strconv.Itoa(q))
	}
	fields = d.groups.encode(fields)
	for q := range d.next {
		for _, e := range d.atEnd[q] {
			fields = append(fields, flag(e))
		}
		for _, k := range d.groups.first {
			fields = append(fields, strconv.Itoa(d.next[q][k]),
				flag(d.matched[q][k]))
		}
	}
	return strings.Join(fields, " ")
}
