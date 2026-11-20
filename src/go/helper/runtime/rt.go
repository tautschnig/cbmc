// Package rt is the runtime support of CBMC's Go front-end: operations on
// strings that need loops, written in the subset of Go the front-end
// converts. cbmc-go-helper type-checks it as package "cprover/rt" next to
// the program, and the front-end converts it with the program and calls
// these functions where the specification requires (src/go/go_convert.cpp).
//
// Each function cites the section of the Go specification (go1.27) that
// defines the operation. Loops run once per byte or rune, so verifying a
// program that uses them needs a loop bound at least the string length.
package rt

import "unsafe"

// StringEqual reports whether a and b are equal (Go1.27
// §Comparison_operators: "Two string values are compared lexically
// byte-wise.").
func StringEqual(a, b string) bool {
	if len(a) != len(b) {
		return false
	}
	for i := 0; i < len(a); i++ {
		if a[i] != b[i] {
			return false
		}
	}
	return true
}

// StringLess reports whether a < b (Go1.27 §Comparison_operators: "String
// types are comparable and ordered. Two string values are compared
// lexically byte-wise.").
func StringLess(a, b string) bool {
	n := min(len(a), len(b))
	for i := 0; i < n; i++ {
		if a[i] != b[i] {
			return a[i] < b[i]
		}
	}
	return len(a) < len(b)
}

const (
	runeError = 0xFFFD   // the Unicode replacement character
	maxRune   = 0x10FFFF // the largest Unicode code point
)

// DecodeRune decodes the UTF-8 encoded code point that starts at byte index
// i of s, returning it and its length in bytes. Go1.27 §For_range: "If the
// iteration encounters an invalid UTF-8 sequence, the second value will be
// 0xFFFD, the Unicode replacement character, and the next iteration will
// advance a single byte in the string." Valid sequences are those of the
// Unicode standard: shortest form, at most 0x10FFFF, and no surrogates.
func DecodeRune(s string, i int) (rune, int) {
	b0 := s[i]
	if b0 < 0x80 {
		return rune(b0), 1
	}
	var n int
	var r rune
	var lo byte = 0x80 // bounds of the second byte
	var hi byte = 0xBF
	switch {
	case b0 >= 0xC2 && b0 <= 0xDF:
		n, r = 2, rune(b0&0x1F)
	case b0 >= 0xE0 && b0 <= 0xEF:
		n, r = 3, rune(b0&0x0F)
		if b0 == 0xE0 {
			lo = 0xA0 // not overlong
		} else if b0 == 0xED {
			hi = 0x9F // not a surrogate
		}
	case b0 >= 0xF0 && b0 <= 0xF4:
		n, r = 4, rune(b0&0x07)
		if b0 == 0xF0 {
			lo = 0x90 // not overlong
		} else if b0 == 0xF4 {
			hi = 0x8F // at most 0x10FFFF
		}
	default:
		return runeError, 1
	}
	if i+n > len(s) {
		return runeError, 1
	}
	for k := 1; k < n; k++ {
		b := s[i+k]
		if (k == 1 && (b < lo || b > hi)) || (k > 1 && (b < 0x80 || b > 0xBF)) {
			return runeError, 1
		}
		r = r<<6 | rune(b&0x3F)
	}
	return r, n
}

// EncodeRune returns the UTF-8 encoding of r. Go1.27
// §Conversions_to_and_from_a_string_type: "an integer value may be converted
// to a string type. This form of conversion yields a string containing the
// (possibly multi-byte) UTF-8 representation of the Unicode code point with
// the given integer value. Values outside the range of valid Unicode code
// points are converted to "\uFFFD"." The front-end passes -1 for integers
// that do not fit in a rune. Surrogates are not valid code points either.
func EncodeRune(r rune) string {
	if r < 0 || r > maxRune || (r >= 0xD800 && r <= 0xDFFF) {
		r = runeError
	}
	switch {
	case r < 0x80:
		return string([]byte{byte(r)})
	case r < 0x800:
		return string([]byte{0xC0 | byte(r>>6), 0x80 | byte(r)&0x3F})
	case r < 0x10000:
		return string([]byte{0xE0 | byte(r>>12), 0x80 | byte(r>>6)&0x3F,
			0x80 | byte(r)&0x3F})
	default:
		return string([]byte{0xF0 | byte(r>>18), 0x80 | byte(r>>12)&0x3F,
			0x80 | byte(r>>6)&0x3F, 0x80 | byte(r)&0x3F})
	}
}

// StringToRunes converts s to its code points (Go1.27
// §Conversions_to_and_from_a_string_type).
func StringToRunes(s string) []rune {
	runes := []rune{}
	for i := 0; i < len(s); {
		r, n := DecodeRune(s, i)
		runes = append(runes, r)
		i += n
	}
	return runes
}

// RunesToString converts code points to a string: "Converting a slice of
// runes to a string type yields a string that is the concatenation of the
// individual rune values converted to strings."
func RunesToString(runes []rune) string {
	s := ""
	for _, r := range runes {
		s += EncodeRune(r)
	}
	return s
}

// Floating-point helpers for ComplexDiv.

func isNaN(f float64) bool { return f != f }

func isInf(f float64) bool { return f > maxFloat64 || f < -maxFloat64 }

func isFinite(f float64) bool { return !isNaN(f) && !isInf(f) }

const maxFloat64 = 0x1p1023 * (1 + (1 - 0x1p-52))

// posInf returns +Inf. (The runtime package has no package-level variables:
// only the program's are initialised.)
func posInf() float64 {
	zero := 0.0
	return 1 / zero
}

// signBit reports whether f is negative, -0 included (NaN signs do not
// matter here).
func signBit(f float64) bool { return f < 0 || (f == 0 && 1/f < 0) }

// copySign returns x with the sign of y.
func copySign(x, y float64) float64 {
	if signBit(x) != signBit(y) {
		return -x
	}
	return x
}

func abs(f float64) float64 {
	if signBit(f) {
		return -f
	}
	return f
}

// infToOne returns a signed 1 for an infinity and a signed 0 otherwise,
// with the sign of f.
func infToOne(f float64) float64 {
	g := 0.0
	if isInf(f) {
		g = 1.0
	}
	return copySign(g, f)
}

// ComplexDiv returns n/m. Go1.27 §Arithmetic_operators: "The result of a
// floating-point or complex division by zero is not specified beyond the
// IEEE 754 standard". The specification does not fix the algorithm; this
// one gives the results of gc, the reference implementation, which divides
// complex64 values as complex128 values: Smith's algorithm (Robert L.
// Smith, Algorithm 116: Complex division, Commun. ACM 5(8):435, 1962),
// with results that are NaN in both parts corrected to infinities and
// zeros as in C99 (ISO/IEC 9899:1999 G.5.1).
func ComplexDiv(n, m complex128) complex128 {
	a, b := real(n), imag(n)
	c, d := real(m), imag(m)
	var e, f float64
	if abs(c) >= abs(d) {
		ratio := d / c
		denom := c + ratio*d
		e = (a + b*ratio) / denom
		f = (b - a*ratio) / denom
	} else {
		ratio := c / d
		denom := d + ratio*c
		e = (a*ratio + b) / denom
		f = (b*ratio - a) / denom
	}
	if isNaN(e) && isNaN(f) {
		switch {
		case m == 0 && (!isNaN(a) || !isNaN(b)):
			e = copySign(posInf(), c) * a
			f = copySign(posInf(), c) * b
		case (isInf(a) || isInf(b)) && isFinite(c) && isFinite(d):
			a = infToOne(a)
			b = infToOne(b)
			e = posInf() * (a*c + b*d)
			f = posInf() * (b*c - a*d)
		case (isInf(c) || isInf(d)) && isFinite(a) && isFinite(b):
			c = infToOne(c)
			d = infToOne(d)
			e = 0 * (a*c + b*d)
			f = 0 * (b*c - a*d)
		}
	}
	return complex(e, f)
}

// Error is the type of the values of run-time panics (Go1.27
// §Run_time_panics: "Execution errors such as attempting to index an array
// out of bounds trigger a run-time panic equivalent to a call of the
// built-in function panic with a value of the implementation-defined
// interface type runtime.Error. That type satisfies the predeclared
// interface type error."). The message is gc's.
type Error struct{ msg string }

// Error returns the message of the run-time error.
func (e Error) Error() string { return e.msg }

// RuntimeError distinguishes run-time errors, as in package runtime.
func (e Error) RuntimeError() {}

// Intrinsics, whose bodies the front-end generates (go_convertert::
// intrinsic_body): they are not expressible in the Go it converts.

// Comparable reports whether the dynamic type of x is comparable (Go1.27
// §Comparison_operators), or x is nil; the standard library uses
// reflection for this.
func Comparable(x any) bool

// SliceLen returns the length of the slice x (of any slice type), as
// reflectlite.ValueOf(x).Len(), which panics if x is not a slice.
func SliceLen(x any) int

