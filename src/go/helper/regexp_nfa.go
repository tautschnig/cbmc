// Membership (regexp.MatchString) as a run of the nondeterministic
// automaton, without determinisation: the converter keeps one Boolean per
// state, as the propositional encoding of trace automata in FShell
// (Holzer and Tautschnig) does, and a step computes each as a disjunction
// over the states before. The automaton is the Thompson automaton of the
// pattern, unanchored, so that a match may start anywhere; a match before
// any rune, or at the end, is a match of the text. regexp_dfa_test.go
// checks the run against package regexp.

package main

import (
	"slices"
	"strconv"
	"strings"
	"unicode"
)

// Bound of the runs the helper emits (see nfaRun.size).
const maxNFASize = 8192

// nfaRun is the automaton as the converter runs it. The states it tracks
// are the kernels: the start and the targets of rune edges. Before each
// rune (and at the end), the closure of the active kernels reaches edges
// (states with a rune edge) and possibly the match; the closure depends
// on the classes of the runes before and after (for the assertions),
// through variant. A rune activates the targets of the reached edges whose
// ranges contain it, through the groups of the alphabet.
type nfaRun struct {
	kernels  int
	edges    []nfaEdge
	variants [][]nfaClosure // by variant, by kernel
	variant  [classes][classes]int
	groups   alphabet
}

// nfaEdge is a rune edge: the kernel it leads to and the groups of runes
// it takes.
type nfaEdge struct {
	next   int
	groups []int
}

// nfaClosure is the closure of a kernel: the edges it reaches and whether
// it reaches the match.
type nfaClosure struct {
	edges []int
	match bool
}

// searchNFA returns the run of the automaton of the strings that contain
// a match of pattern, if it is within the bounds.
func searchNFA(pattern string) (*nfaRun, bool) {
	re, ok := parsePattern(pattern)
	if !ok {
		return nil, false
	}
	a, start, ok := buildNFA(re, true)
	if !ok {
		return nil, false
	}
	return newNFARun(a, start)
}

// reverseNFA returns the run of the automaton of the reversed pattern,
// anchored, as findDFAs's backward automaton: run backwards from where a
// match ends, its last match (the leftmost position) is where the
// leftmost-first match that ends there starts (see the comment of
// regexp_dfa.go). Leftmost-first priorities do not matter for that, so
// that the run needs no determinisation.
func reverseNFA(pattern string) (*nfaRun, bool) {
	re, ok := parsePattern(pattern)
	if !ok {
		return nil, false
	}
	a, start, ok := buildNFA(reversed(re), false)
	if !ok {
		return nil, false
	}
	return newNFARun(a, start)
}

// newNFARun returns the run of a from start, if it is within the bounds.
func newNFARun(a *nfa, start int) (*nfaRun, bool) {
	n := &nfaRun{}
	kernel := map[int]int{start: 0}
	kernels := []int{start}
	edge := map[int]int{}
	var edges []int
	for s, st := range a.states {
		if len(st.ranges) == 0 {
			continue
		}
		edge[s] = len(edges)
		edges = append(edges, s)
		if _, ok := kernel[st.next]; !ok {
			kernel[st.next] = len(kernels)
			kernels = append(kernels, st.next)
		}
	}
	n.kernels = len(kernels)
	// The closures by pair of classes, shared by the pairs that give the
	// same closures.
	index := map[string]int{}
	for before := 0; before < classes; before++ {
		for after := 0; after < classes; after++ {
			var rows []nfaClosure
			var key strings.Builder
			for _, k := range kernels {
				list, match := a.closure([]int{k}, before, after, false)
				row := nfaClosure{match: match}
				for _, s := range list {
					row.edges = append(row.edges, edge[s])
				}
				rows = append(rows, row)
				key.WriteString(strconv.FormatBool(match))
				for _, e := range row.edges {
					key.WriteString("," + strconv.Itoa(e))
				}
				key.WriteByte(';')
			}
			v, ok := index[key.String()]
			if !ok {
				v = len(n.variants)
				index[key.String()] = v
				n.variants = append(n.variants, rows)
			}
			n.variant[before][after] = v
		}
	}
	// The groups: runes that every edge takes or not alike.
	cuts := map[rune]bool{0: true}
	for _, s := range edges {
		r := a.states[s].ranges
		for i := 0; i+1 < len(r); i += 2 {
			cuts[r[i]] = true
			if r[i+1] < unicode.MaxRune {
				cuts[r[i+1]+1] = true
			}
		}
	}
	var bounds []rune
	for c := range cuts {
		bounds = append(bounds, c)
	}
	slices.Sort(bounds)
	takes := func(s int, r rune) bool {
		ranges := a.states[s].ranges
		for i := 0; i+1 < len(ranges); i += 2 {
			if ranges[i] <= r && r <= ranges[i+1] {
				return true
			}
		}
		return false
	}
	n.groups = newAlphabet(bounds, func(k int) string {
		var b strings.Builder
		for _, s := range edges {
			b.WriteString(strconv.FormatBool(takes(s, bounds[k])))
		}
		return b.String()
	})
	for _, s := range edges {
		e := nfaEdge{next: kernel[a.states[s].next]}
		for g, k := range n.groups.first {
			if takes(s, bounds[k]) {
				e.groups = append(e.groups, g)
			}
		}
		n.edges = append(n.edges, e)
	}
	return n, n.size() <= maxNFASize
}

