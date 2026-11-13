# Go front-end: regular expressions in SMT-LIB, and maps with an index

Status: all on `go-frontend`. The map index stays behind
`--go-map-index`. The automata (section 1.6) are the default
(`--go-no-regexp-dfa` selects the model of package regexp instead); they
were behind `--go-regexp-dfa` when the measurements below were taken.
The SMT-LIB rewrite of sections 1.1 to 1.5 has been removed: the
automata decide more, faster, under every back end (section 1.10).
Sections 1.1 to 1.5 describe it as it was.

This document records two spikes that apply ideas of the Python
front-end (`py`) to Go: matching regular expressions with the SMT-LIB
theory of strings, and replacing the linear search of maps by an
unbounded array (as `--python-smt-containers` does). Neither is enabled
by default: the regular-expression rewrite applies only under `--z3`,
`--cvc5` or `--cvc4`, the map index only with `--go-map-index`.

Solvers: MiniSat (CBMC's default), z3 4.16.0, cvc5 1.2.1 in sections 1.1
to 1.7 and 2, unless stated otherwise; section 1.8 repeats the main
measurements with the latest releases, z3 5.4.1 and cvc5 1.4.2, which
later experiments use. Limits: 16 GiB of address space, 600 to 900 s,
unless stated otherwise.

## 1. Regular expressions in SMT-LIB

### 1.1 Problem

The front-end converts package `regexp` from its Go source. That model
is exact, but costly: the compiled program runs regexp's parser,
compiler and matcher symbolically. For

```go
re := regexp.MustCompile(`^[a-z]+[0-9]$`)
// s: 4 nondet bytes
if re.MatchString(s) {
	cprover.Assert(s[3] >= '0' && s[3] <= '9', "last is a digit")
}
```

MiniSat takes 49 s (`--unwind 12`); z3 and cvc5 time out after 900 s.

### 1.2 Design

`py` lowers Python's and Java's `re` calls with constant patterns to
`str.in_re` (`src/solvers/strings/python_regex_to_smt.cpp`). Its
translator reads Python/Java syntax, which differs from Go's (RE2)
syntax: in Go, `$` without `(?m)` is the end of the text only; `\s`
does not contain `\v`; `{,n}` is a literal; there are `[[:alpha:]]`
classes and flags anywhere in the pattern. Reusing it would need a
dialect layer and would still risk mismatches.

Instead, the helper translates the syntax tree that Go's own
`regexp/syntax` package parses (with the flags `regexp.Compile` uses),
after `Simplify` (`src/go/helper/regexp_smt.go`):

- Rewrite. With `-smt-regexp` (passed by the front-end when the back end
  is z3, cvc5 or cvc4), a call `X.MatchString(s)` becomes
  `rt.RegexpMatchString(L, s)`. The receiver `X` must be
  `regexp.MustCompile(P)` for a constant `P` that compiles, or a variable
  that is always that: declared with that initialiser, never assigned
  (including by `range` and `IncDec`), its address never taken, and not
  an exported package-level variable. Library code is never rewritten.
- Language. `L` is the RegLan term of the strings that contain a match of
  `P` (`MatchString` searches). The pattern, or each of its top-level
  alternatives, may start with `\A`/`^` and end with `\z`/`$`; without
  them, the term is wrapped in `re.all`. Other empty-width assertions
  (`(?m)^`, `\b`, anchors inside the pattern) are rejected, and the call
  keeps the model.
- Code points. The translation works on runes. SMT-LIB code points end
  at 0x2FFFF, so runes from there on are treated as one code point
  (0x2FFFF); classes that contain some but not all of them, and literals
  of them, are rejected. Case folding uses the orbit of
  `unicode.SimpleFold`, as `regexp/syntax` does.
- Converter (`go_convertert::convert_regexp_match`). The subject's bytes
  go into a 64-element array of code points through
  `rt.RegexpCodePoints`, which returns -1 for subjects longer than 64
  bytes or with a byte of 0x80 or more. Unused elements hold 0x30000,
  whose `str.from_code` is the empty string, so the solver need not
  reason about the length. The match is the function application
  `cprover_string_go_regexp_match_func(L, n, c_0, ..., c_63)` with the
  code points as separate operands (as one array operand, z3 and cvc5
  got an array-theory term inside the string term, which was much
  slower). For n = -1, the result is a nondet bool: an
  over-approximation, which shows as a counterexample whose subject is
  long or not ASCII.
- Back end (`smt2_convt`). The application lowers to
  `(str.in_re (str.++ (str.from_code (bv2nat c_0)) ...) L)`.

ASCII only: decoding UTF-8 in `rt.RegexpCodePoints` (as `regexp` does,
invalid bytes as U+FFFD) is exact for all subjects, but z3 took 209 s
instead of 18 s on the ASCII-assumed case below, and 451 s on the
any-bytes case.

### 1.3 Results

| Program | MiniSat (model) | z3 | cvc5 |
|---|---|---|---|
| 4 bytes, ASCII assumed (property holds) | 49 s | 18 s | > 600 s |
| 4 bytes, any bytes | 49 s | 17 s, spurious failure (non-ASCII subject) | > 600 s |
| 16 bytes, ASCII assumed | out of memory (16 GiB) after 387 s | 148 s | > 600 s |
| `(?i)^go+(lang)?$\|^gopher`, 6 bytes, 5 properties | not run | 103 s (`--unwind 40`, for `MustCompile` at package initialisation) | not run |

Without the rewrite, z3 and cvc5 time out (900 s) on the first two
programs.

Where the time goes:

- cvc5's time-outs come from combining the string theory with the rest
  of the formula. Replacing `str.in_re` by the equivalent bit-vector
  constraint, cvc5 takes 9 s and z3 1.2 s. The string term alone (a
  hand-written 4-character problem) takes cvc5 0.3 s and z3 3 s. cvc5
  options `--strings-exp`, `--strings-fmf`, `--re-elim=on` did not help.
- Importing `regexp` brings the initialisation of `regexp`, `unicode`,
  `strconv` and `math` into the formula (7 MB of SMT-LIB). It costs z3
  10 s on its own. The rewrite cannot remove it while other code of the
  program may use the package.

### 1.4 Not done

- An unbounded subject (a String variable tied to the bytes by a
  quantified constraint). Given that cvc5 already fails on the bounded
  form, and z3 slows down with the array-theory variant, this was not
  tried.
- Other methods (`FindString`, `ReplaceAllString`, `Match` on byte
  slices), patterns from non-constant expressions, and dropping
  `MustCompile` when all uses of the variable are rewritten.
- An alternative that works for every back end: compile the pattern to
  a DFA in the helper and emit its transition function (section 1.6).

### 1.5 Fixes of py found on the way

`py`'s bridge from a refined-string subject `(length, &array[k])` to an
SMT-LIB string (`smt2_convt`, `extract_array_view`) read 64 elements from
`array[0]` and cut them to the length: subjects longer than 64
characters were matched on a prefix, and `k` was ignored. Commit
`745d90ebd9` reads from `array[k + i]` and uses the nondet result for
longer subjects. No program of the Python or Java front-ends that
reaches this path with a long subject or a non-zero offset was found,
so there is no regression test.

### 1.6 Automata (`--go-regexp-dfa`)

With `--go-regexp-dfa`, the helper (flag `-regexp-dfa`, which takes
precedence over `-smt-regexp`) rewrites the same calls into
`rt.RegexpMatchDFA(D, s)` (`src/go/helper/regexp_dfa.go`):

- Automaton. A Thompson automaton over rune ranges, built from the tree
  `regexp/syntax` parses (after `Simplify`), for the strings that contain
  a match: the same anchors as in section 1.2, with loops on all runes
  before unanchored starts and after unanchored ends. Subset
  construction over the elementary intervals of all ranges gives the
  DFA; each state's transitions are merged into maximal intervals. More
  than 256 states or 4,096 transitions keep the model. Case folding uses
  the full orbit of `unicode.SimpleFold`; there is no code-point limit.
- Encoding. `D` is a constant string: the number of states, then per
  state its acceptance and its transitions as `lo hi target`.
- Converter (`go_convertert::convert_regexp_dfa`). A loop over the runes
  of `s`, decoded by `rt.DecodeRune` as `for range` does (invalid UTF-8
  as U+FFFD, one byte), which are the runes package `regexp` matches.
  The next state is one conditional expression: per state, a chain of
  `rune <= hi` tests. The result is whether the final state accepts.
  The loop needs as many unwindings as the subject has runes.

The result is exact for every subject and needs no theory of strings.
`regexp_dfa_test.go` compares the automata with package `regexp` on
random subjects with non-ASCII and invalid bytes.

| Program | Model, MiniSat | DFA, MiniSat | DFA, z3 | DFA, cvc5 | SMT-LIB, z3 |
|---|---|---|---|---|---|
| 4 bytes, any bytes | 49 s | 5.0 s | 17 s | 176 s | 17 s (spurious failure) |
| 16 bytes, ASCII assumed | out of memory | 3.2 s | 11 s | not run | 148 s |
| 16 bytes, any bytes | not run | 3.2 s | 19 s | not run | not run |
| `(?i)^go+(lang)?$\|^gopher`, 6 bytes | not run | 12 s | 66 s | not run | 103 s |

These numbers are from the first version (`ffcc00449e`). The follow-ups:

- More calls (`4341a2ba41`, `regexp_rewrite.go`): `Match` on a `[]byte`,
  the functions `regexp.MatchString` and `regexp.Match`, and
  `FindStringIndex`, `FindIndex` and `FindString`. Positions follow RE2:
  a forward automaton over ordered sets of threads (their order is the
  priority of leftmost-first semantics; threads of lower priority than a
  match are dropped) gives the end of the match as its last match
  position; an anchored automaton of the reversed pattern, run backwards
  from there (`rt.DecodeLastRune`), gives the start. Beginning and end of
  text are now assertions of the automata, so they may appear anywhere
  in the pattern.
- No `MustCompile` (`41938a8837`): a variable all of whose uses are
  receivers of rewritten calls is initialised to nil instead, so
  regexp's compiler is not executed symbolically and needs no unwinding.
- Runs bounded by bytes (`64957188a7`): the loop counts up to the
  subject's length in bytes, which symex often knows, rather than
  unwinding to `--unwind`.

With all three (`--unwind 20`, 600 s):

| Program | DFA, MiniSat | DFA, z3 | DFA, cvc5 | SMT-LIB, z3 | SMT-LIB, cvc5 |
|---|---|---|---|---|---|
| 4 bytes, ASCII assumed (`--unwind 12`) | not run | 9.3 s | 13 s | 18 s | > 600 s |
| 4 bytes, any bytes | 2.4 s | 9.5 s | 26 s | not run | not run |
| 16 bytes, ASCII assumed | not run | 10 s | 25 s | 151 s | > 600 s |
| 16 bytes, any bytes | 2.8 s | 18 s | > 600 s | not run | not run |
| `(?i)^go+(lang)?$\|^gopher`, 6 bytes | 2.6 s | 18 s | 36 s | not run | not run |
| `regexp-dfa2` (Find*, 4 bytes) | 6.5 s | 43 s | > 600 s | not supported | not supported |

On these programs the automata are faster than the SMT-LIB strings also
under z3 and cvc5, and exact for every subject.

Further methods and the cvc5 time-outs:

- Assertions and repeated matches (`fbc8b82dac`). A state of the automata
  is the kernel of its threads and the class of the previous rune (none,
  word character, newline, other; only the classes the pattern's
  assertions distinguish). The closure needs the next rune, so it is
  computed per transition, which also says whether there is a match
  before that rune. This covers `(?m)^`, `(?m)$`, `\b` and `\B`. Runs may
  start anywhere (the initial state depends on the class of the rune
  before), which `FindAllString`, `FindAllStringIndex`, `FindAllIndex`,
  `ReplaceAllLiteralString` and `ReplaceAllString` without `$` need; their
  loops follow regexp's `allMatches` and `replaceAll`.
- Submatches (`a7aad139cb`, `regexp_tagged.go`): a tagged automaton
  (Laurikari) for `FindStringSubmatch`, `FindStringSubmatchIndex`,
  `FindSubmatchIndex`, their `FindAll` variants, and `ReplaceAllString`
  with `$` expansions (expanded in the helper as `Regexp.Expand` does).
  Its transitions move registers, two per group, between the threads'
  slots; the first thread to reach a state gets it, as in regexp's Pike
  machine. Automata whose registers times transitions exceed 50,000 keep
  the model.
- Constant indices (`b242ffd620`): the runs iterate over the byte
  indices and step where the index is the position, so the subject is
  read at indices that goto-symex knows. This was most of cvc5's
  trouble: 16 arbitrary bytes went from more than 600 s to 64 s, the
  Find* program from 551 s to 80 s.
- The helper's tests run the converter's algorithms in Go and compare
  them with package `regexp` (40 patterns for membership, positions,
  `FindAll` and literal replacement; 16 patterns with groups for
  submatches and 11 templates), on random subjects with non-ASCII and
  invalid bytes. Each mutation tried (inverting `\b`, dropping tags or
  the priority of slots, swapping greedy and non-greedy) makes them
  fail.

| Program (`--unwind 20`, 600 s) | MiniSat | z3 | cvc5 |
|---|---|---|---|
| `^[a-z]+[0-9]$`, 4 bytes | 2.3 s | 9.3 s | 15 s |
| `^[a-z]+[0-9]$`, 16 arbitrary bytes | 2.4 s | 9.9 s | 64 s |
| `(?i)^go+(lang)?$\|^gopher`, 6 bytes | 2.5 s | 17 s | 30 s |
| `regexp-dfa2` (Find*) | 3.1 s | 21 s | 80 s |
| `regexp-dfa3` (FindAll, ReplaceAll, `--unwind 14`) | 14 s | 134 s | unknown |
| `regexp-dfa4` (submatches, `--unwind 14`) | 4.8 s | unknown | unknown |

cvc5 and z3:

- The "unknown" results come from string concatenations with symbolic
  bounds (`ReplaceAll`'s buffer; `g[1]+"="+g[2]` in `regexp-dfa4`),
  which CBMC encodes with quantified array comprehensions (cvc5: reason
  "incomplete"; z3: "incomplete (theory array)"). Each assertion of
  `regexp-dfa4` alone is decided. This is not specific to regular
  expressions.
- cvc5's bit-vector solver: on the formula of the 16-byte program,
  `--bv-solver=bitblast-internal` takes 14 s instead of 57 s, but it was
  1.5 to 3 times slower on two other formulas of these programs and took
  38 s instead of more than 300 s on a fourth, so CBMC's invocation of
  cvc5 stays as it is.
- A narrower type for the automaton's state made no difference.

Open:

- Whether the automata should be the default for all back ends,
  replacing the SMT-LIB rewrite.
- `ReplaceAllStringFunc` and other calls with function arguments; the
  byte-slice variants of the methods that return text (`Find`,
  `FindAll`, `ReplaceAll`).
- The package initialisation of `regexp` and the packages it imports
  stays in the formula while the program imports `regexp` (2.5 s for
  z3 and cvc5).

### 1.7 Strings under SMT, more methods, and the strings package

Concatenation and "unknown". This program reproduces the "unknown"
results of section 1.6:

```go
func groups(s string, a []int) []string {
	var result []string
	for i := 0; i+1 < len(a); i += 2 {
		result = append(result, s[a[i]:a[i+1]])
	}
	return result
}

func main() {
	// s: 3 nondet bytes; i, j nondet with 0 <= i < j <= 3
	g := groups(s, []int{0, j, 0, i, i + 1, j})
	cprover.Assert(len(g[1]) == i, "a key")
	cprover.Assert(s[i] != '=' || g[0] == g[1]+"="+g[2], "whole match")
	cprover.Assert(g[2] == "", "empty") // fails
}
```

Copies of symbolic numbers of elements are array comprehensions, which
smt2_convt gives z3 as lambdas and cvc5 as quantified constraints. Only
satisfiable formulas are affected (with the failing assertion removed,
both solvers prove the rest):

- cvc5 1.2.1 and 1.4.2 report "unknown" (incomplete) without
  model-based quantifier instantiation, and find the counterexample in
  0.6 s with `--mbqi`. CBMC now runs cvc5 with `--mbqi` (`4c26abff65`):
  in `regression/cbmc` under `--cvc5`, 12 more tests pass and none fails
  that passed.
- z3 4.16.0 reports "unknown" (incomplete theory array) with lambdas. It
  decides the formula only with both `as const` (disabled in CBMC for z3
  because of Z3Prover/z3#9550, which 4.16.0 still has) and quantified
  comprehensions. z3 5.4.1 decides it with CBMC's current encoding, and
  also the submatch program of section 1.6 (24 s). So for z3, the remedy
  is a newer z3; CBMC's encoding stays.

More methods:

- `[]byte` variants and `Split` (`9ffd542469`): `Find`, `FindAll`,
  `FindSubmatch`, `FindAllSubmatch`, `ReplaceAllLiteral`, `ReplaceAll`
  (constant replacement, also with `$`), `Split`. Results are built as
  regexp builds them (matches `b[start:end:end]`, `ReplaceAll` by
  appending). Split's loop over the matches runs in the loop that finds
  them; as a second loop over a `[][]int` of symbolic length, it
  unwound to `--unwind` (Split of 3 nondet bytes: 377 s; now 8.3 s).
- `ReplaceAllStringFunc` and `ReplaceAllFunc` (`e26013b46c`): the function
  is called where regexp calls it; writes of it into the subject are seen
  as with gc (`regexp-dfa6`).

The strings package (`32b7257ae0`). Automata for constant needles do
not help `Index`/`Contains`: the model already compares at positions
that goto-symex knows (0.7 to 2.8 s for 8 to 32 nondet bytes with all
three solvers), and a KMP loop takes as long or longer. The cost was
in `Count`, `Split` and `Replace`, which called `Index` on the rest of
the string after each occurrence. They now pass once over the start
positions: Split of 8 nondet bytes 23 s to 2.2 s (135,939 to 2,896
steps), Count 4.3 s to 0.7 s, ReplaceAll 19 s to 4.0 s with MiniSat.

Open:

- Building strings of symbolic length (`strings.Builder`, `ReplaceAll`,
  concatenation) stays hard for z3 (also 5.4.1) and cvc5: ReplaceAll of
  8 nondet bytes times out after 600 s with both.
- A range loop over a string of nondet bytes reads at symbolic positions
  and unwinds to `--unwind`: 8 bytes take MiniSat 0.6 s and z3 4.4 s, but
  cvc5 more than 600 s. The automata's fix (iterate over byte indices,
  step where the index is the position) would apply to the conversion of
  `for range` over strings.

### 1.8 Latest solvers, range loops, and building strings

From here on, the experiments use the latest releases: z3 5.4.1 and
cvc5 1.4.2 (in `~/z3-5.4.1` and `~/cvc5-1.4.2`; `~/latest-solvers.sh`
puts them first on `PATH`). With them, and with cvc5 run with `--mbqi`
and `--ite-simp` (`943848a437`: on 14 formulas of these experiments, a
range over 16 nondet bytes went from more than 300 s to 0.6 s and Split
from 49 s to 20 s; one formula got 2 times slower; `regression/cbmc`
under `--cvc5` unchanged), the main programs of this document take (300
s limit; the DFA programs use `--go-regexp-dfa`):

| Program | MiniSat | z3 5.4.1 | cvc5 1.4.2 |
|---|---|---|---|
| DFA `^[a-z]+[0-9]$`, 4 bytes | 2.4 s | 9.5 s | 15 s |
| DFA, 16 arbitrary bytes | 2.5 s | 10 s | 29 s |
| DFA, 16 ASCII bytes | 2.5 s | 9.9 s | 18 s |
| DFA `(?i)^go+(lang)?$\|^gopher` | 2.6 s | 18 s | 27 s |
| `regexp-dfa2` (Find*) | 3.2 s | 22 s | 65 s |
| `regexp-dfa3` (FindAll, ReplaceAll) | 13 s | 132 s | > 300 s |
| `regexp-dfa4` (submatches) | 4.4 s | 24 s | 174 s |
| Split of 3 nondet bytes | 8.1 s | 30 s | 113 s |
| SMT-LIB rewrite, 4 ASCII bytes | (model) 50 s | 24 s | > 300 s |
| SMT-LIB rewrite, 16 ASCII bytes | n/a | 255 s | > 300 s |
| map, search, N = 4 | > 300 s | 9.2 s | 4.0 s |
| map, index, N = 4 | 1.1 s | 0.8 s | 8.6 s |
| map, index, N = 8 | 8.8 s | > 300 s | > 300 s |
| map, index, N = 16 | 150 s | > 300 s | > 300 s |
| strings.Split, 8 bytes | 2.4 s | 1.6 s | 25 s |
| strings.Count, 8 bytes | 0.7 s | 0.9 s | 0.9 s |
| strings.ReplaceAll, 8 bytes | 4.6 s | > 300 s | 24 s |
| range, 8 bytes (after `035390813d`) | 0.2 s | 0.4 s | 0.5 s |
| range, 16 bytes (after `035390813d`) | 0.3 s | 1.7 s | 1.0 s |
| concatenation (section 1.7) | 0.8 s | 1.2 s | 1.7 s |

Compared with the older solvers: cvc5 1.4.2 is faster on the regexp
programs (16 arbitrary bytes 64 s to 29 s) and passes 4 more tests of
`regression/cbmc`; z3 5.4.1 decides the formulas that 4.16.0 reported
"unknown" for, but is slower on the map index (N = 8: 41 s with 4.16.0,
more than 300 s with 5.4.1) and on the search of N = 4 (0.7 s to 9.2 s).

Range loops (`035390813d`). A range over a string that is not a
constant now runs over the byte indices and executes the body where a
code point starts (as the automata do). Over 16 nondet bytes: z3 71 s to
1.6 s, MiniSat 0.71 s to 0.28 s; cvc5 then needs `--ite-simp` (0.9 s).
Constant strings keep the loop over code points, which needs fewer
unwindings.

Building strings of symbolic length. The minimal program appends the
pieces between the commas of N nondet bytes to a byte slice:

```go
var buf []byte
start := 0
for k := 0; k < len(s); k++ {
	if s[k] == ',' {
		buf = append(buf, s[start:k]...)
		buf = append(buf, ';')
		start = k + 1
	}
}
buf = append(buf, s[start:]...)
cprover.Assert(len(buf) == len(s), "same length")
```

| Variant, N = 8 | MiniSat | z3 | cvc5 |
|---|---|---|---|
| gc's capacities (default) | 6.2 s | > 120 s | > 120 s |
| no growth (`make([]byte, 0, 32)`) | 0.9 s | 0.9 s | 1.3 s |
| `--go-compiler tinygo` | 1.1 s | 1.3 s | 4.1 s |
| `--go-compiler any` | 3.7 s | 84 s | 2.6 s |
| gc's capacities, sizeClass on 16 bits (`d7dc400762`) | 5.1 s | > 300 s | 15 s |

(z3 at N = 6: 12 s, 4.16.0: 52 s.) So the part that turns the problem
into a time-out is the growth of the slice with gc's capacities, not the
copies of symbolic lengths: the capacity arithmetic alone on symbolic
lengths takes under 2 s with every solver, but its encoding at each
append that may grow (a size-class table of 68 comparisons, the growth
formula, gc's stack-buffer choices) dominates the formula. MiniSat's
per-step statistics attribute 51% of the clauses to rt.sizeClass,
nextSliceCap and roundUpSize; with the experiment of making
GrowCapGC twice the length (keeping the stack-buffer choices), z3 takes
6.7 s; without the stack-buffer choices (but with GrowCapGC), z3 still
times out and cvc5 takes 10 s. Removing the definitions of the objects'
sizes from the formula does not change z3's time. z3 spends its time in
the 1.5 million clauses of the bit-blasted formula (545 conflicts).

Open: a cheaper exact encoding of gc's capacities for z3 (for example
size-class tables as arrays, or computing capacities only where they
are observed); `--go-compiler any` is an over-approximation that cvc5
handles well but z3 does not.

### 1.9 Options for z3 on growing slices

Section 1.8 left z3 timing out on programs whose slices grow by appends
of symbolic lengths. These options were measured (z3 5.4.1, cvc5 1.4.2,
MiniSat; 180 s or 300 s; `ints8` appends nondet-chosen ints to a
`[]int` and sums them, `join6` is `strings.Join(strings.Split(s, ","),
";")` on 6 nondet bytes):

Encodings of gc's capacities (exact; runtime/rt_test.go passes for all):

| Program | z3: 16-bit chain (current) | piecewise rounding (C) | RoundUpCapGC specialised (R) | C and R | tables (B) |
|---|---|---|---|---|---|
| app6 | 14.7 s | 13.7 s | 15.5 s | 11.4 s | 41 s |
| app8, ints8, join6, replace8 | > 180 s | > 180 s | > 180 s | > 180 s | > 180 s |

With MiniSat these change times by at most 15%; with cvc5, C turns app6
and app8 from 6 s and 16 s into time-outs, and B doubles them. None helps
z3, so the size classes stay as they are.

`--go-compiler any` (any capacity that fits; an over-approximation):
z3 app6 14.7 s to 1.9 s and app8 to 84 s, but ints8, join6 and replace8
still time out, and the submatch program goes from 24 s to more than 180
s. Not a remedy.

z3's preprocessing. On app6's formula, z3 spends 8.5 of its 11 s in
preprocessing (solve-eqs 2.3 s, propagate-values 2 s, the terms grow from
12,000 to 77,000) and finds unsat after 545 conflicts. Without solving
equalities (`smt.solve_eqs=false`) it takes 1.6 s. Over all programs of
section 1.8 and the ones above (CBMC's whole run, 300 s):

| Program | z3 default | `smt.solve_eqs=false` | portfolio of both |
|---|---|---|---|
| DFA, 4 bytes | 10.1 s | 19.5 s | 10.1 s |
| DFA, 16 arbitrary bytes | 10.8 s | 21.1 s | 10.8 s |
| `regexp-dfa2` (Find*) | 21.9 s | 88.6 s | 23.1 s |
| `regexp-dfa3` | 154 s | > 300 s | 160 s |
| `regexp-dfa4` (submatches) | 24.2 s | > 300 s | 25.4 s |
| Split of 3 bytes (DFA) | 30.2 s | > 300 s | 32.2 s |
| concatenation (1.7) | 1.3 s | > 300 s | 1.3 s |
| range, 16 bytes | 1.8 s | 5.5 s | 1.8 s |
| strings.Split, 8 bytes | 1.5 s | 4.1 s | 1.5 s |
| map, search, N = 4 | 9.2 s | 2.7 s | 2.7 s |
| map, index, N = 8 | > 300 s | 63 s | 64 s |
| strings.ReplaceAll, 8 bytes | > 300 s | 12.5 s | 12.9 s |
| app6 | 14.7 s | 2.8 s | 2.9 s |
| app8 | > 300 s | 4.4 s | 4.5 s |
| ints8 | > 300 s | 104 s | 119 s |
| join6 | > 300 s | 149 s | 177 s |

Without solving equalities, z3 is much faster on the unsatisfiable
formulas of growing slices and much slower on the satisfiable formulas
of the automata; other z3 options (solve-eqs limits, `smt.relevancy`,
`smt.auto_config`, the `qfaufbv` tactic, z3's own parallel modes) were no
better. In `regression/cbmc` under `--z3`, `smt.solve_eqs=false` makes
z3 answer "unknown" on 3 tests that pass by default
(Array_operations1/test, Array_operations1/full-slice, memset1). The
portfolio (`scripts/z3-portfolio/z3`; put its directory first on `PATH`
for `cbmc --z3` to use it) runs both configurations and takes the first
definite answer (waiting for the other after an "unknown"). Its core:

```bash
Z=$HOME/z3-5.4.1/bin/z3
d=$(mktemp -d)
$Z "$@" > $d/a 2>&1 & a=$!
$Z smt.solve_eqs=false "$@" > $d/b 2>&1 & b=$!
wait -n $a $b
if ! kill -0 $a 2>/dev/null; then w=a; o=$b; ow=b; else w=b; o=$a; ow=a; fi
case "$(head -1 $d/$w)" in
  sat|unsat) kill $o 2>/dev/null;;
  *) wait $o; w=$ow;;
esac
wait 2>/dev/null
cat $d/$w
rm -rf $d
```

It reaches the better of the two within 0 to 20% (the two processes
share the machine), at twice the CPU time. In `regression/cbmc` under
`--z3` it fails the same 12 tests as z3 alone, in 206 s instead of 238 s.

Remaining: ints8 and join6 take 104 s and 149 s even then. ints8 is
slow also without growth (preallocated: z3 119 s by default, 17 s
without solving equalities, cvc5 3.2 s): the appends write at positions
that depend on the bytes.

### 1.10 Should `--go-regexp-dfa` be the default?

Data gathered at `83d22144ad` (z3 5.4.1, cvc5 1.4.2):

- Race oracle (K12 against K11): no verdict changes; the 322 harnesses
  that are conclusive in both runs take 8,280 s instead of 8,182 s.
- Corpus (third-party and standard-library packages): the same packages
  convert, with the same number of sites, with and without
  `--go-regexp-dfa`.
- The corpus has 96 distinct regexp call sites, 63 of which match
  (recounted in section 1.11). The automaton replaces 28 of the 63. The rest have a receiver that is not
  a package variable with a constant pattern (a struct field, parameter
  or function result: about 17), a variable assigned in `init()` or a
  pattern built with `fmt.Sprintf` (about 9), a pattern with `\p{L}`
  that exceeds the automaton bounds (4), or a non-constant `ReplaceAll`
  replacement (3).

For each of the 34 distinct constant patterns in the corpus, a harness
matches a string of 4 nondeterministic bytes, then checks that
`MatchString` agrees with `FindStringIndex`, that the location is in
range, and asserts that there is no match (`--unwind 64`, MiniSat,
300 s, 8 GiB):

| result | DFA | model |
| --- | --- | --- |
| match found | 18 | 0 |
| no match of 4 bytes, no other failure | 12 | 9 |
| time-out | 1 (a large HTML pattern) | 13 |
| out of memory | 0 | 5 |
| `MustCompile` panics (`\d`, `\w`, `\S`) | 0 | 3 |
| unicode tables unsupported (`\p{L}`) | 3 (not rewritten) | 3 |
| unwinding assertion fails | 0 | 1 |

Runs with the automaton take 3 to 5 s. All 18 matches are real: Go's
`regexp` matches each counterexample string. Each of the 12 patterns
without a match needs at least 5 bytes. Where the model is conclusive
(9 patterns), it agrees with the automaton. Where the model is not, it
says so: it times out, runs out of memory, or reports a failure
(`MustCompile` panics, see below, or an unsupported unicode table). The model
found no match in any pattern.

The automaton therefore decides more, faster, and has not given a wrong
answer. Making it the default changes nothing where a call is not
rewritten.

Done: the automata are the default, `--go-no-regexp-dfa` restores the
model, and the SMT-LIB rewrite is gone. The 3 `MustCompile` panics came
from package initialisation, not from missing tables: package `main` was
initialised before `regexp/syntax`, whose tables of Perl classes were
still nil (fixed in "initialise models before the packages that import
them"). With the fix, the model verifies 2 of the 3 patterns in 5 to 6 s
and runs out of memory on the third (`^([-+]?\d*)(\.\d*)?$`).

### 1.11 More calls rewritten

The calls the automata did not replace (section 1.10), and what now
replaces them:

- **Variables assigned rather than declared with `MustCompile(P)`**, in
  `init()` or lazily (`sync.Once`): Masterminds/semver, go-humanize. A
  variable qualifies if it is declared and every assignment assigns
  `regexp.MustCompile(P)` with the same pattern. Such a variable may be
  nil where it is used: before `init()`, or in an initialiser that runs
  first. So may a package-level variable declared with `MustCompile`, if
  an initialiser uses it through a call that go/types does not order
  initialisation by (an interface's method). For those receivers, the
  converter evaluates the receiver before the arguments and panics as
  the method does on nil. That is always, except that `FindAll`,
  `FindAllIndex`, `FindAllString`, `FindAllStringIndex` and `Split`
  return nil for `n == 0` (`regexp_rewrite_test.go` checks this against
  package regexp). A dropped `MustCompile` becomes `new(regexp.Regexp)`
  rather than nil. Exported variables now qualify too: the helper sees
  every package that can assign them.
- **Patterns built from pieces** (`regexp_known.go`). These are
  concatenations, conversions, and `fmt.Sprintf` of known strings and
  `int` constants. A known string is a constant, or a string variable
  declared with a known initialiser and never assigned otherwise, whose
  address is never taken. Masterminds/semver's
  `fmt.Sprintf(..., ops, cvRegex)` with a local `ops` is one, and so is
  blackfriday's `"..." + urlRe` with a package-level `urlRe`. A
  package-level variable is known only where its initialisation has
  happened: in initialisers that refer to it, in `init()`, and in other
  packages. In other functions it is not known, because an initialiser
  could call them first.
- **`ReplaceAll` replacements** that are `[]byte` literals of constants
  (`[]byte{}` in blackfriday) or known strings.
- **`\p{L}` classes** exceeded the bound of 4,096 transitions, because
  each state had about 1,600 intervals. A step now finds the rune's
  group once (runes on which every state behaves the same), then each
  state's transition on the group. The transition of most groups is the
  default, and only the other groups are tested. go-cmp's identifier
  patterns now have 1,623 to 1,641 (intervals plus exceptions). xpathPart
  in x/text has 4,308 (tagged). Other patterns have about the same size
  as before.

Results:

- **Call sites:** 39 of the 63 matching calls in the corpus (of `Match`,
  `Find`, `ReplaceAll` and `Split` methods and functions) are now
  rewritten (28 before). The other 24 are:
  - 19 with dynamic receivers: struct fields, parameters, function
    results (gorilla/mux alone has 9; hashicorp/go-version's
    lazily built pattern uses `strings.Join` of a slice);
  - a pattern built by iterating over a map (go-humanize);
  - a replacement that a function computes (x/text);
  - three calls with a known pattern:
    - semver's `constraintRangeRegex.FindAllStringSubmatch`, whose
      tagged automaton has size 149,592 (the bound is 50,000);
    - blackfriday's `htmlTagRe.ReplaceAll`, whose reversed automaton
      (which finds where a match starts) has more than 256 states (now
      rewritten, section 1.13);
    - a replacement in a `[]byte` variable (html/template).
- **Harnesses of section 1.10:** the three `\p{L}` patterns are now
  decided in 18 to 24 s (each found match confirmed with Go's regexp).
  The other 31 have the same verdicts and times as before.
- **Corpus:** the same packages convert, with the same 9,341 and 6,739
  sites.
- **Race oracle** (K13, at `de834485fd`/`c655d2feeb`; no case uses
  regexp; the initialisation order and the converter changed): one
  verdict changes. `TestRaceMapBigKeyDelete` goes from race in 389 s to a
  time-out at 600 s, and stays one when re-run alone. On the 309
  harnesses that are conclusive in both runs, the time goes from 6,480 s
  to 6,693 s, with the big-map cases varying both ways (for example,
  `TestRaceMapVariable2` drops from 589 to 385 s). In
  `TestRaceMapBigValAccess1` (121 s to 172 s), the two builds produce
  CNFs of the same size whose variables are numbered differently.
  MiniSat takes 108 s and 169 s on them, while z3 as a SAT solver takes
  161 s and 164 s: the change is in MiniSat's order, not in the formula.

### 1.12 Encodings of the runs (after FShell)

FShell (Holzer and Tautschnig) encoded trace automata either as
instrumented code or directly as a propositional formula, which was up
to 700 times faster there. Most of that gain came from removing the
monitor code at every program location. A run here is one step per rune
in one loop, so the question was which parts of the direct encoding
help. Measured with MiniSat:

- **Fewest bits for states and groups** (unsigned, ⌈log₂ n⌉ bits rather
  than 32): within noise everywhere (regexp-dfa3 6% fewer variables, the
  same clauses). Not kept.
- **The nondeterministic automaton for membership** (one Boolean per
  kernel state, each step a disjunction, as formula ϕ of the thesis),
  kept (`regexp_nfa.go`). On the 34 corpus patterns with `MatchString` on
  4 and 8 bytes it gives the same times; on 32 bytes the solver takes up
  to 2.8 times less (p33: 0.82 to 0.29 s). Patterns whose deterministic
  automaton explodes now fit: `a[ab]{8}$` and `a[ab]{12}$` exceeded 256
  states, and with 32 bytes they take 3 s (`regexp-nfa1`). `Find`,
  `ReplaceAll`, `Split` and submatches keep the deterministic automata,
  which encode leftmost-first priorities.
- **The group of a rune through a decision diagram** over its 21 bits,
  with shared nodes for blocks with the same intervals, rather than a
  comparison with each of about 1,600 bounds for `\p{L}`. Kept. The
  `\p{L}` harnesses of section 1.10 go from 19–24 s to 5.7–7.1 s; with
  `MatchString` on 8 bytes, the formula has 40% of the variables and an
  eighth of the clauses. `regexp-groups1` proves for every code point
  that the automaton of `\p{Greek}` agrees with `unicode.Greek`.
- **Automata over bytes** (as RE2), not done. On 32 bytes the run now
  costs 0.7 s of symex and 0.15 s of solving out of 3 s; decoding the
  runes is 0.24 s of that. About 2 s are fixed: the helper type-checks
  the regexp model (141 files) although every call is rewritten, and the
  converter reads 4.4 MB of JSON. Bytes would save at most about 0.5 s per
  call, while matching Go's positions on invalid UTF-8 (a U+FFFD of width
  1 for each byte of a truncated sequence) needs look-ahead in the
  automaton.

### 1.13 The start of a match, semver, and z3's arrays

**The start of a match through the nondeterministic automaton**
(`79a6981969`). `Find`, `FindAll`, `ReplaceAll` and `Split` find where a
match starts by running the reversed pattern's deterministic automaton
backwards from its end. If that automaton exceeds the bounds, the
backward run now uses the reversed pattern's nondeterministic automaton
(the membership encoding of section 1.12; the start is the leftmost
position at which some run accepts). blackfriday's `htmlTagRe`, which
exceeded 256 states, is rewritten: `regexp-nfa2` takes 1 s, against a
VERIFICATION ERROR after 70 s with the model. The helper's tests check
the backward runs against package regexp (`findAtNFA`,
`lastMatchBackward`).

**semver's `constraintRangeRegex`** (83 states, 42 tags, 9 groups) stays
on the model. With the bound on tagged automata raised from 50,000 to
200,000 it is rewritten, but symex takes 101 s for 430,560 steps, and
MiniSat runs out of memory at 16 GiB.

**z3 and arrays.** CBMC now runs z3 with `rewriter.blast_select_store=
true` (`fb8f21463b`), which rewrites a read of a written array into an
if-then-else over the write's index:

| Program | z3 before | z3 with the option |
|---|---|---|
| map, index, N = 6 | 26 s | 0.4 s |
| map, index, N = 8 | > 300 s | 5 s |
| ints8, preallocated (CBMC's whole run) | 157 to 168 s | 12.2 s |
| map, index, N = 16; ints8; join6 | > 900 s | > 900 s |

`regression/cbmc` under `--z3` passes either way (240 s and 241 s).

**A z3 regression.** On the map index with N = 6, z3 4.16.0 to 5.3.1 take
3.9 to 4.5 s, 5.3.2 takes 47 s, 5.4.0 71 s and 5.4.1 31 s (8.7 s with
`smt.solve_eqs=false`). Bisection finds z3 commit `310a6668c` ("Fix
macro-induced solve-eqs performance regression (#11235)", which makes
solve-eqs skip variables defined by macros): 4.3 s at its parent,
40.5 s with it. A report with the formula is drafted, not filed.

### 1.14 Writes at symbolic positions

ints8 (section 1.9) without growth (`ints8pre`: 8,110 steps, 1.3 million
variables, 3.9 million clauses) takes 15 s with MiniSat, 12 s with z3
and 3.5 s with cvc5. What costs is the branch that grows the slice even
where it cannot be taken: it copies the old elements with
`__CPROVER_array_copy` into an object of symbolic size, which the array
theory relates element by element. Replacing that branch by
`assume(false)` (not sound) gives 782 steps instead of 7,760 and 0.14 s.
A C program that grows an array with `memcpy` in the same way takes 73 s
with MiniSat, and z3 and cvc5 time out at 600 s. Tried and not kept:
storing the appended values one by one instead of the copy (no change),
allocations of constant size when growing (slower), the copy as an
`array_comprehension` (type mismatch in the converter, not pursued),
and CBMC's array options (`--arrays-uf-always`, `--arrays-uf-never`,
`--refine-arrays`, `--no-array-field-sensitivity`; no real gain).

## 2. Maps with an index (`--go-map-index`)

### 2.1 Problem

A map is a header `{len, cap, keys *K, vals *V}`; lookups, assignments
and deletions search `keys[0:len]` with Go's `==` (`go_maps.cpp`). That
needs a loop iteration per entry and a chain of key comparisons. The
benchmark (`benchN.go`):

```go
m := map[int]int{}
for i := 0; i < N; i++ {
	m[cprover.Nondet[int]()] = i
}
k := cprover.Nondet[int]()
v, ok := m[k]
if ok {
	cprover.Assert(v >= 0 && v < N, "value in range")
}
delete(m, k)
_, ok = m[k]
cprover.Assert(!ok, "deleted")
cprover.Assert(len(m) <= N, "at most N entries")
```

times out after 900 s for N = 8 with MiniSat (with or without its
preprocessor), z3 and cvc5 (`--unwind N+2 --unwinding-assertions`).

### 2.2 Design

`py`'s `--python-smt-containers` represents containers by unbounded
arrays with quantified operations, and requires an SMT back end. For Go
maps, an index suffices, and it works with both back ends (the SAT back
end handles unbounded arrays with its array theory):

- Maps whose keys are integers of at most 64 bits or booleans get a
  header component `pos *[inf]int` (`go_type_convertert::map_type`).
  `pos[k]` is one more than the position of key `k` in `keys`, 0 if `k`
  is absent. Booleans index as 0 or 1 (any non-zero byte is true).
- `map_find` reads `pos[k]` instead of searching.
- New keys (`map_insert`, map literals, arbitrary maps of
  `nondet_value`) set `pos[k]`.
- Deletion (`remove_entry`, also used by reflect's `mapDelete`) moves
  the last entry into the hole and updates both positions.
- `make` and `clear` allocate a new, zeroed index (a typed allocation of
  the unbounded array).
- `range` keeps iterating over `keys`.
- The data-race check treats accesses of `pos` as accesses of the map,
  as it does for `keys` and `vals`.

Other key types (strings, floats, pointers, interfaces, structs, arrays)
keep the search. Floats would need care (+0 and -0 are equal keys, NaN
never equals itself); pointers could index by their bits.

A related change: `make(map[K]V, n)` with a constant `n` of at most 1,024
now allocates `n` entries, so that the map does not grow while it has at
most `n` entries (commit `c7ef15dc98`; capacity is not observable).

### 2.3 Results

`benchN.go`, times in seconds:

| N | MiniSat, search | MiniSat, index | z3, search | z3, index | cvc5, index |
|---|---|---|---|---|---|
| 4 | > 900 (16 without preprocessor) | 1.0 | 0.7 | 0.4 | not run |
| 8 | > 900 (also without preprocessor) | 8.5 (11 without preprocessor) | 597 | 35 | > 900 |
| 16 | > 900 (also without preprocessor) | 150 (106 with `make(..., 16)`) | not run | > 900 | not run |
| 32 | not run | out of memory (14 GiB) after 62 s | not run | not run | not run |

For N = 16 with the index, MiniSat gets 7.8 million variables and 26.5
million clauses from 3,164 steps, mostly from the array theory's
constraints on the index: every update of `pos` is a new array, and the
theory relates every pair of indices read from them.

Race oracle (`~/go-scratch/race/oracle`, the 26 `map.*` harnesses,
`--go-race-check --unwind 4`, 8 GiB, 600 s, 4 jobs), against the same
build without the flag, run right after:

- Same verdicts, except `TestRaceMapVariable2` (race after 375 s, now a
  time-out): symex gives 132,840 steps instead of 86,684, and SAT
  solving dominates.
- The 24 harnesses with the same conclusive verdict took 1,546 s
  instead of 1,807 s; `TestNoRaceMapRangeRange` 227 s to 28 s,
  `TestRaceMapRange` and `TestRaceMapRange2` about 100 s to 28 s. The
  harnesses with large keys or values (`BigKey*`, `BigVal*`) do not use
  the index; their times vary by up to 1.5x from run to run.

`regression/go` passes with `--go-map-index` added to every test;
`map-index1` covers the index's operations.

### 2.4 Open questions

- Whether the index should be the default. It is far better than the
  search for maps of more than a few entries under both back ends, but
  its array-theory cost grows quickly (N = 32 runs out of memory), and
  under the race check one harness got slower.
- The steps added under the race check (shadow memory of the index
  object is the likely source; not yet confirmed).
- Keys of other types: strings through a hash would need a sound
  collision treatment; pointers by their bits; floats with the special
  cases of +0/-0 and NaN.