// SliceSwap swaps the elements i and j of the slice x (of any slice
// type), as the function that reflectlite.Swapper(x) returns, which
// panics if x is not a slice or i or j is out of range.
func SliceSwap(x any, i, j int)

// SameType reports whether x and y have the same dynamic type (both are
// nil, or neither is and their types are identical, Go1.27
// §Type_identity); package sync/atomic uses unsafe for this.
func SameType(x, y any) bool

// AsTarget checks target for errors.As: 0 if it is a non-nil pointer to
// an interface type or to a type that implements error, 1 if it is not a
// non-nil pointer, 2 otherwise (package errors uses reflection for this).
func AsTarget(target any) int

// AsAssign sets *target to err if err's dynamic type is assignable to the
// element type of target's pointer type (Go1.27 §Assignability), and
// reports whether it did (errors.As; target is valid, see AsTarget).
func AsAssign(target any, err error) bool

// Float64bits returns the IEEE 754 binary representation of f, as
// math.Float64bits.
func Float64bits(f float64) uint64

// Float64frombits returns the float64 with representation b.
func Float64frombits(b uint64) float64

// Float32bits returns the IEEE 754 binary representation of f.
func Float32bits(f float32) uint32

// Float32frombits returns the float32 with representation b.
func Float32frombits(b uint32) float32

// RegexpMatchNFA reports whether the runes of s contain a match of the
// nondeterministic automaton nfa, a constant (helper/regexp_nfa.go,
// encodeNFA): the helper's translation of X.MatchString(s) with
// -regexp-dfa. The converter generates the run
// (go_convertert::convert_regexp_dfa).
func RegexpMatchNFA(nfa, s string) bool

// RegexpMatchNFAErr is RegexpMatchNFA with a nil error, for the functions
// regexp.MatchString and regexp.Match; the subject may also be a []byte
// (also for the other RegexpMatch and RegexpFind intrinsics).
func RegexpMatchNFAErr(nfa, s string) (bool, error)

// RegexpFindIndexDFA is the leftmost-first match of s as FindStringIndex
// (and FindIndex) return it, found by the automata forward and backward
// (helper/regexp_dfa.go, findDFAs); the converter generates the runs.
func RegexpFindIndexDFA(forward, backward, s string) []int

// RegexpFindStringDFA is the text of that match, as FindString returns
// it.
func RegexpFindStringDFA(forward, backward, s string) string

// RegexpFindAllIndexDFA is FindAllStringIndex(s, n) (and FindAllIndex)
// with the automata of RegexpFindIndexDFA.
func RegexpFindAllIndexDFA(forward, backward, s string, n int) [][]int

// RegexpFindAllStringDFA is FindAllString(s, n).
func RegexpFindAllStringDFA(forward, backward, s string, n int) []string

// RegexpReplaceAllDFA is ReplaceAllLiteralString(src, repl) (and
// ReplaceAllString for a repl without $).
func RegexpReplaceAllDFA(forward, backward, src, repl string) string

// RegexpSubmatchIndexDFA is FindStringSubmatchIndex(s) (and
// FindSubmatchIndex), found by the tagged automaton tagged
// (helper/regexp_tagged.go).
func RegexpSubmatchIndexDFA(tagged, s string) []int

// RegexpSubmatchStringDFA is FindStringSubmatch(s).
func RegexpSubmatchStringDFA(tagged, s string) []string

// RegexpFindAllSubmatchIndexDFA is FindAllStringSubmatchIndex(s, n) (and
// FindAllSubmatchIndex).
func RegexpFindAllSubmatchIndexDFA(tagged, s string, n int) [][]int

// RegexpFindAllSubmatchStringDFA is FindAllStringSubmatch(s, n).
func RegexpFindAllSubmatchStringDFA(tagged, s string, n int) [][]string

// RegexpReplaceAllTemplateDFA is ReplaceAllString(src, template) for a
// constant template with $ expansions, given as its pieces (helper/
// regexp_tagged.go, encodeTemplate).
func RegexpReplaceAllTemplateDFA(tagged, pieces, src string) string

// RegexpFindBytesDFA is Find(b), RegexpFindAllBytesDFA FindAll(b, n),
// RegexpReplaceAllBytesDFA ReplaceAllLiteral(src, repl) (and ReplaceAll
// for a constant repl without $), with the automata of
// RegexpFindIndexDFA.
func RegexpFindBytesDFA(forward, backward string, b []byte) []byte
func RegexpFindAllBytesDFA(forward, backward string, b []byte, n int) [][]byte
func RegexpReplaceAllBytesDFA(forward, backward string, src, repl []byte) []byte

// RegexpReplaceAllFuncDFA is ReplaceAllStringFunc(src, repl) (and
// ReplaceAllFunc for a []byte src and repl) with the automata of
// RegexpFindIndexDFA: repl is called on each match where regexp calls it.
func RegexpReplaceAllFuncDFA(forward, backward string, src, repl any) any

// RegexpSliceBytes is b[start:end], the argument of ReplaceAllFunc's repl.
func RegexpSliceBytes(b []byte, start, end int) []byte { return b[start:end] }

// RegexpSplitDFA is Split(s, n) for a non-empty pattern, from the matches
// of RegexpFindAllIndexDFA (see RegexpSplitter).
func RegexpSplitDFA(forward, backward, s string, n int) []string

// RegexpSubmatchBytesDFA is FindSubmatch(b), RegexpFindAllSubmatchBytesDFA
// FindAllSubmatch(b, n), RegexpReplaceAllTemplateBytesDFA ReplaceAll(src,
// template) for a constant template with $ expansions, with the tagged
// automaton of RegexpSubmatchIndexDFA.
func RegexpSubmatchBytesDFA(tagged string, b []byte) [][]byte
func RegexpFindAllSubmatchBytesDFA(tagged string, b []byte, n int) [][][]byte
func RegexpReplaceAllTemplateBytesDFA(tagged, pieces string, src []byte) []byte

// RegexpSplitter is the state of regexp's Split(s, n) for a non-empty
// pattern, which RegexpSplitAdd advances for each match of
// FindAllStringIndex(s, n), in a single loop with the search for them
// (go_convertert::convert_regexp_dfa), and RegexpSplitEnd finishes.
type RegexpSplitter struct {
	Pieces   []string
	Beg, End int
}

// RegexpSplitAdd is the body of Split's loop over the matches, for the
// match from start to end.
func RegexpSplitAdd(p RegexpSplitter, s string, n, start, end int) RegexpSplitter {
	if n > 0 && len(p.Pieces) == n-1 {
		return p // Split's break
	}
	p.End = start
	if end != 0 {
		// By appending (see RegexpSubmatchStrings).
		p.Pieces = append(p.Pieces, s[p.Beg:p.End])
	}
	p.Beg = end
	return p
}

// RegexpSplitEnd is Split's result after its loop.
func RegexpSplitEnd(p RegexpSplitter, s string, n int) []string {
	if n == 0 {
		return nil
	}
	if len(s) == 0 {
		return []string{""}
	}
	if p.End != len(s) {
		p.Pieces = append(p.Pieces, s[p.Beg:])
	}
	return p.Pieces
}

// RegexpBytesResult is Find's result on b for a match from start to end,
// or none if start is negative.
func RegexpBytesResult(b []byte, start, end int) []byte {
	if start < 0 {
		return nil
	}
	return b[start:end:end]
}

// RegexpAppendBytes appends the match from start to end of b to matches,
// as FindAll does.
func RegexpAppendBytes(matches [][]byte, b []byte, start, end int) [][]byte {
	return append(matches, b[start:end:end])
}

// RegexpSubmatchBytes is FindSubmatch's result on b for match a.
func RegexpSubmatchBytes(b []byte, a []int) [][]byte {
	if a == nil {
		return nil
	}
	var result [][]byte
	for i := 0; i+1 < len(a); i += 2 {
		var group []byte
		if a[i] >= 0 {
			group = b[a[i]:a[i+1]:a[i+1]]
		}
		result = append(result, group)
	}
	return result
}

// RegexpAppendSubmatchBytes appends the groups of match a of b to matches.
func RegexpAppendSubmatchBytes(matches [][][]byte, b []byte,
	a []int) [][][]byte {
	return append(matches, RegexpSubmatchBytes(b, a))
}

// RegexpReplacePieceBytes appends to buf the bytes of src from last to
// start, and repl if insert, as regexp's replaceAll does for ReplaceAll.
func RegexpReplacePieceBytes(buf, src []byte, last, start int, repl []byte,
	insert bool) []byte {
	buf = append(buf, src[last:start]...)
	if insert {
		buf = append(buf, repl...)
	}
	return buf
}

// RegexpAppendGroupBytes appends to buf the bytes of src from start to
// end, if start is not negative (expand of ReplaceAll).
func RegexpAppendGroupBytes(buf, src []byte, start, end int) []byte {
	if start < 0 {
		return buf
	}
	return append(buf, src[start:end]...)
}