// size is that of a step of the run: finding the group of the rune, the
// closures (a disjunct per kernel and edge or match reached, per variant),
// and the edges' targets (a disjunct per edge and group it takes).
func (n *nfaRun) size() int {
	size := len(n.groups.intervals)
	for _, rows := range n.variants {
		for _, row := range rows {
			size += len(row.edges) + 1
		}
	}
	for _, e := range n.edges {
		size += len(e.groups)
	}
	return size
}

// matchRun is the converter's run of n on s (see nfaRun): whether s
// contains a match.
func (n *nfaRun) matchRun(s string) bool {
	matched := false
	n.run(classBoundary, func(yield func(r rune, size int) bool) {
		for _, r := range s {
			if matched || !yield(r, 0) {
				return
			}
		}
	}, classBoundary, func(int) { matched = true })
	return matched
}

// run is the run of n over the runes that runes yields, with before the
// class of the rune before the first and last the class after the last:
// match is called at each position with a match (before each rune, and at
// the end).
func (n *nfaRun) run(before int,
	runes func(yield func(r rune, size int) bool), last int,
	match func(int)) {
	active := make([]bool, n.kernels)
	active[0] = true
	closure := func(after int) ([]bool, bool) {
		reached := make([]bool, len(n.edges))
		match := false
		for k, row := range n.variants[n.variant[before][after]] {
			if !active[k] {
				continue
			}
			match = match || row.match
			for _, e := range row.edges {
				reached[e] = true
			}
		}
		return reached, match
	}
	runes(func(r rune, _ int) bool {
		after := runeClass(r)
		reached, matched := closure(after)
		if matched {
			match(0)
		}
		g := n.groups.groupOf(r)
		next := make([]bool, n.kernels)
		for i, e := range n.edges {
			if reached[i] && slices.Contains(e.groups, g) {
				next[e.next] = true
			}
		}
		active, before = next, after
		return true
	})
	if _, matched := closure(last); matched {
		match(0)
	}
}

// encodeNFA is the text the converter reads (decimal numbers separated by
// spaces): the numbers of kernels, edges and variants, the variant of
// each pair of classes (before, after), the alphabet (see
// alphabet.encode), then for each edge its target kernel, its number of
// groups and the groups, then for each variant and kernel the match flag
// (0 or 1), the number of edges reached and the edges.
func encodeNFA(n *nfaRun) string {
	fields := []string{strconv.Itoa(n.kernels), strconv.Itoa(len(n.edges)),
		strconv.Itoa(len(n.variants))}
	for before := 0; before < classes; before++ {
		for after := 0; after < classes; after++ {
			fields = append(fields, strconv.Itoa(n.variant[before][after]))
		}
	}
	fields = n.groups.encode(fields)
	for _, e := range n.edges {
		fields = append(fields, strconv.Itoa(e.next), strconv.Itoa(len(e.groups)))
		for _, g := range e.groups {
			fields = append(fields, strconv.Itoa(g))
		}
	}
	for _, rows := range n.variants {
		for _, row := range rows {
			match := "0"
			if row.match {
				match = "1"
			}
			fields = append(fields, match, strconv.Itoa(len(row.edges)))
			for _, e := range row.edges {
				fields = append(fields, strconv.Itoa(e))
			}
		}
	}
	return strings.Join(fields, " ")
}
