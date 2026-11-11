// Automata with tags for submatches (flag -regexp-dfa): FindStringSubmatch,
// FindStringSubmatchIndex, FindSubmatchIndex, their FindAll variants, and
// ReplaceAllString with $ expansions. A tagged automaton (Laurikari) is
// the forward automaton of findDFAs whose transitions also say how the
// capture positions of the threads move: a state's threads are numbered
// by their slot in its kernel; each thread carries a register per tag
// (2 per group: start and end, group 0 is the whole match); a transition
// gives, for each slot of the target, the source slot and the tags set at
// the current position, and, for a match before the rune, the source slot
// and tags of the match. Which thread reaches a state first, and thereby
// whose registers it gets, follows the priorities of regexp's
// leftmost-first semantics, as in regexp's Pike machine.

package main

import (
	"regexp"
	"regexp/syntax"
	"slices"
	"strconv"
	"strings"
	"unicode"
	"unicode/utf8"
)

// maxTaggedSize bounds the expressions of a tagged automaton's run: the
// number of registers (slots times tags) times the transitions.
const maxTaggedSize = 50000

// action is where a slot's (or a match's) registers come from: the
// registers of the source slot, with the tags in set replaced by the
// current position. src is -1 for no action.
type action struct {
	src int
	set uint64
}

// tdfa is a tagged automaton (see the file comment and dfa).
type tdfa struct {
	tags    int
	bounds  []rune
	next    [][]int
	matched [][]action   // the match before the rune
	slots   [][][]action // the target's registers
	atEnd   []action     // the match at the end of the text
	initial [classes]int
	width   int // the most slots of a state
}

// thread is a state with rune edges reached by a closure, with the action
// that gives its registers.
type thread struct {
	state int
	from  action
}

// taggedClosure is closure (ordered) that also records, for each state
// reached and for the match, the kernel slot it came from and the tags on
// the path.
func (a *nfa) taggedClosure(kernel []int, before, after int) ([]thread,
	action) {
	seen := map[int]bool{}
	var list []thread
	match := action{src: -1}
	var visit func(s, src int, set uint64)
	visit = func(s, src int, set uint64) {
		if seen[s] || match.src >= 0 {
			return
		}
		seen[s] = true
		st := &a.states[s]
		if st.tag >= 0 {
			set |= 1 << st.tag
		}
		if st.match {
			match = action{src, set}
			return
		}
		if st.assert != 0 && !holds(st.assert, before, after) {
			return
		}
		if len(st.ranges) > 0 {
			list = append(list, thread{s, action{src, set}})
		}
		for _, t := range st.eps {
			visit(t, src, set)
		}
	}
	for slot, s := range kernel {
		visit(s, slot, 0)
	}
	return list, match
}

// taggedDFA returns the tagged automaton of pattern, if it is within the
// bounds.
func taggedDFA(pattern string) (*tdfa, bool) {
	re, ok := parsePattern(pattern)
	if !ok {
		return nil, false
	}
	groups := re.MaxCap() + 1
	if 2*groups > 64 {
		return nil, false
	}
	whole := &syntax.Regexp{Op: syntax.OpCapture, Cap: 0, Sub: []*syntax.Regexp{re}}
	a, start, ok := buildNFA(whole, true)
	if !ok {
		return nil, false
	}
	d := &tdfa{tags: 2 * groups}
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
	add := func(kernel []int, before int) int {
		var b strings.Builder
		for _, s := range kernel {
			b.WriteString(strconv.Itoa(s))
			b.WriteByte(',')
		}
		k := key{b.String(), norm(before)}
		if q, ok := index[k]; ok {
			return q
		}
		index[k] = len(kernels)
		kernels = append(kernels, kernel)
		befores = append(befores, k.before)
		d.width = max(d.width, len(kernel))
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
		_, end := a.taggedClosure(kernel, before, classBoundary)
		d.atEnd = append(d.atEnd, end)
		row := make([]int, len(d.bounds))
		matched := make([]action, len(d.bounds))
		slots := make([][]action, len(d.bounds))
		for k, lo := range d.bounds {
			list, match := a.taggedClosure(kernel, before, norm(runeClass(lo)))
			matched[k] = match
			var targets []int
			seen := map[int]bool{}
			for _, t := range list {
				ranges := a.states[t.state].ranges
				for i := 0; i+1 < len(ranges); i += 2 {
					if ranges[i] <= lo && lo <= ranges[i+1] {
						n := a.states[t.state].next
						if !seen[n] { // the first has the priority
							seen[n] = true
							targets = append(targets, n)
							slots[k] = append(slots[k], t.from)
						}
						break
					}
				}
			}
			row[k] = add(targets, norm(runeClass(lo)))
		}
		d.next = append(d.next, row)
		d.matched = append(d.matched, matched)
		d.slots = append(d.slots, slots)
	}
	return d, d.width*d.tags*d.transitions() <= maxTaggedSize
}

// ttransition is a maximal interval of runes with the same transition.
type ttransition struct {
	lo, hi  rune
	target  int
	matched action
	slots   []action
}