// RegexpAppendTextBytes appends the bytes of s to buf.
func RegexpAppendTextBytes(buf []byte, s string) []byte {
	return append(buf, s...)
}

// RegexpAppendInt appends v to a.
func RegexpAppendInt(a []int, v int) []int { return append(a, v) }

// RegexpSubmatchStrings is the texts of the groups of match a of s, ""
// for those that did not take part, as FindStringSubmatch returns them
// (nil for no match).
func RegexpSubmatchStrings(s string, a []int) []string {
	if a == nil {
		return nil
	}
	// By appending: make with a length that is not constant zeroes an
	// array of strings with a quantifier under SMT back ends, which z3
	// cannot decide.
	var result []string
	for i := 0; i+1 < len(a); i += 2 {
		group := ""
		if a[i] >= 0 {
			group = s[a[i]:a[i+1]]
		}
		result = append(result, group)
	}
	return result
}

// RegexpAppendIndices appends match a to matches.
func RegexpAppendIndices(matches [][]int, a []int) [][]int {
	return append(matches, a)
}

// RegexpAppendStrings appends the texts of match a of s to matches.
func RegexpAppendStrings(matches [][]string, s string, a []int) [][]string {
	return append(matches, RegexpSubmatchStrings(s, a))
}

// RegexpAppendGroup appends to buf the text of s from start to end, if
// start is not negative.
func RegexpAppendGroup(buf, s string, start, end int) string {
	if start < 0 {
		return buf
	}
	return buf + s[start:end]
}

// RegexpAppendIndex appends the match from start to end to matches.
func RegexpAppendIndex(matches [][]int, start, end int) [][]int {
	return append(matches, []int{start, end})
}

// RegexpAppendString appends the text of the match from start to end of
// s to matches.
func RegexpAppendString(matches []string, s string, start, end int) []string {
	return append(matches, s[start:end])
}

// RegexpReplacePiece appends to buf the text of src from last to start,
// and repl if insert.
func RegexpReplacePiece(buf, src string, last, start int, repl string,
	insert bool) string {
	buf += src[last:start]
	if insert {
		buf += repl
	}
	return buf
}

// RegexpIndexResult is FindStringIndex's result for a match from start to
// end, or none if start is negative.
func RegexpIndexResult(start, end int) []int {
	if start < 0 {
		return nil
	}
	return []int{start, end}
}

// RegexpStringResult is FindString's result on s for a match from start
// to end, or none if start is negative.
func RegexpStringResult(s string, start, end int) string {
	if start < 0 {
		return ""
	}
	return s[start:end]
}

// DecodeLastRune returns the rune that ends at s[end-1] and its width, as
// utf8.DecodeLastRuneInString(s[:end]) does (0 < end <= len(s)): for an
// invalid encoding, U+FFFD and 1. Package regexp decodes the same runes
// backwards as DecodeRune does forwards.
func DecodeLastRune(s string, end int) (rune, int) {
	if s[end-1] < 0x80 {
		return rune(s[end-1]), 1
	}
	lim := max(end-4, 0)
	start := end - 1
	for start--; start >= lim; start-- {
		if s[start]&0xC0 != 0x80 {
			break
		}
	}
	start = max(start, 0)
	r, size := DecodeRune(s[:end], start)
	if start+size != end {
		return runeError, 1
	}
	return r, size
}

// Operations of the models of sync and sync/atomic, whose calls (as
// statements) the front-end converts (go_convertert::
// convert_intrinsic_call); the bodies are not used.

// AtomicBegin starts an atomic section: no other goroutine runs until the
// matching AtomicEnd. A section must not panic.
func AtomicBegin() {}

// AtomicEnd ends the atomic section that AtomicBegin started.
func AtomicEnd() {}

// RaceRead and RaceWrite are a plain access (a read or a write) of the
// variable that p points to for the data-race check (--go-race-check), as
// the race package's Read and Write annotate one under gc's -race;
// otherwise they do nothing (the converter replaces the calls).
func RaceRead(p any)  {}
func RaceWrite(p any) {}

// AtomicObserve, in an atomic section: if cond holds, the section only
// observes the state it reads and does not synchronise (a failing
// TryLock), for the data-race check of the memory model
// (--data-race-check; the converter replaces the call).
func AtomicObserve(cond bool) {}

// AtomicBeginWhen starts an atomic section once cond holds, as
// AtomicBegin: the goroutine blocks until then (only the executions in
// which cond holds continue), and if all goroutines block forever, the
// deadlock is reported.
func AtomicBeginWhen(cond bool) {}

// GodebugKnown reports whether the program has set, unset or cleared the
// environment variable GODEBUG (package syscall's model), and Godebug is
// its value then ("" if unset). Otherwise GODEBUG has an arbitrary value
// (see internal/godebug's model). Both are accessed in atomic sections.
var (
	GodebugKnown bool
	Godebug      string
)

// Fatal reports a fatal error with constant message msg and stops the
// program, as the runtime's fatal errors (which deferred functions cannot
// recover from) do: a failing property of class "fatal".
func Fatal(msg string) { panic(msg) }

// Capacities of append. Go1.27 §Appending_and_copying_slices: "If the
// capacity of s is not large enough to fit the additional values, append
// allocates a new, sufficiently large underlying array". The spec leaves
// the capacity open; the functions below give the capacities gc go1.27
// chooses (runtime/slice.go, runtime/msize.go and the stack allocation of
// backing stores in cmd/compile), which rt_test.go checks against the gc
// that builds it. They have no loops, so that they need no unwinding.

// GrowCapGC returns the capacity runtime.growslice gives a slice of
// elements of size bytes (with pointers or not) that has capacity oldCap
// and must grow to length newLen.
func GrowCapGC(newLen, oldCap, size int, pointers bool) int {
	if size == 0 {
		return newLen
	}
	newcap := nextSliceCap(newLen, oldCap)
	return int(roundUpSize(uintptr(newcap)*uintptr(size), !pointers) / uintptr(size))
}

// StackCapGC returns the capacity of the stack buffer that gc may give
// the backing store of a slice of elements of size bytes that does not
// escape (cmd/compile/internal/ssagen getBackingStoreInfo: 32 bytes, the
// default of -d=variablemakethreshold), or 0 if there is none. gc uses it
// for the first append to an empty slice that fits.
func StackCapGC(size int) int {
	if size == 0 || size > stackBufferSize {
		return 0
	}
	return stackBufferSize / size
}

// RoundUpCapGC returns the capacity runtime.growsliceBuf gives a slice of
// length newLen that fits in its stack buffer (StackCapGC), which is also
// the capacity runtime.moveSliceNoCap gives such a slice when moving it to
// the heap.
func RoundUpCapGC(newLen, size int, pointers bool) int {
	return int(roundUpSize(uintptr(newLen)*uintptr(size), !pointers) / uintptr(size))
}

const stackBufferSize = 32

// GrowCapTinyGo returns the capacity TinyGo's runtime.sliceGrow (TinyGo
// 0.44, src/runtime/slice.go) gives a slice that must grow to length
// newLen: the smallest power of two above newLen (1 << bits.Len(newLen)),
// whatever the element type. rt_tinygo_test.go checks it against the
// TinyGo that runs it.
func GrowCapTinyGo(newLen int) int {
	return 1 << bitLen(uint(newLen))
}

// bitLen is math/bits.Len: the number of bits needed to represent x, by a
// binary search without loops (x>>32 is 0 for 32-bit uint).
func bitLen(x uint) int {
	n := 0
	if x>>32 != 0 {
		x >>= 32
		n += 32
	}
	if x>>16 != 0 {
		x >>= 16
		n += 16
	}
	if x>>8 != 0 {
		x >>= 8
		n += 8
	}
	if x>>4 != 0 {
		x >>= 4
		n += 4
	}
	if x>>2 != 0 {
		x >>= 2
		n += 2
	}
	if x>>1 != 0 {
		x >>= 1
		n++
	}
	return n + int(x)
}

// GopherJS (which compiles Go to JavaScript) is not modelled: its
// $calculateNewCapacity (compiler/prelude/prelude.js) gives
// max(newLen, oldCap < 1024 ? 2*oldCap : floor(oldCap*5/4)), without
// rounding to size classes, so that --go-compiler any covers it.

// nextSliceCap is runtime.nextslicecap, with its loop unrolled: newLen is
// at most twice oldCap there, and each step grows newcap by more than a
// quarter, so that four steps (1.25^4 > 2) reach newLen.
func nextSliceCap(newLen, oldCap int) int {
	newcap := oldCap
	doublecap := newcap + newcap
	if newLen > doublecap {
		return newLen
	}
	const threshold = 256
	if oldCap < threshold {
		return doublecap
	}
	newcap += (newcap + 3*threshold) >> 2
	if uint(newcap) < uint(newLen) {
		newcap += (newcap + 3*threshold) >> 2
		if uint(newcap) < uint(newLen) {
			newcap += (newcap + 3*threshold) >> 2
			if uint(newcap) < uint(newLen) {
				newcap += (newcap + 3*threshold) >> 2
			}
		}
	}
	if newcap <= 0 {
		return newLen
	}
	return newcap
}

const (
	ptrSize                = 4 << (^uintptr(0) >> 63)
	maxSmallSize           = 32768
	mallocHeaderSize       = 8
	minSizeForMallocHeader = ptrSize * 8 * ptrSize
	pageSize               = 8192
)

// roundUpSize is runtime.roundupsize: the size of the memory block that
// mallocgc allocates for size bytes, less its malloc header if any.
func roundUpSize(size uintptr, noscan bool) uintptr {
	reqSize := size
	if reqSize <= maxSmallSize-mallocHeaderSize {
		if !noscan && reqSize > minSizeForMallocHeader {
			reqSize += mallocHeaderSize
		}
		return sizeClass(reqSize) - (reqSize - size)
	}
	reqSize += pageSize - 1
	if reqSize < size {
		return size
	}
	return reqSize &^ (pageSize - 1)
}

// sizeClass returns the smallest of gc's size classes
// (internal/runtime/gc/sizeclasses.go) of at least size bytes.
func sizeClass(size uintptr) uintptr {
	if size > maxSmallSize {
		return size
	}
	// On 16 bits (size and the classes are at most 32768 here), which makes
	// the encoding of the comparisons and of the result a quarter of a
	// 64-bit one.
	s := uint16(size)
	var class uint16
	switch {
	case s == 0:
		class = 0
	case s <= 8:
		class = 8
	case s <= 16:
		class = 16
	case s <= 24:
		class = 24
	case s <= 32:
		class = 32
	case s <= 48:
		class = 48
	case s <= 64:
		class = 64
	case s <= 80:
		class = 80
	case s <= 96:
		class = 96
	case s <= 112:
		class = 112
	case s <= 128:
		class = 128
	case s <= 144:
		class = 144
	case s <= 160:
		class = 160
	case s <= 176:
		class = 176
	case s <= 192:
		class = 192
	case s <= 208:
		class = 208
	case s <= 224:
		class = 224
	case s <= 240:
		class = 240
	case s <= 256:
		class = 256
	case s <= 288:
		class = 288
	case s <= 320:
		class = 320
	case s <= 352:
		class = 352
	case s <= 384:
		class = 384
	case s <= 416:
		class = 416
	case s <= 448:
		class = 448
	case s <= 480:
		class = 480
	case s <= 512:
		class = 512
	case s <= 576:
		class = 576
	case s <= 640:
		class = 640
	case s <= 704:
		class = 704
	case s <= 768:
		class = 768
	case s <= 896:
		class = 896
	case s <= 1024:
		class = 1024
	case s <= 1152:
		class = 1152
	case s <= 1280:
		class = 1280
	case s <= 1408:
		class = 1408
	case s <= 1536:
		class = 1536
	case s <= 1792:
		class = 1792
	case s <= 2048:
		class = 2048
	case s <= 2304:
		class = 2304
	case s <= 2688:
		class = 2688
	case s <= 3072:
		class = 3072
	case s <= 3200:
		class = 3200
	case s <= 3456:
		class = 3456
	case s <= 4096:
		class = 4096
	case s <= 4864:
		class = 4864
	case s <= 5376:
		class = 5376
	case s <= 6144:
		class = 6144
	case s <= 6528:
		class = 6528
	case s <= 6784:
		class = 6784
	case s <= 6912:
		class = 6912
	case s <= 8192:
		class = 8192
	case s <= 9472:
		class = 9472
	case s <= 9728:
		class = 9728
	case s <= 10240:
		class = 10240
	case s <= 10880:
		class = 10880
	case s <= 12288:
		class = 12288
	case s <= 13568:
		class = 13568
	case s <= 14336:
		class = 14336
	case s <= 16384:
		class = 16384
	case s <= 18432:
		class = 18432
	case s <= 19072:
		class = 19072
	case s <= 20480:
		class = 20480
	case s <= 21760:
		class = 21760
	case s <= 24576:
		class = 24576
	case s <= 27264:
		class = 27264
	case s <= 28672:
		class = 28672
	case s <= 32768:
		class = 32768
	}
	return uintptr(class)
}

// Unsupported reports, with constant description what, an operation that
// a model does not support: a failing property (of class "unsupported",
// as for calls of functions without a model), after which the path stops.
func Unsupported(what string) { panic(what) }

// Assume restricts the executions to those in which cond holds, and
// Assert checks that cond holds (with the constant message msg): the
// converter replaces the calls, as those of package cprover.
func Assume(cond bool)             {}
func Assert(cond bool, msg string) {}

// HavocObject gives the object that p points to an arbitrary value, and
// HavocSlice the size bytes from p (only with --go-modular; the converter
// replaces the calls).
func HavocObject(p unsafe.Pointer)              {}
func HavocSlice(p unsafe.Pointer, size uintptr) {}

// HavocObjectNow and HavocSliceNow are HavocObject and HavocSlice also
// without --go-modular (for Environment).
func HavocObjectNow(p unsafe.Pointer)              {}
func HavocSliceNow(p unsafe.Pointer, size uintptr) {}

// Offset is p's offset in its object, and ObjectSize the size of the
// object (the converter replaces the calls).
func Offset(p unsafe.Pointer) uintptr     { return 0 }
func ObjectSize(p unsafe.Pointer) uintptr { return 0 }
func whole(p unsafe.Pointer, size uintptr) bool {
	return Offset(p) == 0 && size == ObjectSize(p)
}

// Lock invariants (cprover.LockInvariant): a mutex, its invariant, and
// the objects (or parts of objects: data[i] has size[i] bytes) it
// protects.
type lockInvariant struct {
	m    unsafe.Pointer
	inv  func() bool
	data [4]unsafe.Pointer
	size [4]uintptr
	// for each object, if not nil, a function that gives it an arbitrary
	// value of its type (else, its bytes get arbitrary values)
	havoc [4]func(unsafe.Pointer)
	// the objects whose owner other goroutines may change while they hold
	// m (LockTransfers)
	transfers [4]unsafe.Pointer
	// if not nil, checks the invariant (LockInvariantCheck)
	check func()
}

// The check of the next lock invariant of mutex m (LockInvariantCheck).
var pendingCheck struct {
	m     unsafe.Pointer
	check func()
}

// LockInvariantCheck: the next LockInvariant of m is checked by check.
func LockInvariantCheck(m unsafe.Pointer, check func()) {
	pendingCheck.m = m
	pendingCheck.check = check
}

var (
	lockInvariants     [4]lockInvariant
	lockInvariantCount int
)

// LockInvariant declares that the mutex m protects (owns) the objects that
// d0 to d3 (if not nil) point to, with invariant inv: it holds now and at
// each Unlock (both checked), and after each Lock (assumed; with
// --go-modular, with arbitrary values of the protected objects, which
// other goroutines may have changed while they held m: HavocObject does
// nothing otherwise). s0 to s3 are the sizes of *d0 to *d3. A field (such
// as &x.f) protects that part of its object only, a region: r0 to r3 are
// the regions' numbers (see CheckAccess), which the converter determines,
// or -1 for whole objects. h0 to h3, if not nil, give *d0 to *d3
// arbitrary values of their types (the converter generates them, with
// --go-modular, for types without references), which is cheaper than
// arbitrary bytes.
func LockInvariant(m unsafe.Pointer, inv func() bool,
	d0, d1, d2, d3 unsafe.Pointer, s0, s1, s2, s3 uintptr,
	h0, h1, h2, h3 func(unsafe.Pointer), r0, r1, r2, r3 int) {
	if lockInvariantCount == len(lockInvariants) {
		Unsupported("more than 4 lock invariants")
	}
	var check func()
	if pendingCheck.m == m {
		check = pendingCheck.check
		pendingCheck.m = nil
	}
	protect(d0, s0, r0, syncOwner(m))
	protect(d1, s1, r1, syncOwner(m))
	protect(d2, s2, r2, syncOwner(m))
	protect(d3, s3, r3, syncOwner(m))
	// (where it is declared, also the goroutine's objects, such as those it
	// freezes afterwards)
	invariantOf = syncOwner(m)
	invariantDeclared = true
	if check != nil {
		check()
	} else {
		Assert(inv(), "the lock invariant holds where it is declared")
	}
	invariantOf = 0
	invariantDeclared = false
	lockInvariants[lockInvariantCount] = lockInvariant{m, inv,
		[4]unsafe.Pointer{d0, d1, d2, d3}, [4]uintptr{s0, s1, s2, s3},
		[4]func(unsafe.Pointer){h0, h1, h2, h3}, [4]unsafe.Pointer{}, check}
	lockInvariantCount++
}