func (d *tdfa) ranges(q int) []ttransition {
	var result []ttransition
	for k, lo := range d.bounds {
		hi := rune(unicode.MaxRune)
		if k+1 < len(d.bounds) {
			hi = d.bounds[k+1] - 1
		}
		t := ttransition{lo, hi, d.next[q][k], d.matched[q][k], d.slots[q][k]}
		if n := len(result); n > 0 && result[n-1].target == t.target &&
			result[n-1].matched == t.matched &&
			slices.Equal(result[n-1].slots, t.slots) {
			result[n-1].hi = hi
			continue
		}
		result = append(result, t)
	}
	return result
}

func (d *tdfa) transitions() int {
	n := 0
	for q := range d.next {
		n += len(d.ranges(q))
	}
	return n
}

// encodeTagged is the text the converter reads (decimal numbers separated
// by spaces): the number of states, of tags and of slots (the most of a
// state), the initial states by class, then for each state the action of
// its match at the end of the text (source slot, -1 for none, and tags),
// its number of transitions and the transitions as lo hi target, the
// action of the match before the rune, the number of slots of the target
// and their actions.
func encodeTagged(d *tdfa) string {
	fields := []string{strconv.Itoa(len(d.next)), strconv.Itoa(d.tags),
		strconv.Itoa(d.width)}
	for _, q := range d.initial {
		fields = append(fields, strconv.Itoa(q))
	}
	act := func(a action) {
		fields = append(fields, strconv.Itoa(a.src),
			strconv.FormatUint(a.set, 10))
	}
	for q := range d.next {
		act(d.atEnd[q])
		rs := d.ranges(q)
		fields = append(fields, strconv.Itoa(len(rs)))
		for _, t := range rs {
			fields = append(fields, strconv.Itoa(int(t.lo)),
				strconv.Itoa(int(t.hi)), strconv.Itoa(t.target))
			act(t.matched)
			fields = append(fields, strconv.Itoa(len(t.slots)))
			for _, s := range t.slots {
				act(s)
			}
		}
	}
	return strings.Join(fields, " ")
}

// templatePieces is the expansion template of ReplaceAllString as pieces:
// a literal text, or a group (Regexp.Expand: $name or ${name}, the longest
// sequence of letters, digits and underscores, a number or a group's name;
// $$ is $; a name that is not a group is empty, a malformed $ is
// literal). Groups are numbers; -1 is a name that is not a group.
type templatePiece struct {
	literal string
	group   int
}

func templatePieces(re *regexp.Regexp, template string) []templatePiece {
	var pieces []templatePiece
	literal := func(s string) {
		if n := len(pieces); n > 0 && pieces[n-1].group < 0 &&
			pieces[n-1].literal != "" {
			pieces[n-1].literal += s
			return
		}
		if s != "" {
			pieces = append(pieces, templatePiece{s, -1})
		}
	}
	for len(template) > 0 {
		before, after, ok := strings.Cut(template, "$")
		if !ok {
			break
		}
		literal(before)
		template = after
		if template != "" && template[0] == '$' {
			literal("$")
			template = template[1:]
			continue
		}
		name, num, rest, ok := extract(template)
		if !ok {
			literal("$") // malformed: the $ is literal
			continue
		}
		template = rest
		if num >= 0 {
			if num < re.NumSubexp()+1 {
				pieces = append(pieces, templatePiece{"", num})
			}
			continue
		}
		if i := re.SubexpIndex(name); i >= 0 {
			pieces = append(pieces, templatePiece{"", i})
		}
	}
	literal(template)
	return pieces
}

// extract is regexp's: the name of a $ expansion at the start of str, its
// number if it is one (else -1), and the rest.
func extract(str string) (name string, num int, rest string, ok bool) {
	if str == "" {
		return
	}
	brace := false
	if str[0] == '{' {
		brace = true
		str = str[1:]
	}
	i := 0
	for i < len(str) {
		r, size := rune(str[i]), 1
		if r >= 0x80 {
			r, size = utf8.DecodeRuneInString(str[i:])
		}
		if !unicode.IsLetter(r) && !unicode.IsDigit(r) && r != '_' {
			break
		}
		i += size
	}
	if i == 0 {
		return // empty name is not okay
	}
	name = str[:i]
	if brace {
		if i >= len(str) || str[i] != '}' {
			return // missing closing brace
		}
		i++
	}
	// Parse number.
	num = 0
	for j := 0; j < len(name); j++ {
		if name[j] < '0' || '9' < name[j] || num >= 1e8 {
			num = -1
			break
		}
		num = num*10 + int(name[j]) - '0'
	}
	// Disallow leading zeros.
	if name[0] == '0' && len(name) > 1 {
		num = -1
	}
	rest = str[i:]
	ok = true
	return
}

// encodeTemplate is the text the converter reads for template pieces: the
// number of pieces, then each as L and the hexadecimal bytes (- if none),
// or G and the group.
func encodeTemplate(pieces []templatePiece) string {
	fields := []string{strconv.Itoa(len(pieces))}
	for _, p := range pieces {
		if p.group >= 0 {
			fields = append(fields, "G", strconv.Itoa(p.group))
			continue
		}
		hex := "-"
		if p.literal != "" {
			hex = ""
			for _, b := range []byte(p.literal) {
				hex += strconv.FormatUint(uint64(b)>>4, 16) +
					strconv.FormatUint(uint64(b)&15, 16)
			}
		}
		fields = append(fields, "L", hex)
	}
	return strings.Join(fields, " ")
}