// protect gives the object of p (if region r is negative), or else region
// r of it (the size bytes from p), the owner o.
func protect(p unsafe.Pointer, size uintptr, r int, o uintptr) {
	if p == nil {
		return
	}
	if r < 0 {
		setOwner(p, o)
		return
	}
	if Modular() {
		// the owner of the bytes of the field (of this object, not of all
		// fields of region r in the allocation, such as those of the other
		// elements of an array)
		SetSplit(p)
		SetPartOwner(p, size, o)
		return
	}
	if GetOwner(p) != ownerSplit {
		// the rest of the object keeps its owner
		SetRegionOwner(p, 0, GetOwner(p))
		SetOwner(p, ownerSplit)
	}
	SetRegionOwner(p, r, o)
}

// LockAcquired, in the atomic section of Lock: the goroutine holds m, and
// the protected objects have arbitrary values that satisfy the invariant.
func LockAcquired(m unsafe.Pointer) {
	switch uintptr(0) {
	case ownerHeld[0]:
		ownerHeld[0] = uintptr(m)
	case ownerHeld[1]:
		ownerHeld[1] = uintptr(m)
	case ownerHeld[2]:
		ownerHeld[2] = uintptr(m)
	case ownerHeld[3]:
		ownerHeld[3] = uintptr(m)
	}
	assumeInvariants(m)
}

// ReadLockAcquired, after RWMutex.RLock: the goroutine holds m for
// reading (it may read the objects that m protects, not write them), and
// they have arbitrary values that satisfy the invariant (which writers
// check at Unlock; readers do not change them, so RUnlock checks
// nothing).
func ReadLockAcquired(m unsafe.Pointer) {
	switch uintptr(0) {
	case ownerReadHeld[0]:
		ownerReadHeld[0] = uintptr(m)
	case ownerReadHeld[1]:
		ownerReadHeld[1] = uintptr(m)
	case ownerReadHeld[2]:
		ownerReadHeld[2] = uintptr(m)
	case ownerReadHeld[3]:
		ownerReadHeld[3] = uintptr(m)
	}
	assumeInvariants(m)
}

// ReadLockReleased, in the atomic section of RUnlock.
func ReadLockReleased(m unsafe.Pointer) {
	switch uintptr(m) {
	case ownerReadHeld[0]:
		ownerReadHeld[0] = 0
	case ownerReadHeld[1]:
		ownerReadHeld[1] = 0
	case ownerReadHeld[2]:
		ownerReadHeld[2] = 0
	case ownerReadHeld[3]:
		ownerReadHeld[3] = 0
	}
}

// assumeInvariants: the objects that m protects have arbitrary values
// that satisfy its invariants (with --go-modular; else the values that
// the goroutines wrote, which satisfy them).
func assumeInvariants(m unsafe.Pointer) {
	// All objects of m get their values before any invariant of m is
	// assumed: an invariant may read the objects of another invariant of m
	// (which m protects too).
	if Modular() {
		for i := 0; i < lockInvariantCount; i++ {
			if lockInvariants[i].m == m {
				d := &lockInvariants[i].data
				s := &lockInvariants[i].size
				h := &lockInvariants[i].havoc
				havocIf(d[0], s[0], h[0])
				havocIf(d[1], s[1], h[1])
				havocIf(d[2], s[2], h[2])
				havocIf(d[3], s[3], h[3])
				t := &lockInvariants[i].transfers
				HavocOwner(t[0])
				HavocOwner(t[1])
				HavocOwner(t[2])
				HavocOwner(t[3])
			}
		}
	}
	for i := 0; i < lockInvariantCount; i++ {
		if lockInvariants[i].m == m {
			invariantOf = syncOwner(m)
			holds := lockInvariants[i].inv()
			invariantOf = 0
			Assume(holds)
		}
	}
}

// The owner of the objects that the lock invariant being evaluated may
// read, or 0: a lock invariant may only read the objects that its mutex
// protects, and frozen ones, as other state may change while the mutex
// is not held (see CheckAccess). Thread-local, as ownerSelf, and so is
// invariantDeclared: whether the invariant is evaluated where it is
// declared (where it may also read the goroutine's objects).
var (
	invariantOf       uintptr
	invariantDeclared bool
)

// UnlockCheck reports whether the invariants of m hold, for the program's
// call of m.Unlock() (the converter asserts it there, so that a failure is
// reported at the program's Unlock; runs the checks of LockInvariantCheck
// instead, whose assertions are the candidates'), and LockReleased of that
// Unlock does not check them again.
func UnlockCheck(m unsafe.Pointer) bool {
	holds := true
	for i := 0; i < lockInvariantCount; i++ {
		if lockInvariants[i].m == m && holdsOwner(syncOwner(m)) {
			invariantOf = syncOwner(m)
			if lockInvariants[i].check != nil {
				lockInvariants[i].check()
			} else if !lockInvariants[i].inv() {
				holds = false
			}
			invariantOf = 0
		}
	}
	unlockChecked = m
	return holds
}

// The mutex whose invariants the program's call of Unlock checked
// (UnlockCheck), thread-local.
var unlockChecked unsafe.Pointer

// LockReleased, in the atomic section of Unlock: the invariant holds, and
// the goroutine no longer holds m.
func LockReleased(m unsafe.Pointer) {
	for i := 0; i < lockInvariantCount; i++ {
		// (checked already at the program's call of Unlock, see
		// UnlockCheck)
		if lockInvariants[i].m == m && unlockChecked != m {
			invariantOf = syncOwner(m)
			if lockInvariants[i].check != nil {
				lockInvariants[i].check()
			} else {
				Assert(lockInvariants[i].inv(), "the lock invariant holds at Unlock")
			}
			invariantOf = 0
		}
	}
	unlockChecked = nil
	switch uintptr(m) {
	case ownerHeld[0]:
		ownerHeld[0] = 0
	case ownerHeld[1]:
		ownerHeld[1] = 0
	case ownerHeld[2]:
		ownerHeld[2] = 0
	case ownerHeld[3]:
		ownerHeld[3] = 0
	}
}

// Ownership (cprover.Own, Share, Give, Take, and the objects of lock
// invariants), per object in a ghost array (GetOwner, SetOwner: the
// converter replaces the calls): 0 if the object is not checked, the
// identity of a goroutine (even, an address with offset 0) that owns it,
// the address of a mutex or channel plus one (odd) that owns it,
// ownerInFlight, ownerFrozen (no goroutine writes it), or ownerSplit:
// parts of the object (regions, such as the fields that a lock invariant
// protects) have owners of their own, and so has the rest of the object
// (see GetRegionOwner). Each access of the program to an object is
// checked (CheckAccess, which go_ownership.cpp inserts).
func GetOwner(p unsafe.Pointer) uintptr    { return 0 }
func SetOwner(p unsafe.Pointer, o uintptr) {}

const (
	ownerInFlight = 1 // released (cprover.Release), as given to mutex nil
	ownerSplit    = 2
	ownerFrozen   = 4 // cprover.Freeze
	ownerAtomic   = 6 // cprover.Atomic: accessed with sync/atomic only
)

// The owners of the regions of split objects, per object in a ghost array
// (GetRegionOwner, SetRegionOwner: the converter replaces the calls):
// region 0 is the rest of the object, and regions 1 to 7 are the fields
// that lock invariants protect, numbered by the converter.
func GetRegionOwner(p unsafe.Pointer, r int) uintptr    { return 0 }
func SetRegionOwner(p unsafe.Pointer, r int, o uintptr) {}

// With --go-modular, the owners of the parts are per byte instead (fields
// of shadow memory; the converter replaces the calls): PartOwner is the
// owner of the byte that p points to (0 if it is in no part),
// SetPartOwner sets the owner of the size bytes from p (size a constant).
// The owner of the object (GetOwner) is that of the rest of it, and Split
// reports whether the object has parts (SetSplit).
func PartOwner(p unsafe.Pointer) uintptr                     { return 0 }
func SetPartOwner(p unsafe.Pointer, size uintptr, o uintptr) {}
func Split(p unsafe.Pointer) bool                            { return false }
func SetSplit(p unsafe.Pointer)                              {}

// ownerAt is the owner of the object of p (of the rest of it, if split).
func ownerAt(p unsafe.Pointer) uintptr {
	if Modular() {
		return GetOwner(p)
	}
	o := GetOwner(p)
	if o == ownerSplit {
		return GetRegionOwner(p, 0)
	}
	return o
}

// The identity of the goroutine (the address of an object it allocates)
// and the mutexes it holds: thread-local (the front-end declares them so,
// and resets them when a goroutine starts).
var (
	ownerSelf     uintptr
	ownerHeld     [4]uintptr
	ownerReadHeld [4]uintptr // RWMutex.RLock
)

func self() uintptr {
	if ownerSelf == 0 {
		if Modular() {
			// small identities (the owners are 8-bit fields of shadow memory
			// with --go-modular): the goroutines on a path are the main
			// goroutine and the forks on it
			ownerSelf = nextSelf
			nextSelf += 2
		} else {
			ownerSelf = uintptr(unsafe.Pointer(new(byte)))
		}
	}
	return ownerSelf
}

// The next identity of a goroutine (with --go-modular), and the mutexes
// and channels that own objects, whose owners are 2*i+33 for entry i
// (with --go-modular; else their addresses plus one).
var (
	nextSelf    uintptr = 16
	syncObjects [8]unsafe.Pointer
	syncCount   int
)

// syncOwner is the owner value of mutex or channel x.
func syncOwner(x unsafe.Pointer) uintptr {
	if !Modular() {
		return uintptr(x) + 1
	}
	if 0 < syncCount && syncObjects[0] == x {
		return 33
	}
	if 1 < syncCount && syncObjects[1] == x {
		return 35
	}
	if 2 < syncCount && syncObjects[2] == x {
		return 37
	}
	if 3 < syncCount && syncObjects[3] == x {
		return 39
	}
	if 4 < syncCount && syncObjects[4] == x {
		return 41
	}
	if 5 < syncCount && syncObjects[5] == x {
		return 43
	}
	if 6 < syncCount && syncObjects[6] == x {
		return 45
	}
	if 7 < syncCount && syncObjects[7] == x {
		return 47
	}
	if syncCount == len(syncObjects) {
		Unsupported("objects owned by more than 8 mutexes and channels")
	}
	syncObjects[syncCount] = x
	syncCount++
	return uintptr(2*syncCount + 31)
}

// holdsOwner reports whether the goroutine holds the mutex of owner o
// (odd).
func holdsOwner(o uintptr) bool {
	if !Modular() {
		return holds(o - 1)
	}
	i := int(o-33) / 2
	return o >= 33 && i < syncCount && holds(uintptr(syncObjects[i]))
}

// readHoldsOwner reports whether the goroutine holds the RWMutex of owner
// o (odd) for reading.
func readHoldsOwner(o uintptr) bool {
	// (constant without RLock, so that symbolic execution drops the rest)
	if ownerReadHeld[0]|ownerReadHeld[1]|ownerReadHeld[2]|ownerReadHeld[3] == 0 {
		return false
	}
	var m uintptr
	if !Modular() {
		m = o - 1
	} else {
		i := int(o-33) / 2
		if o < 33 || i >= syncCount {
			return false
		}
		m = uintptr(syncObjects[i])
	}
	return m != 0 && (ownerReadHeld[0] == m || ownerReadHeld[1] == m ||
		ownerReadHeld[2] == m || ownerReadHeld[3] == m)
}

func holds(m uintptr) bool {
	// 0 marks a free entry (and the owner 1, an object in flight, is not
	// owned by a mutex that a goroutine could hold)
	return m != 0 && (ownerHeld[0] == m || ownerHeld[1] == m ||
		ownerHeld[2] == m || ownerHeld[3] == m)
}

// setOwner sets the owner of the object of p (of the rest of it, if it is
// split), atomically (the owners are one array, which concurrent updates
// would otherwise overwrite) and without synchronising: the section only
// observes.
func setOwner(p unsafe.Pointer, o uintptr) {
	CheckAccess(nil, 0, false, 0) // converted, for go_ownership.cpp
	OwnFresh(nil)
	// With --go-modular, no other goroutine runs (and setOwner may be
	// called in atomic sections, which do not nest: from a lock invariant,
	// of LockReleased).
	if Modular() {
		setOwnerNow(p, o)
	} else {
		AtomicBegin()
		AtomicObserve(true)
		setOwnerNow(p, o)
		AtomicEnd()
	}
}

func setOwnerNow(p unsafe.Pointer, o uintptr) {
	if !Modular() && GetOwner(p) == ownerSplit {
		SetRegionOwner(p, 0, o)
	} else {
		SetOwner(p, o)
	}
}

func setOwnerIf(p unsafe.Pointer, o uintptr) {
	if p != nil {
		setOwner(p, o)
	}
}

// LockTransfers declares that other goroutines, while they hold m, may
// change the owners of the objects that t0 to t3 point to (with Give and
// Take): with --go-modular, after Lock, an object that the goroutine
// does not own has an arbitrary owner other than the goroutine.
func LockTransfers(m unsafe.Pointer, t0, t1, t2, t3 unsafe.Pointer) {
	for i := 0; i < lockInvariantCount; i++ {
		if lockInvariants[i].m == m {
			lockInvariants[i].transfers = [4]unsafe.Pointer{t0, t1, t2, t3}
			return
		}
	}
	Unsupported("cprover.LockTransfers of a mutex without a lock invariant")
}

// Shared is an arbitrary value of type T that other goroutines made: its
// objects have arbitrary owners other than the goroutine, as those of a
// value received with --go-modular (the converter replaces the call).
func Shared[T any]() (v T) { return }

// SharedValue is an arbitrary value of an atomic.Value that other
// goroutines stored: nil, or a value of a type that the program stores in
// Values (the converter replaces the call).
func SharedValue() any { return nil }

// PublishValue: Publish of the object that v holds a pointer to, if it
// does, for atomic.Value.Store (the converter replaces the call).
func PublishValue(v any) {}

// partOrRest is the owner of a byte whose part has owner q (0 if it is in
// no part) of an object whose owner (of the rest) is rest.
func partOrRest(q, rest uintptr) uintptr {
	if q != 0 {
		return q
	}
	return rest
}

// NondetOwner is an arbitrary owner, and NondetBool an arbitrary Boolean
// (the converter replaces the calls).
func NondetOwner() uintptr { return 0 }
func NondetBool() bool     { return false }

// HavocOwner: with --go-modular, an object that the goroutine does not own
// gets an arbitrary owner other than the goroutine (also for the objects
// of values received; the converter calls it there).
func HavocOwner(p unsafe.Pointer) {
	if p != nil && ownerAt(p) != self() {
		o := NondetOwner()
		Assume(o != 0 && o != self() && o != ownerSplit && (!Modular() || o < 256))
		setOwner(p, o)
	}
}

// HavocReceived: with --go-modular, an object of a value received from a
// channel (the converter's arbitrary value, at any depth, which the
// goroutine allocated; go_ownership.cpp calls it after the allocation) has
// an arbitrary owner other than the goroutine: the sender may have kept
// it, or given it to the channel.
func HavocReceived(p unsafe.Pointer) {
	if p != nil {
		o := NondetOwner()
		Assume(o != 0 && o != self() && o != ownerSplit && (!Modular() || o < 256))
		setOwner(p, o)
	}
}

// The state of a sync.Mutex and of a sync.RWMutex, whose layouts start
// alike (see their models): locked (writer), and the number of readers
// (always 0 for a Mutex).
type mutexState struct {
	locked  bool
	readers int
}

// Environment is the environment of an abstract goroutine (see
// helper/environment.go): it may lock the mutex of one of the lock
// invariants (as a writer), give the objects that the mutex protects
// arbitrary values that satisfy its invariants, and unlock it. Once only:
// each step costs as much as a goroutine's critical section in the
// whole-program encoding of concurrency (a test with one step: 86 s, with
// three: more than 300 s), so that the environment changes the objects
// between two critical sections of the other goroutines, not between each
// pair.
func Environment() {
	environmentStep()
}

func environmentStep() {
	if lockInvariantCount == 0 || !NondetBool() {
		return
	}
	m := lockInvariants[0].m
	if lockInvariantCount > 1 && NondetBool() {
		m = lockInvariants[1].m
	}
	if lockInvariantCount > 2 && NondetBool() {
		m = lockInvariants[2].m
	}
	if lockInvariantCount > 3 && NondetBool() {
		m = lockInvariants[3].m
	}
	state := (*mutexState)(m)
	AtomicBeginWhen(!state.locked && state.readers == 0)
	state.locked = true
	AtomicEnd()
	LockAcquired(m)
	// (all objects first: an invariant may read those of another of m)
	environmentHavoc(m, 0)
	environmentHavoc(m, 1)
	environmentHavoc(m, 2)
	environmentHavoc(m, 3)
	environmentAssume(m, 0)
	environmentAssume(m, 1)
	environmentAssume(m, 2)
	environmentAssume(m, 3)
	AtomicBegin()
	LockReleased(m)
	state.locked = false
	AtomicEnd()
}

// environmentHavoc: if lock invariant i is of m, its objects get
// arbitrary values (environmentAssume: that satisfy it).
func environmentHavoc(m unsafe.Pointer, i int) {
	if i >= lockInvariantCount || lockInvariants[i].m != m {
		return
	}
	d := &lockInvariants[i].data
	s := &lockInvariants[i].size
	h := &lockInvariants[i].havoc
	havocNow(d[0], s[0], h[0])
	havocNow(d[1], s[1], h[1])
	havocNow(d[2], s[2], h[2])
	havocNow(d[3], s[3], h[3])
}

func environmentAssume(m unsafe.Pointer, i int) {
	if i >= lockInvariantCount || lockInvariants[i].m != m {
		return
	}
	invariantOf = syncOwner(m)
	holds := lockInvariants[i].inv()
	invariantOf = 0
	Assume(holds)
}

func havocNow(p unsafe.Pointer, size uintptr, havoc func(unsafe.Pointer)) {
	if p == nil {
		return
	}
	if havoc != nil {
		havoc(p)
	} else if whole(p, size) {
		HavocObjectNow(p)
	} else {
		HavocSliceNow(p, size)
	}
}

func havocIf(p unsafe.Pointer, size uintptr, havoc func(unsafe.Pointer)) {
	if p == nil {
		return
	}
	if havoc != nil {
		havoc(p)
	} else if whole(p, size) {
		HavocObject(p)
	} else {
		HavocSlice(p, size)
	}
}

// Own: the goroutine owns the object that p points to.
func Own(p unsafe.Pointer) {
	o := ownerAt(p)
	Assert(o == 0 || o == self(),
		"cprover.Own of an object that another goroutine or a mutex owns")
	setOwner(p, self())
}

// Share: the object is no longer checked.
func Share(p unsafe.Pointer) {
	Assert(ownerAt(p) == self(),
		"cprover.Share of an object that the goroutine does not own")
	setOwner(p, 0)
}

// Freeze: the object, which the goroutine owns, is immutable from now on:
// every goroutine may read it, none write it (such as the configuration
// of a structure that goroutines share after its construction).
func Freeze(p unsafe.Pointer) {
	Assert(ownerAt(p) == self(),
		"cprover.Freeze of an object that the goroutine does not own")
	setOwner(p, ownerFrozen)
}

// Give: the mutex m owns the object (only goroutines that hold m access
// it).
func Give(p, m unsafe.Pointer) {
	Assert(ownerAt(p) == self(),
		"cprover.Give of an object that the goroutine does not own")
	setOwner(p, syncOwner(m))
}

// GiveTo: the channel ch owns the object, which the goroutine owned and
// sends (with a value that refers to it); TakeFrom: the goroutine, which
// received it, takes it from ch.
func GiveTo(p, ch unsafe.Pointer) {
	Assert(ownerAt(p) == self(),
		"cprover.GiveTo of an object that the goroutine does not own")
	setOwner(p, syncOwner(ch))
}

func TakeFrom(p, ch unsafe.Pointer) {
	Assert(ownerAt(p) == syncOwner(ch),
		"cprover.TakeFrom of an object that the channel does not own")
	setOwner(p, self())
}

// Release: the object is in flight, for the goroutine that Acquires it
// (such as one the goroutine starts).
func Release(p unsafe.Pointer) {
	Assert(ownerAt(p) == self(),
		"cprover.Release of an object that the goroutine does not own")
	setOwner(p, ownerInFlight)
}

// Acquire: the goroutine owns the object in flight.
func Acquire(p unsafe.Pointer) {
	Assert(ownerAt(p) == ownerInFlight,
		"cprover.Acquire of an object that is not released")
	setOwner(p, self())
}

// OwnedBy reports whether the mutex m owns the object (for invariants).
func OwnedBy(p, m unsafe.Pointer) bool {
	CheckAccess(nil, 0, false, 0) // converted, for go_ownership.cpp
	OwnFresh(nil)
	return ownerAt(p) == syncOwner(m)
}

// Owned reports whether the goroutine owns the object.
func Owned(p unsafe.Pointer) bool { return ownerAt(p) == self() }

// OwnFresh: with --go-modular, the goroutine owns the objects it
// allocates (go_ownership.cpp calls it after each allocation; also in
// atomic sections, which do not nest: a fresh object is not split, and
// with --go-modular, no other goroutine runs).
func OwnFresh(p unsafe.Pointer) {
	if p != nil && Modular() {
		SetOwner(p, self())
	}
}

// Immutable: with --go-modular, the object, if the goroutine owns it, is
// frozen (the converter calls it for the environments of closures and of
// go statements, and the variables they capture that nothing assigns
// after their declaration).
func Immutable(p unsafe.Pointer) {
	if p != nil && Modular() && GetOwner(p) == self() {
		SetOwner(p, ownerFrozen)
	}
}

// Atomic: the variable that p points to (of size bytes; region r of its
// object, or the whole object if r is negative), which the goroutine owns
// or nobody owns, is only accessed atomically from now on.
func Atomic(p unsafe.Pointer, size uintptr, r int) {
	if p == nil {
		return
	}
	o := ownerAt(p)
	if Modular() && r > 0 {
		if q := PartOwner(p); q != 0 {
			o = q
		}
	}
	Assert(o == 0 || o == self() || o == ownerAtomic,
		"cprover.Atomic of a variable that another goroutine or a mutex owns")
	protect(p, size, r, ownerAtomic)
}

// AtomicDone: the variable that p points to, of Atomic, is the
// goroutine's again: the goroutines that accessed it are done (with
// --go-modular, it has the value that they stored).
func AtomicDone(p unsafe.Pointer, size uintptr, r int) {
	if p == nil {
		return
	}
	o := ownerAt(p)
	if Modular() && r > 0 {
		if q := PartOwner(p); q != 0 {
			o = q
		}
	}
	Assert(o == ownerAtomic || o == self(),
		"cprover.AtomicDone of a variable that is not cprover.Atomic")
	if o == ownerAtomic {
		HavocSlice(p, size)
	}
	protect(p, size, r, self())
}

// The two-state invariants of atomic variables (cprover.AtomicInvariant):
// the variable, the invariant (a func(old, new V) bool), and the
// functions (that the converter generates for V) that report whether it
// holds of the values that old and new point to, and that give the
// variable a value that satisfies it from its current one.
type atomicInvariant struct {
	p     unsafe.Pointer
	inv   any
	check func(inv any, old, new unsafe.Pointer) bool
	havoc func(inv any, p unsafe.Pointer)
}

var (
	atomicInvariants     [8]atomicInvariant
	atomicInvariantCount int
)

// AtomicInvariant registers inv for *p (the converter replaces
// cprover.AtomicInvariant by it, with the functions for the value type
// and the result of reflexive, the check that inv is reflexive and
// transitive).
func AtomicInvariant(p unsafe.Pointer, inv any,
	check func(inv any, old, new unsafe.Pointer) bool,
	havoc func(inv any, p unsafe.Pointer), reflexive bool) {
	Assert(reflexive, "the atomic invariant is reflexive and transitive")
	Assert(check(inv, p, p), "the atomic invariant holds where it is declared")
	if atomicInvariantCount == len(atomicInvariants) {
		Unsupported("more than 8 atomic invariants")
	}
	atomicInvariants[atomicInvariantCount] = atomicInvariant{p, inv, check, havoc}
	atomicInvariantCount++
}

// atomicInvariantOf is the index of the invariant of p, or -1
// (unrolled: a loop would need the program's unwinding bound).
func atomicInvariantOf(p unsafe.Pointer) int {
	if atomicInvariantCount == 0 {
		return -1
	}
	a := &atomicInvariants
	n := atomicInvariantCount
	switch {
	case 0 < n && a[0].p == p:
		return 0
	case 1 < n && a[1].p == p:
		return 1
	case 2 < n && a[2].p == p:
		return 2
	case 3 < n && a[3].p == p:
		return 3
	case 4 < n && a[4].p == p:
		return 4
	case 5 < n && a[5].p == p:
		return 5
	case 6 < n && a[6].p == p:
		return 6
	case 7 < n && a[7].p == p:
		return 7
	}
	return -1
}

// AtomicHavoc: the value that other goroutines may have stored in *p (of
// size bytes): within its invariant, if it has one.
func AtomicHavoc(p unsafe.Pointer, size uintptr) {
	if i := atomicInvariantOf(p); i >= 0 {
		atomicInvariants[i].havoc(atomicInvariants[i].inv, p)
	} else {
		HavocSlice(p, size)
	}
}

// AtomicWritten: an atomic write of *p, whose value was the one old points
// to, satisfies its invariant.
func AtomicWritten(p unsafe.Pointer, old unsafe.Pointer) {
	if i := atomicInvariantOf(p); i >= 0 {
		Assert(atomicInvariants[i].check(atomicInvariants[i].inv, old, p),
			"the atomic invariant holds at a write")
	}
}

// AtomicAccess: with --go-modular, a function of sync/atomic accesses the
// size bytes that p points to (a write if write is true). On a variable
// of cprover.Atomic, they have the value that other goroutines may have
// stored; one that the goroutine owns (or a mutex it holds) is an
// ordinary access, as is a read of a frozen one.
func AtomicAccess(p unsafe.Pointer, size uintptr, write bool) {
	if p == nil || !Modular() {
		return
	}
	o := GetOwner(p)
	if q := PartOwner(p); q != 0 {
		o = q
	}
	if o == ownerAtomic {
		AtomicHavoc(p, size)
		return
	}
	checkExclusive(o, write)
}

// AtomicPointerAccess: AtomicAccess for an unsafe.Pointer variable, whose
// arbitrary values would point to objects of any type.
func AtomicPointerAccess(p unsafe.Pointer, write bool) {
	if p == nil || !Modular() {
		return
	}
	o := GetOwner(p)
	if q := PartOwner(p); q != 0 {
		o = q
	}
	if o == ownerAtomic {
		if !SharedPointerKnown() {
			Unsupported("the functions of sync/atomic on unsafe.Pointer " +
				"variables of cprover.Atomic, with values of unknown types, " +
				"with --go-modular")
		}
		// (still nil if no goroutine may have stored yet)
		if *(*unsafe.Pointer)(p) != nil || NondetBool() {
			*(*unsafe.Pointer)(p) = SharedPointer()
		}
		return
	}
	checkExclusive(o, write)
}

// PublishPointer: with --go-modular, an unsafe.Pointer that a function of
// sync/atomic stores (to a variable of cprover.Atomic) is published.
func PublishPointer(addr unsafe.Pointer, v unsafe.Pointer) {
	if v == nil || addr == nil || !Modular() {
		return
	}
	o := GetOwner(addr)
	if q := PartOwner(addr); q != 0 {
		o = q
	}
	if o == ownerAtomic {
		Publish(v)
	}
}

// SharedPointer: an arbitrary unsafe.Pointer that other goroutines stored
// atomically: nil, or a pointer to a frozen object of a type that the
// program stores; SharedPointerKnown: whether the types of all of them are
// known (the converter replaces the calls).
func SharedPointer() unsafe.Pointer { return nil }
func SharedPointerKnown() bool      { return true }

func checkExclusive(o uintptr, write bool) {
	Assert(o == self() || o&1 != 0 && holdsOwner(o) ||
		o == ownerFrozen && !write,
		"atomic access of a variable that is not cprover.Atomic and that "+
			"the goroutine does not own")
}

// The elements of slices that goroutines write and give back to the
// goroutine that waits for them (WaitGroup.Wait): with --go-modular, an
// element given to a goroutine (GiveElement, before the go statement) is
// in flight until it takes it (TakeElement), and its own again, with an
// arbitrary value, after Wait of the WaitGroup (WaitReturned).
type elementTransfer struct {
	wg   unsafe.Pointer
	p    unsafe.Pointer
	back func(unsafe.Pointer)
}

var (
	elementTransfers     [16]elementTransfer
	elementTransferCount int
	// whether elements were given (constant without GiveElement)
	elementParts bool
)

// GiveElement: the goroutine gives the size bytes from p (an element),
// which it owns, to the goroutine it starts, until Wait of wg, when back
// (which the converter generates for the element's type) gives it back
// with an arbitrary value of its type.
func GiveElement(p unsafe.Pointer, size uintptr, wg unsafe.Pointer,
	back func(unsafe.Pointer)) {
	if p == nil || !Modular() {
		return
	}
	o := GetOwner(p)
	if q := PartOwner(p); q != 0 {
		o = q
	}
	Assert(o == self(), "an element given to a goroutine that the goroutine "+
		"does not own")
	if elementTransferCount == len(elementTransfers) {
		Unsupported("more than 16 elements given to goroutines on a path")
	}
	elementParts = true
	elementTransfers[elementTransferCount] = elementTransfer{wg, p, back}
	elementTransferCount++
	SetSplit(p)
	SetPartOwner(p, size, ownerInFlight)
}

// TakeElement: the goroutine, which starts, takes the element.
func TakeElement(p unsafe.Pointer, size uintptr) {
	if p == nil || !Modular() {
		return
	}
	Assert(PartOwner(p) == ownerInFlight,
		"an element taken by a goroutine that is not given to it")
	SetPartOwner(p, size, self())
}

// WaitReturned, after WaitGroup.Wait: the elements given with wg are the
// goroutine's again, with the values that the goroutines wrote.
func WaitReturned(wg unsafe.Pointer) {
	if elementTransferCount == 0 {
		return
	}
	// (unrolled: a loop would need the program's unwinding bound)
	returnElement(0, wg)
	returnElement(1, wg)
	returnElement(2, wg)
	returnElement(3, wg)
	returnElement(4, wg)
	returnElement(5, wg)
	returnElement(6, wg)
	returnElement(7, wg)
	returnElement(8, wg)
	returnElement(9, wg)
	returnElement(10, wg)
	returnElement(11, wg)
	returnElement(12, wg)
	returnElement(13, wg)
	returnElement(14, wg)
	returnElement(15, wg)
}

func returnElement(i int, wg unsafe.Pointer) {
	if i < elementTransferCount {
		e := &elementTransfers[i]
		if e.wg == wg && e.p != nil {
			e.back(e.p)
			e.p = nil
		}
	}
}

// Publish: with --go-modular, the object that p points to, which the
// goroutine stores in an atomic.Pointer, is frozen (other goroutines that
// load it read it, and none writes it); Published: the object of a
// pointer that the goroutine loads from one is (see atomic.Pointer). Only
// that object: the objects it points to keep their owners (for a loading
// goroutine, arbitrary owners other than itself).
func Publish(p unsafe.Pointer) {
	if p == nil || !Modular() {
		return
	}
	o := ownerAt(p)
	Assert(o == self() || o == ownerFrozen,
		"atomic.Pointer store of an object that the goroutine does not own")
	setOwner(p, ownerFrozen)
}

func Published(p unsafe.Pointer) {
	if p != nil && Modular() {
		setOwner(p, ownerFrozen)
	}
}

// Take: the goroutine, which holds m, takes the object from m.
func Take(p, m unsafe.Pointer) {
	Assert(ownerAt(p) == syncOwner(m) && holds(uintptr(m)),
		"cprover.Take of an object that a mutex the goroutine holds does "+
			"not own")
	setOwner(p, self())
}

// CheckAccess checks an access of the program to the size bytes that p
// points to (a write if write is true). r, which the converter determines
// from the types of the access (see go_ownership.cpp), is the region of
// the access if p's object is split: the rest of the object (0), a field
// that a lock invariant protects (1 to 7), regionSpan for an access that
// overlaps a region without being contained in it, or regionNone if the
// object cannot be split.
func CheckAccess(p unsafe.Pointer, size uintptr, write bool, r int) {
	if p == nil {
		return
	}
	o := GetOwner(p)
	split := o == ownerSplit
	if Modular() {
		// The owner of the part at p (a field that a lock invariant
		// protects, an element given to a goroutine), if the object has
		// parts: per byte, so that the region r is not needed but to
		// report accesses across regions. An access whose first and last
		// bytes have different owners is across parts.
		// (region 0, outside the regions of the type, has parts only if
		// elements were given to goroutines)
		split = false
		if r > 0 || (r < 0 || elementParts) && Split(p) {
			q := PartOwner(p)
			// all bytes have the owner of the first: an arbitrary byte of
			// the access has it (the solver finds one that has not). The
			// parts of lock invariants are whole fields, which the regions
			// (r >= 0) place the access in or out of; elements given to
			// goroutines may be anywhere.
			if size > 1 && (r < 0 || elementParts) {
				k := NondetOwner()
				Assume(k < size)
				if partOrRest(q, o) != partOrRest(PartOwner(unsafe.Add(p, k)), o) {
					split = true
					r = regionSpan
				}
			}
			if q != 0 && !split {
				o = q
			}
		}
	} else if split && r >= 0 {
		o = GetRegionOwner(p, r)
	}
	// A lock invariant reads only what its mutex protects, and frozen
	// objects (without --go-modular, also unchecked ones).
	if invariantOf != 0 {
		Assert(!write && (o == invariantOf || o == ownerFrozen ||
			o == 0 && !Modular() || invariantDeclared && o == self()),
			"a lock invariant reads an object that its mutex does not "+
				"protect and that is not frozen")
		return
	}
	// With --go-modular, the value of a shared object that nobody owns
	// would be the one of the program, not what other goroutines write.
	Assert(o != 0 || !Modular(),
		"access of a shared object without an owner (--go-modular)")
	Assert(o == 0 || o&1 != 0 || o == ownerFrozen || o == ownerSplit ||
		o == ownerAtomic || o == self(),
		"access of an object that another goroutine owns")
	Assert(o != ownerAtomic, "access other than with sync/atomic of a "+
		"variable that goroutines access atomically (cprover.Atomic)")
	held := o&1 == 0 || holdsOwner(o)
	readHeld := !held && readHoldsOwner(o)
	Assert(held || readHeld,
		"access of an object that a channel, or a mutex the goroutine does "+
			"not hold, owns")
	Assert(!readHeld || !write, "write of an object that a sync.RWMutex "+
		"protects, with its read lock only (RLock)")
	Assert(o != ownerFrozen || !write,
		"write of a frozen object (cprover.Freeze)")
	Assert(!split || r != regionSpan,
		"access of parts of an object with different owners")
	Assert(!split || r != regionNone, "access of an object with parts "+
		"that have owners of their own, through a pointer of another type")
}

const (
	regionNone = -1
	regionSpan = -2
)

// Modular reports whether the goroutines are verified one at a time
// (--go-modular; the converter replaces the call).
func Modular() bool { return false }
