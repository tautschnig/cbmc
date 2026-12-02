# Go front-end: scheduling-constraint refinement and compositional reasoning

Status: plan. Nothing in this document is implemented, except where a
section says so. Each step is a spike: a small experiment that answers
one question, with a criterion that decides what happens next. Spikes
are sized S (a day or less), M (a few days) or L (a week or more).

There are two tracks. They are independent: track A makes the
whole-program check cheaper, track B lets a program be verified in
parts. Track A also benefits C programs with threads.

## A. Scheduling-constraint refinement (YOGAR)

### A.1 Motivation

Profiles of the hard Go harnesses of the race oracle (`perf`, and the
phase times of `--verbosity 9`, with MiniSat and CaDiCaL):

* Cases that are decided spend 90 to 98% of the time in the SAT solver.
* `TestNoRaceSelect4` and `TestRaceCrawl` run out of memory while the
  memory model builds its constraints (read-from: 0.4M and 5.4M,
  from-read: 111M and 337M).
* `--refine-concurrency`, which only adds from-read constraints lazily,
  changes no verdict, is mostly slower with MiniSat, and helps some cases
  with CaDiCaL (`TestNoRaceForInit`: 358 s to 273 s). With it, Select4
  reaches the solver (26M variables, 120M clauses) and still fails.

The current encoding (`memory_model.cpp`, `memory_model_sc.cpp`) has, per
shared access, a clock; and constraints for program order (`po`), the
choice of the write a read reads from (`rf`, with `rf-order`), write
serialisation (`ws`) and from-read (`fr`). The race check compares
clocks of synchronising events; the deadlock check
(`__CPROVER_blocked_until`, `__CPROVER_deadlocked`) reads values in the
final state.

YOGAR-CBMC (Yin et al., TACAS 2018 competition contribution; the method:
"On Scheduling Constraint Abstraction for Multi-Threaded Program
Verification", IEEE TSE 46(5), 2020, arXiv 1708.08323) drops the whole scheduling constraint: no clocks, no
`ws`, no `fr`, only `rf` choices and value equalities. A model of the
solver is checked by building the event order graph (EOG) of program
order and read-from edges and deriving orders with three rules; a cycle
makes the model spurious, and the negation of its kernel reason (a few
guard and read-from literals) is added. We implement the method from
the papers; we do not reuse code of Yogar-CBMC.

Yin et al., "Incremental Verification of Concurrent Programs through
Refinement Constraint Adaptation" (ISSTA 2025, doi 10.1145/3728976)
store kernel sources (the read-from and happens-before facts a cycle is
deduced from) and reuse those whose events still exist in a later
version: 13.8 times faster on the third versions of 21 SV-COMP tasks.
It applies only once A.3 exists.

### A.2 Spikes

**A0. Where is the formula? (S)** Count variables and clauses per
constraint kind (`po`, `rf`, `rf-order`, `ws`, `fr`, race, deadlock) on
the profiled cases. If clocks, `ws` and `fr` are not most of the
formula, the expected gain of dropping them is small; stop or re-plan.

*Result.* Measured with a build that records, per kind of constraint,
the variables and clauses the conversion adds (tag
`exp/a0-formula-share`; the share of a clock goes to the first
constraint that mentions it). The clauses of the scheduling constraint
(`po`, `rf-order`, `ws`, `fr`) are 12 to 47% of the formula (median 22%)
on nine Go harnesses, and 30 to 48% on eight SV-COMP `pthread` tasks;
the race bounds add 2 to 12%, the final-state reads of the deadlock
check 2 to 16%. Most of the rest are the value equalities of `rf` (8 to
59%) and the program. By size alone, the criterion fails.

But the same build, with the scheduling constraint left out
(`A0_DROP=1`), solves the first abstraction of each Go harness in 0.003
to 1 s, against 22 to 588 s for the complete formula (`TestNoRaceForInit`
231 s, `TestNoRaceDeferAtomicStore` 588 s; `TestNoRaceChanWaitGroup` and
`TestNoRaceWaitGroupConcurrentAdd` time out at 900 s). The hardness is in
the ordering, not in its size. The models found are spurious, mostly
through races and deadlocks that the unconstrained clocks make trivial,
so the cost of a complete refinement loop for the Go checks depends on
A4 and A5. One C task goes the other way: `triangular-longest-1` takes
129 s complete and times out without the scheduling constraint.
Decision: continue with A1.

The SV-COMP measurements use `--64`: with `--32`, the C library's
`pthread` models fail to preprocess on this host (no 32-bit system
headers, `bits/wordsize.h`), so `pthread_create` has no body and no
thread runs. This also holds for the earlier comparisons of all 802
tasks (all ILP32), whose 176 `pthread` tasks are therefore not
meaningful. With `gcc-multilib` installed, a new baseline of these 176
tasks (current build, 6 GiB, 120 s, `--unwind 6`): 57 successful, 21
failed, 60 timeouts, 38 out of memory. Of the 20 results that differ
from the expected verdict, the misses are bugs beyond the unwinding
bound, and the false alarms are properties the runner should ignore
(assertions of the C library's models, such as "must hold lock upon
unlock", or `reach_error` in a no-overflow task).

**A1. EOG validator, offline (M).** After a SAT result, build the EOG
from the model (guards and chosen `rf` literals) and derive orders with
YOGAR's rules 1 to 3; report cycles. Run it on models of the current,
complete encoding (`regression/cbmc-concurrency`, Go oracle harnesses):
it must never find a cycle there. Decides: the validator is correct
and fast enough to run once per refinement.

*Result (branch `yogar-spikes`, `memory_model_eog.cpp`).* The graph has
a node per executed event (one per atomic section, whose events share a
clock), edges for program order, spawns (the nth spawn of the equation
spawns thread n), final atomic sections (after all other events) and the
model's read-from choices; rules 2 and 3 add derived orders until a
fixpoint, with a reachability matrix recomputed per round. YOGAR's
graph check is incomplete by design (deciding whether read-from choices
have an interleaving is NP-complete); "not sure" falls back to an exact
check (A2).

* Models of the complete encoding (with `--refine-concurrency` and the
  from-read constraints kept): never a cycle, in 50 tests of
  `regression/cbmc-concurrency` and 10 Go harnesses and C tasks.
* Models without the scheduling constraint: a cycle in 65 of the first
  models of 85 tests; of the other 20, 19 are tests whose property fails
  (the model may be real), and one, `data_race2`, a race that the
  unconstrained clocks of the race check make trivial (A4). Every one of
  the 834 models checked on 9 Go harnesses and 4 C tasks had a cycle.
* Cost: at most 0.53 s per graph (5,411 nodes, `TestNoRaceDeferAtomicStore`),
  mostly under 0.02 s; at most two rounds of derivation.

Still to show (A2): that each cycle is real, by the exact check. A
validator that reported cycles too readily would also prune feasible
executions; the complete encoding's models never having one is evidence,
not proof.

**A2. Reachability without the scheduling constraint (L).** Behind an
option, encode only `rf` and value equalities; refine with kernel
reasons from A1. Properties: assertions only (no race, no deadlock
check). Compare on the SV-COMP `pthread*` directories against the
current encoding and against YOGAR's published refinement counts.
Decides: whether refinement counts stay small (YOGAR: mostly fewer than
80) for CBMC's encoding of threads.

*Result (branch `yogar-spikes`, `--refine-scheduling`).* The scheduling
constraint goes to a deferred equation; each model's graph is checked,
and a cycle adds a clause per node on a cycle (up to 64): the negation
of the guards and read-from choices its edges need (paths of least
weight, a run of program order in a thread reduced to its first and last
event). If the graph shows no cycle, the deferred constraint is added and
the rest is exact. Atomic sections (one node), spawns and final atomic
sections are in the graph (part of A3). Sound: all 113 tests of
`regression/cbmc-concurrency` without the data-race check pass, also
when the deferred constraint is added at once; no verdict differs on the
176 SV-COMP `pthread` tasks.

Speed is mixed. On the `pthread` tasks (120 s, 6 GiB): 3 more tasks
decided (`queue_ok_longer`, 257 s before), 20 fewer (the `fib` and
`triangular` families), 16 out-of-memory become timeouts; of 58 decided
both ways, 17 faster and 22 slower. For `triangular-1`, the first solve
of the abstraction alone does not end in 120 s, against 5 s for the
complete formula: without the order of events, the values of the
program are much less constrained. The refinements do not converge on
`fib_safe-6` (1,374 rounds in 300 s; Yin et al. report 394 s for
Yogar-CBMC on it). Bounding the rounds before the deferred constraint is
added (`A2_BUDGET`) recovers `fib_safe-6` (11.5 s with 100 rounds,
against 13.9 s) and `queue_ok_longer` (79 s with 20), but not
`triangular-1`. Go harnesses without the race check (600 s):
`TestNoRaceWaitGroupConcurrentAdd` is decided in 145 s (a timeout
before); five others are slower, up to 4.6 times (`TestNoRaceDeferAtomicStore`).

Next: a time budget for the solves of the abstraction (not only a
number of rounds), and the race and deadlock checks (A4, A5), which the
Go harnesses need.

**A3. Synchronisation in the EOG (M).** Map CBMC's atomic sections,
spawn and join, `_Atomic` objects and Go channel headers to EOG edges or
derivation rules. An atomic section is a block of events that no other
thread interleaves with: either one EOG node, or extra rules. Decides:
a semantics, with tests where each construct alone makes a model
spurious.

*Time budget.* `--refine-scheduling-time-limit N` bounds the total time
of the solves of the abstraction; then the scheduling constraint is
added (MiniSat can now be used again after a time-out). With 2 s:
`triangular-1` is decided (29 to 49 s, against 5 s with the complete
formula from the start: the solver continues with what it learnt from
the abstraction), `queue_ok_longer` in 6.8 s (257 s complete),
`fib_safe-6` in 10.8 s (13.9 s). On the 176 `pthread` tasks (each run
with 8 others in parallel, 2 s): 3 more decided, 1 fewer, 29
out-of-memory become timeouts; of 68 decided both ways, 15 faster and
21 slower (560 s against 425 s in total). (That run had 30 spurious
errors, from a solver that gave up after the scheduling constraint was
added for other properties; fixed since, it then solves again without a
limit.)

**A4. Data races as a graph property (L).** The race check must not
need clocks. With rf choices fixed, happens-before is determined: it is
program order plus the read-from edges between synchronising events.
Plan: a free literal per pair of conflicting sites claims a race; a
model with a claimed race is real if its EOG is acyclic and neither
access reaches the other in happens-before; otherwise add the clause
"these rf literals imply no race at this pair". Prove (in the document)
that this decides the same races as the interval definition of the
current check. Success criterion: the oracle (341 harnesses) gives
exactly the verdicts of MM12, and `regression/go` passes.

*Result (`ec5adedf63`).* The race bounds (clocks of synchronising
events) stay in the equation; a race of a model is refuted if the graph
orders the first synchronising event after one access at or before the
last one before the other (or its spawn): the clause excludes the race
under the reasons of that order and of both events synchronising
(their guards, synchronisation and access conditions). Order of the
clocks in any execution of the complete encoding follows from the
derived orders, so the clause holds in every execution. A race that the
graph does not refute gets the scheduling constraint. Results: the 127
tests of `regression/cbmc-concurrency` and the 281 of `regression/go`
pass under `--refine-scheduling`; the race oracle (341 harnesses, with
`--refine-scheduling-time-limit 30`) has exactly the verdicts of MM12, in
4,845 s against 3,987 s (one harness faster by more than 20%, 44
slower). The races are refuted one model at a time; with many race
properties, the complete encoding is cheaper.

**A5. Deadlocks and final-state reads (M).** `__CPROVER_deadlocked`
and `__CPROVER_blocked_until` read values after all goroutines: the
last write of each object. Without `ws`, "last" is not encoded; a
final-state read becomes a read whose write must not be followed by
another, which refinement can check like `fr`. Decides: whether
deadlock-checked Go harnesses work under A2's abstraction.

*Result.* Nothing more was needed: final atomic sections are a node
after all others, so rule 3 orders a final read before every write after
the one it reads, which no execution allows; the deadlock tests of both
suites pass, and the Go harnesses (which all check deadlocks) have the
verdicts above.

**A6. Reusing kernel sources (M).** Store kernel sources (ISSTA 2025)
between runs. The open question, not answered by the paper, is event
identity across runs: (source location, spawn site, unwinding iteration
of each enclosing loop) is a candidate. Two uses: successive versions of
a program, and harnesses that share code (all Go tests share the models
of `sync` and of channels). A reused clause is sound only if all its
events exist with the same identity; check this, do not assume it.

*Result, an upper bound.* `A6_SAVE` writes the clauses of a run,
`A6_LOAD` adds them before the first refinement of a later run. With the
same program (whose symbols are then the same), the second run takes:
`TestNoRaceWaitGroupConcurrentAdd` (no race check) 14 s against 133 s
(42,303 clauses loaded), `TestNoRaceCloseHappensBeforeRead` 15 s against
46 s, `TestNoRaceMutexPureHappensBefore` 42 s against 235 s,
`queue_ok_longer` 47 s against 82 s. Reuse across versions or harnesses
needs an identity of events that does not depend on the formula's
symbols (source location, spawn site, iteration of each enclosing
loop), which the ISSTA 2025 paper does not give; not done.

### A.3 Exit criteria

Same verdicts as now on the oracle and on 802 SV-COMP tasks; then
speed. The current encoding stays the default until A4 and A5 hold.

## B. Compositional reasoning

### B.1 Background

Go has no contracts. Gobra (Wolf et al., CAV 2021, arXiv 2105.13840) is
a deductive verifier for Go: specifications in `//@` comments, in
separation logic, with permissions (`acc`), predicates with
`fold`/`unfold`, pure functions, ghost code, interface specifications
with implementation proofs, and invariants of locks and channels.
CBMC's contracts (DFCC, `src/goto-instrument/contracts/dynamic-frames`)
check and use `requires`, `ensures`, `assigns`, `frees`, `old` and loop
contracts, for sequential C programs. For concurrent programs, VCC's
methodology (Cohen et al., MSR-TR-2009-15: two-state invariants,
admissibility, claims, ownership) and "Local Verification of Global
Invariants in Concurrent Programs" (Cohen, Moskal, Schulte, Tobies,
CAV 2010) check each thread alone against invariants of shared state.

The stages below run in order. Each restricts what it accepts and
reports the rest as an error: a specification is never silently
weakened.

### B.2 Stage 1: CBMC's contracts for sequential Go

**B1.0 Pipeline (S).** DFCC is a pass of `goto-instrument`, which reads
goto binaries; only `cbmc` registers the Go front-end, and
`--export-symex-ready-goto` writes the program after instrumentation.
Options: register Go in `goto-cc` (so that `goto-cc main.go -o main.gb`
works), or run DFCC from `cbmc` for Go. Decides: the pipeline every
later spike uses.

*Result (implemented, commits up to `22ea7cc61d`).* `cbmc` applies
DFCC itself, after linking the library and before the common
transformations, given `--dfcc`, `--enforce-contract` or
`--replace-call-with-contract`. Three changes were needed for Go:

* The harness must be a function without parameters that DFCC's
  regenerated `__CPROVER__start` can call: the Go front-end now puts the
  program (package initialisation, the entry function, the check of
  unrecovered panics) into `go::$main`, the default harness for Go.
* DFCC makes static-lifetime variables arbitrary (`nondet_static`). For
  Go that makes the panic state, the runtime and the models arbitrary,
  and every property of the runtime failed. Go's static variables now
  keep their initial values. (The exclusion list of `nondet_static` did
  not work: it compares `file:identifier` with `file:display name`.)
  Open: this makes `--enforce-contract` cover only the initial values of
  package variables, which `--replace-call-with-contract` elsewhere does
  not justify (B1.3).
* Every function writes the goroutine's panic state (`go::$panicking`
  and three more), which no assigns clause can name; DFCC now has ghost
  static symbols (`dfcc_add_ghost_static_symbol`), treated like its own
  instrumentation variables.

DFCC's output does not pass `--validate-goto-model`, for C programs
through `goto-instrument` as well (symbol types, module map, functions
whose address is taken): not specific to Go.

**B1.1 A contract by hand (S).** One Go function with integer
parameters and one result; add the contract symbol the C front-end
would produce (built by the front-end from marker calls such as
`cprover.Requires(cond)` and `cprover.Ensures(cond)`); run
`--enforce-contract` on it and `--replace-call-with-contract` in a
caller. Questions: Go's results (several results, named results,
results set by deferred functions), panics (a panic inside a function
with a contract violates it, as in Gobra), and DFCC's C library
symbols in a Go model.

*Result.* Implemented with marker calls (`go_contracts.cpp`):
`cprover.Requires`, `cprover.Ensures` and `cprover.Assigns(p, ...)` (the
objects the pointers point to) as the first statements of a function
declared at package level, and `cprover.Old` in `Ensures`. Named
results denote the return value (a struct for several results). Each
contract has the implicit clauses "no panic in progress" on entry and on
return, so a panic violates the contract. Checked: postconditions with
several results and `Old`, assigns of a pointer target and of a package
variable, appends (allocation is allowed), replacement at call sites
(`regression/go/contracts-*`). Found: a dereference in a clause converts
to a nil check with a panic, a side effect that clauses must not have;
such clauses are rejected for now. They need the well-definedness of a
clause (B1.3): `*p == 1` means `p != nil && *p == 1` in a precondition
that is assumed, and must be checked to be defined where it is
asserted, respecting `&&`, `||` and `?:`.

**B1.2 Surface syntax for stage 1 (S).** Marker calls type-check with
no extra work and also run under `go test`, but `ensures` with `old`
is awkward as a call. Compare: calls at the start of the body; a
companion function per contract; `//@` comments (B2.0 and B2.1 come
earlier then). Decides the syntax of stage 1; it is a front-end
concern only, the contract symbols are the same.

**B1.3 Frames (M).** `assigns` for Go objects: struct fields, slice
elements (pointer, length, capacity), objects of locals that escape
(the front-end allocates them on the heap), maps and channels (models
in `src/go/helper/models` and `rt`). Go has no `free`: `frees` is
always empty. Decides: the assigns targets Go needs and their DFCC
encoding.

*Result, in part (`80452a73e5`, `2b0228ea74`).* Two soundness gaps of
B1.1 are closed. A clause whose evaluation would panic does not hold:
in a clause, the conditions of run-time panics (nil dereference, index,
division, ...) are obligations conjoined with it, guarded by the left
operand of `&&` and `||`, and taken on entry inside `cprover.Old`
(DFCC's `old` takes only symbols, members, indices and dereferences, so
`Old` moves inside comparisons). With `--enforce-contract`, the package
variables of the program become arbitrary after package initialisation
(`go::$havoc_globals`), so a contract that holds only for their initial
values fails (`regression/go/contracts-globals`). Variables with
references keep their values, with a warning: `cprover.Nondet` builds
values of such types with new, unshared objects, which would not cover
all states either. Not yet done: assigns targets of slices, maps and
channels, and the state of the models of the standard library.

**B1.4 Loop contracts (S).** Invariants, assigns and decreases on Go
loops (`for`, `range`, range-over-func), against DFCC's loop normal
form check.

*Result (`48916e1f34`).* `cprover.Invariant` and `cprover.Decreases`
as the first statements of the body of a `for` loop with a condition
are its loop contract; `cbmc --apply-loop-contracts` checks and uses it.
`count(n)` (`c == n` after `n` iterations) is proved for every `n`,
without unwinding. Range loops (their variables are bound in the body)
are not supported yet.

**B1.5 Methods and interfaces (M).** Contracts on methods; for an
interface method, a contract on the interface and a check that each
implementation satisfies it (behavioural subtyping), used at
dynamically dispatched calls.

*Result, in part (`f102c6ed42`).* Methods have contracts (named
`go::pkg.T.m`, also for pointer receivers); calls through interfaces are
replaced too, as the dispatchers call the method. An assigns target
whose evaluation would panic (`&c.n` with `c` nil) is a conditional
target group. Contracts of interface methods came with Gobra's syntax
(B2.5), and so did the check of behavioural subtyping (`aca81a2b0c`,
see B2.5).

**B1.6 The concurrency boundary (S).** DFCC's write sets are passed
along calls; writes of goroutines that a function starts are not in
them. Until stage 3, reject contracts on functions that (transitively)
start goroutines or use channels, `sync` or `sync/atomic`, and do not
replace calls to such functions. Test that each case is rejected.

*Result (`727dbb037e`).* cbmc rejects `--enforce-contract` and
`--replace-call-with-contract` of a function that reaches a thread start
or an atomic section (Go's channels, `sync`, `sync/atomic`), naming the
function where it does.

### B.3 Stage 2: Gobra's syntax, with the semantics of stage 1

**B2.0 Comments (S).** Parse with `parser.ParseComments` in
`cbmc-go-helper` (it now drops comments); attach `//@` lines to the
following function, method or loop with `ast.CommentMap`; pass them in
the JSON.

**B2.1 Specification expressions (M).** Gobra's expressions are Go
expressions plus `==>`, `old(e)`, `acc(e)`, `acc(e, p)`,
`forall x T :: e`, `exists`, `e in s` and ghost types (`seq`, `set`,
`mset`, `dict`). Rewrite these to marker calls, parse with
`parser.ParseExpr`, type-check with `types.CheckExpr` at the position of
the function (which resolves parameters and named results).

**B2.2 Corpus (S).** Gobra's own tests and examples (check the
licence; use them locally as inputs only). Measure, after each later
spike, the share of files and of specifications accepted; list the
reasons for rejection. This is the measure of "how much of Gobra is
supported" in stage 4.

**B2.3 Permissions as frames (M).** `acc(&x)` in a precondition: `x`
is valid and in the assigns set; in a postcondition: given back.
`acc(&x, p)` with `p` < 1: read only, not in the assigns set (DFCC's
assigns check then proves that the function does not write it).
Separation (`acc(x) && acc(y)` implies `x != y`) is dropped on both
sides: not assumed when checking the function, not asserted where its
contract replaces a call. Argue soundness in the document.

*Result of B2.0, B2.1 and B2.3 (`3b26a3cbbc`, `9ba8002c3f`).*
`cbmc-go-helper` parses comments and rewrites Gobra's specifications into
the calls of package `cprover` before type checking, so that go/types
resolves and checks them and the C++ side is unchanged (`gobra.go`):
`//@ requires`, `ensures`, `preserves` before a function, `//@ invariant`
and `decreases` before a loop, `//@ assert` before a statement; `==>` and
`old(e)` in expressions; a top-level `acc(e)` of a precondition with the
full permission is an assigns target, a fraction none, and permissions
in postconditions are dropped (given back). Everything else is an error
naming the annotation. Gobra's own tests have 32 Go files (the other
1,248 are `.gobra` files, not Go); of the 18 with `//@` annotations that
parse, the reasons for rejection are, by number of files: `decreases` of
a function (10), `fold` (9), `pkgInvariant` (7), `unfold` (5), functions
without body (3), `pure`, `ghost`, `dup` (2 each), and single files with
`forall`, `pred`, `assume`, `import` and others
(`TestGobraCorpus`, with `GOBRA_CORPUS` set).

**B2.4 Pure functions and ghost code (M).** `pure` functions: Go
functions checked to have no side effects. Ghost variables, statements
and parameters: executed by CBMC; the Go compiler never sees them, as
they are comments. Ghost types: `seq` and `set` as arrays with a length;
`mset` and `dict` later or never.

*Result, in part (`08b2a97386`).* Before a statement, `//@ ghost s` is
the statement `s`, which CBMC executes (ghost variables are ordinary
variables the Go compiler never sees), and `//@ assume e` is
`cprover.Assume(e)`. `//@ pure` before a function is an assigns clause
without targets: DFCC then proves that the function writes only its own
variables and the objects it allocates. Not done: ghost parameters and
results, `pure` functions in specifications with Gobra's restrictions
(a single return expression), ghost types.

**B2.5 Interface specifications (M).** Gobra's interface contracts and
implementation proofs on top of B1.5; `pred` members of interfaces are
stage 4 material.

*Result (`8fe3ea0e93`).* The `//@` specification of a method of an
interface type is the contract of each method that implements it: a
method of the same name whose receiver type, declared in the same file,
has all of the interface's methods (a syntactic approximation of
`types.Implements`, as the rewriting precedes type checking). The
interface's names of parameters and results are replaced by the
method's. Since the dispatchers of calls through interfaces call the
concrete methods, `--enforce-contract go::pkg.T.m` proves that `T`
implements the specification, and `--replace-call-with-contract` uses
it at dynamically dispatched calls (`regression/go/gobra-interface`).
A method that leaves unnamed a parameter or result that the
specification names is an error. A method with a specification of its
own keeps it (`aca81a2b0c`): the helper adds the function
`cbmc_<T>_<I>_<m>(receiver, arguments...)` with the interface's
specification, which calls the method, and `--function` and
`--enforce-contract` of it with `--replace-call-with-contract` of the
method prove behavioural subtyping (the interface's precondition implies
the method's, the method's postcondition the interface's;
`regression/go/gobra-interface-subtyping`). The corpus measure is unchanged (7 of 18 files): its
interface specifications use predicates (`pred`, `fold`) or functions
without body.

### B.4 Stage 3: concurrency

**B3.0 Reading (S).** VCC's technical report (two-state invariants,
admissibility, claims), the CAV 2010 paper, Gobra's lock and channel
invariants. Decides: which invariants we support, and how a thread's
view of shared state is havocked.

**B3.1 Mutex invariants (M).** A mutex protects a set of locations and
has an invariant over them. Each goroutine is checked alone: at `Lock`,
havoc the protected locations and assume the invariant; at `Unlock`,
assert it. A ghost "held by this goroutine" flag per mutex, and an
assertion at each access to a protected location, replace the
whole-program race check for those locations. Test: a harness that the
memory model cannot decide (such as `TestNoRaceMutexPureHappensBefore`)
decided per goroutine.

*Result, in part (`c29343d2b2`).* `cprover.LockInvariant(&mu, inv, &x,
...)`: inv is checked where it is declared and at each `Unlock`, and
assumed after each `Lock` (and successful `TryLock`); with `--go-modular`
(`3f97268dbc`), the protected objects get arbitrary values there
(`__CPROVER_havoc_object`). Without it, the goroutines that the program
runs change them, and havocking them anyway made objects with imprecise
value sets arbitrary. The
table of invariants is in package `rt`; package `sync`'s model calls its
hooks, which programs without lock invariants do not convert. A bank
account (`regression/go/lock-invariant`) is verified one goroutine
function at a time; the checks found two overflows and an off-by-one in
the example's first versions. The protected objects are owned by the
mutex (B3.5). Not done: reporting the property at the `Unlock` rather
than in `rt`.

**B3.2 Channel invariants (M).** Send asserts the invariant of the
value and gives up the permissions to what it points to; receive
assumes and takes them. Buffered and unbuffered channels, `close`,
`select`.

*Result, in part (`58550fc72a`).* `cprover.ChanInvariant(ch, inv)` sets
a ghost field of the channel's header (a function value `func(T) bool`,
only in programs that use it); each send checks `inv` of the value. With
`--go-modular`, a send does not block, and a receive yields an
arbitrary value that satisfies the invariant (the producer and the
consumer of `regression/go/chan-invariant` are verified one at a time;
an odd value sent is reported). Transfer of ownership with the value
(`1c6eee2904`): `cprover.GiveTo(p, ch)` before the send makes the
channel the owner of `*p` in flight, `TakeFrom(p, ch)` after the receive
makes the receiver the owner; with `--go-modular`, the object that a
received pointer points to has an arbitrary owner other than the
receiver, which the channel's invariant constrains (`OwnedBy(v, ch)`,
`regression/go/modular-chan-transfer`). Not done: `close`, ranges over
channels and `select` (reported as
unsupported with `--go-modular`), unbuffered channels' synchronisation
(irrelevant without interleavings).

**B3.3 `sync.WaitGroup` and `sync/atomic` (M).** Atomic variables with
two-state invariants (VCC): each atomic update must preserve the
invariant, and every goroutine may assume it after havocking the
variable.

*Result, in part.* With `--go-modular`, `WaitGroup.Wait` returns (the
goroutines that call `Done` are verified on their own). Not done: what
`Wait` lets the waiting goroutine assume (a contract of the goroutines,
or ownership given back), and `sync/atomic` with two-state invariants.

**B3.4 Goroutines (M).** `go f(x)` asserts `f`'s precondition and gives
up its permissions; the goroutine body is checked against `f`'s
contract; permissions come back through a channel, a `WaitGroup`, or
never.

*Result, in part.* With `--go-modular`, `go f(x)` evaluates the function
and its arguments and does not start the goroutine: `f` is verified on
its own (the program calls it). Ownership of the arguments passes with
`cprover.Release(p)` before the `go` statement and `cprover.Acquire(p)`
in the goroutine (`c3bc01b07e`): in between, the object is in flight
and no goroutine may access it (`regression/go/ownership-go-argument*`;
the test found that in-flight objects were accessible to all, fixed in
`1ee65d9a1d`). The `go` statement checks `f`'s precondition with the
arguments (`c2de5886f5`: a generated function evaluates the saved
arguments as the goroutine would and asserts the contract's
preconditions; `regression/go/modular-go-precondition`). Not done: the
precondition of methods, function values and closures (skipped without
a warning).

**B3.5 Ownership in GOTO (L).** Without separation logic, the
permissions of B3.1 to B3.4 need a run-time representation: ghost
ownership state per object (CBMC's shadow memory, `src/goto-symex/
shadow_memory.*`, can hold it), asserted at each access. Decides: the
permission model (exclusive, shared read, protected by a lock or
transferred by a channel) and its cost.

*Result (`3f97268dbc`).* `cprover.Own(p)`, `Share(p)`, `Give(p, &mu)`,
`Take(p, &mu)`, and the objects of `LockInvariant` (owned by the mutex).
Before each instruction of the program that accesses memory other
goroutines may access, `go_ownership.cpp` inserts `rt.CheckAccess`,
which checks that the goroutine owns the object, or holds the mutex that
owns it. Shadow memory did not work: goto-symex's fields are at most 8
bits, too few for an owner, so the owners are per object in a ghost
array (`go::$owners`, indexed by `pointer_object`). Its updates are in
atomic sections that only observe (`AtomicObserve(true)`), as concurrent
updates of the one array would otherwise overwrite each other, without
synchronising. A goroutine's identity is the address of an object it
allocates; the mutexes it holds are thread-local state of package `rt`.
`TestNoRaceMutexPureHappensBefore`, annotated with ownership of `x`
passed from one goroutine through `written` to the other (Own, Give,
Take), shows no ownership violation; without the Take, the access of the
second goroutine is reported. As expected, it is slow: 207 s, against
1.5 s for the program without annotations (3.1 s with `--go-race-check`)
at `--unwind 3`. In the whole program, the memory model's race check is
the cheaper check; ownership is what modular verification needs.

Soundness of `--go-modular` needs every object that goroutines share to
be owned or protected (otherwise its value in a goroutine verified alone
is the one the program gives it, not what other goroutines may write);
objects without an owner are not checked yet.

*Result, strict ownership (`c3bc01b07e`).* With `--go-modular`, an
access of a shared object without an owner fails, and a goroutine owns
the objects it allocates (`rt.OwnFresh` after each allocation of the
program and of the models); the bytes of strings, which are immutable,
are not checked. Invariants can state ownership (`cprover.OwnedBy(p,
&mu)`, `Owned(p)`), and `cprover.LockTransfers(&mu, &x, ...)` lets
objects change owners while the mutex is free: after `Lock`, an object
the goroutine does not own gets an arbitrary owner other than the
goroutine, which the invariant constrains. A buffer passed from a
producer to a consumer through a mutex and a `ready` flag
(`regression/go/modular-handoff`) is verified one function at a time;
writing the buffer after giving it to the mutex is reported.
`TestNoRaceMutexPureHappensBefore` is not verified modularly: its
argument is that the second goroutine only reads `x` after the first
has written it, which needs a ghost flag that only the first goroutine
sets. That is a two-state invariant (VCC's claims, or Gobra's
monotonic ghost state), not an invariant of one state.

*Evaluation on real code: sony/gobreaker (`3cbdb7cd6e`).* The circuit
breaker (380 lines, `sync.Mutex`, `time`, `defer`/`recover`, function
fields) was verified with `--go-modular`: one function, `Protect`,
declares the lock invariant `state` in range and, when half-open,
`counts.Requests <= maxRequests`, protecting the fields `state`,
`generation`, `counts` and `expiry`, and freezes the rest (the
configuration). The harness calls `Execute` once. It needed three
extensions, all general: a field written `&x.f` in `LockInvariant`
protects only that part of the object (a region; the regions are
numbered by the converter and each access's region is decided
statically from its type and fields, or from the offset of a pointer
to a part, as in `Counts.onRequest`); `cprover.Freeze(p)` makes an
object immutable (all goroutines read it, writes are reported); package
variables that only the initialisers write (`var ErrOpenState =
errors.New(...)`) are not checked. The first version looked the
regions up at run time and took 260 s (26 M variables); with the static
classification, and arbitrary values of their types (rather than
arbitrary bytes) for protected fields without references, 20.5 s
(2.8 M variables, 1 GB). Two seeded bugs were
found in 20 s each: a read of `counts` without the mutex, and admitting
one request too many when half-open (`>` for `>=` in `beforeRequest`),
which breaks the invariant at `Unlock`. For comparison, the whole
program without annotations takes 113 s with 2 goroutines that call
`Execute` and does not finish in 1,700 s with 3; the whole program with
the ownership checks runs out of 16 GB with 2. The second seeded bug
needs at least 3 goroutines in the whole program (one to trip the
breaker, two to be admitted when half-open). The test
`regression/go/modular-guarded-fields` is a reduced form.

*Soundness review (2026-11-18).* A review of `--go-modular` found 22
small programs that it verifies although their concurrent executions
fail (the review and the programs are local, not committed). The
causes, most severe first: (1) the checks are only inserted if the
program calls an ownership primitive; (2) all functions run with one
goroutine identity, so a `go` statement takes nothing away from its
parent, and closures started by `go` are never verified (also global
slices and maps from initialisers, a struct's fields outside the lock
invariant without `Freeze`, `WaitGroup.Wait`); (3) `copy`, `clear`,
the models (such as `sort.Ints`, `reflect`) and `sync/atomic` are not
checked; (4) `TryLock` never fails, `len(ch)` is 0, `Cond.Wait` never
returns; (5) two instances of a struct in one allocation share their
region owners; (6) invariants that read unprotected state, or channel
invariants declared after a buffered send, make the assumptions
vacuous or unestablished; (7) only received pointers, not slices or
objects reachable from them, get an arbitrary owner; (8) goroutine
preconditions of methods and closures are skipped, and goroutines
started by package initialisers are not considered. Until they are
fixed, `--go-modular` is a bug finder, not a proof.

**B3.6 Mixing (M).** A program in which some goroutines are verified
by contracts and the rest by whole-program BMC with the memory model.

*Design only.* Not implemented, because the semantics of the boundary
are not simple. A goroutine verified by its contract (abstract) and one
verified with the memory model (concrete) share objects. For the
concrete side, the abstract goroutine must still write those objects:
its contract would have to be turned into a concurrent environment,
that is, a goroutine that, at every point where it could hold the
mutex, havocs the protected objects subject to the invariant, and that
sends arbitrary values satisfying the channel invariants. For the
abstract side, the concrete goroutines must keep the invariants and the
ownership discipline, which means checking them with `CheckAccess` and
at each `Unlock` and send, in the whole-program run. The two halves are
then a rely-guarantee pair: the concrete run guarantees the invariants
that the abstract goroutines rely on, and the generated environment
guarantees those that the concrete run relies on. The checks exist
(B3.1, B3.2, B3.5); what is missing is the environment goroutine and a
way to choose which goroutines are abstract (such as
`--go-abstract-goroutine f`). The cost of the concrete half is the
whole-program cost with ownership (207 s against 1.5 s on
`TestNoRaceMutexPureHappensBefore`, B3.5), so mixing pays off only
where the abstract goroutines remove most of the interleavings.

**B3.7 Modular verification without annotations (spike).** Users would
not know which annotations modular verification needs, and would read
the failures that a missing one causes as false positives. Most
annotations restate how a Go program synchronises, which a static
analysis can find; the rest are races (true positives) or invariants.

*Result, part 1: a fork per go statement (`cd28ecd19b`).* With
`--go-modular`, a go statement runs its goroutine in a branch of its own
that ends with it, with a fresh identity and no mutex held; the program
continues without it. The goroutine is verified where the program
starts it, with what the program passes, so harnesses that call
goroutine functions are no longer needed, and closures are verified
too. The checks are on with `--go-modular` whether or not the program
has ownership annotations. Captured variables that nothing assigns
after their declaration are immutable, the runtime's own objects
(environments of closures, go statements and method values, the copies
in interface values) are not checked, received pointers and slices get
an arbitrary owner, and methods' preconditions are checked at go
statements. Of the review's 22 unsound programs, 7 are now reported
(P1, P2, P2b, P9, P16, P18, and P13b as a deadlock), and 3 more when
their goroutines are started by go statements rather than called by
the harness (P4, P5, P12); 12 remain (atomics, `TryLock`, `len(ch)`,
`copy` and models, region collision, channel-invariant redefinition,
nested received objects, vacuous invariants, initialisers' goroutines).

*Result, part 2: inference (`--go-infer`, `46e3dc2249`;
cbmc-go-helper's `infer.go`).* The helper analyses the
type-checked user packages, writes the annotations as Go source, and
runs again on the program with them, as if the user had written them:

- Which fields a mutex protects: a lockset analysis (Lock adds `x.mu`,
  Unlock removes it, a deferred Unlock keeps it to the end, branches
  intersect, methods get the locks held at all their calls; accesses of
  an object under construction, until its variable reaches a go
  statement or a send, do not count). A field written, and accessed
  with `x.mu` held, is protected by it; the other fields are frozen when
  the object is published. Package-level mutexes protect package-level
  variables in the same way (a generated `init`).
- Publication: a generated `CbmcPublish<T>(p *T)` (the lock invariant
  with the protected fields, then `Freeze`) is called before each go
  statement that passes an object of `T` (argument, receiver, or
  captured variable).
- The lock invariant (Houdini): candidates are the range of the
  constants of an enumeration-typed protected field, the program's
  comparisons between fields of one object (as `<=` and `>=`), and
  these under each constant of the enumeration (`p.state != C || a <=
  b`). Each is asserted on its own (`cprover.LockInvariantCheck`) at
  publication and at each `Unlock`, and assumed together after each
  `Lock`; Houdini drops those that fail until none fails (first with
  the script `scripts/go_infer_houdini.sh`, now inside cbmc, see B3.12).
- Channels of pointers: a send of a variable that the sender does not
  use afterwards is a transfer (`GiveTo` before the send, `TakeFrom`
  after a receive into a variable); if all sends of the element type
  are, `make` declares `cprover.ChanInvariant(ch, v != nil &&
  cprover.OwnedBy(v, ch))` (`v != nil` alone if the values are
  allocated where their variables are declared).

On sony/gobreaker without annotations (the harness starts one
goroutine that calls `Execute`, with requests that fail or not), the
inference finds the same protected fields as the hand-written
annotations (`state`, `generation`, `counts`, `expiry`), freezes the
configuration, and Houdini reaches its fixed point in 2 rounds (58 s
and 56 s, against 20.5 s with the annotations) with the hand-written
invariant (`state` in range, half-open `==> counts.Requests <=
maxRequests`) and three of its consequences. With two goroutines a
round takes 239 s (6.5 GB): the ghost array of owners, with about 600
updates and 600 reads whose indices goto-symex cannot resolve, gives
17.6 M variables. Of the two seeded bugs, the read of `counts` without
the mutex is reported; admitting one request too many when half-open is
not, as Houdini drops the invariant that the buggy code breaks: without
a specification, the only sign is that the inferred invariant is
weaker than the correct program's.

Small programs (`regression/go/infer-*`): a counter whose methods lock
its mutex verifies, and a goroutine that reads the field without the
mutex is reported; the same for a package-level mutex and variable; a
producer that hands a pointer over a channel verifies, and one that
writes it after the send is reported; a pool with a configuration
verifies after one Houdini round. Not inferred yet: results that
goroutines write into the elements of a slice and the parent reads
after `WaitGroup.Wait` (reported as a race), mutexes not reached as
`x.mu` from a variable, `sync.RWMutex`, local variables protected by a
local mutex, more than 4 fields per mutex, transfers through slices,
maps and structs, and reads whose results are unused (`_ = c.n` is not
converted, so not checked). Next: the cost of the owners (an owner per
object in shadow memory needs few bits: on a path there are only the
main goroutine and the forks on it), the remaining review findings, the
WaitGroup pattern, and Houdini inside cbmc.

### B.5 Stage 4: what remains of Gobra

With B2.2's corpus, list what is still rejected and why. Expected:
recursive predicates with `fold`/`unfold` and `unfolding` (proof
guidance for a deductive verifier; BMC can use a predicate as a
bounded check, but cannot assume one in a precondition without
generating the heaps that satisfy it), magic wands, quantified
permissions over slices (possibly as ranges of assigns), `outline`
blocks, closure specifications, termination measures beyond
`decreases`. For each: support, approximate soundly, or reject.

### B.6 Stage 3b: after B3.7 (viability spikes, 2026-11)

Four follow-ups of B3.7 were spiked to decide whether and in which
order to do them. The prevalence of the constructs they concern was
counted (syntactically, without tests and testdata) in the 3,882 Go
files of the local module cache (github.com, golang.org/x) and the
5,015 of the standard library; the counts below are files, modules /
standard library.

**B3.8 Owners in shadow memory (done, `61202da0ac`).** The ghost array
of owners was the cost of B3.7. With `--go-modular`, an owner is now an
8-bit field of shadow memory at the object's first byte; goroutines are
numbered (on a path there are only the main goroutine and the forks on
it), and mutexes and channels that own objects are entries of a table.
Two goto-symex bugs had to be fixed first: `get_field` gave candidate
objects' values of different types (`06ea4c0e14`), and
`__CPROVER_blocked_until` counted the writes of a path that had left
the atomic section (`e1bfacbbb9`; a panic in `sync.Mutex.Lock` does).
Excluding shadow memory from the writes of atomic sections, the other
fix tried, broke `regression/cbmc-shadow-memory/object-of-later-thread`,
as threads share shadow memory. Result: a Houdini round on gobreaker
takes 26 s instead of 57 s with one goroutine and 68 s instead of 239 s
with two, with the same results; symbolic execution is now the larger
part (14.5 s of 26 s). Follow-up, *per-byte owners* (M): the owner of
each byte rather than of each object, set over the object's bytes,
would replace regions (and their limit of objects of at least 9 bytes),
fix the collision of regions of two structs in one allocation (review
P8), and allow owners of slice elements (B3.10). Risk: `set_field` over
objects of symbolic size, which the former shadow-memory race check
could not always resolve.
Result (`42e0ccfb98`): per-byte owners for the protected fields only. A
spike confirmed the risk: `set_field` over an object of symbolic size
fails an invariant of the flattening (`boolbv_width`), while constant
sizes work, also with symbolic offsets. So the owner of an object stays
at its first byte, and a protected field gets its owner over its own
bytes (a field "part", of constant size) plus a mark "split" at the
object's first byte. This fixes P8 and removes the limit of 9 bytes;
owners of slice elements (B3.10) would still need symbolic sizes. The
two fields first doubled the cost of symbolic execution on gobreaker:
each `symex_assignt` copied the shadow memory with its registry of all
shadowed objects (`28300454a4` passes a pointer instead). Now a round
takes 26 s with one goroutine and 72 s with two, as before.

**B3.9 Channel operations with `--go-modular` (M, new; done,
`a235efc048`).** Not one of
the four, but the counts make it the largest gap: `select` (80 / 66
files) and `close` (54 / 52), and ranges over channels, are rejected
with `--go-modular`. Design: a modular `select` makes each case ready
or not (sends do not block; a receive yields a value that satisfies the
invariant, or, if the channel may be closed, the zero value and false);
`close` marks the channel closed for the goroutine, and receives of a
channel that another goroutine may close may see it closed; a range
over a channel is a loop of such receives.
Result: as designed, with "may be closed" decided by element type: a
receive may see the channel closed if any function closes channels of
its element type, and a send may panic if a function other than its
own does. So the common producer that sends and then closes its own
channel verifies, and a send after another goroutine's close is
reported. Treating every channel as closable gave false positives in
that pattern; deciding per channel would need an aliasing analysis.
Review program P22 (`select`) now converts, and the receive in it
yields any value.

**B3.10 Results of goroutines collected after `WaitGroup.Wait` (M,
after per-byte owners).** Rare in the programs counted: goroutines that
write elements of a slice and call `Done` are in 7 / 5 files (of 129 /
125 with go closures), more common in tests. Design: the go statement
hands element `s[i]` (the bytes of an element, which needs per-byte
owners) to the goroutine, and `Wait` gives the elements back to the
parent with arbitrary values (what the goroutines wrote). The
inference recognises `s[i] = ...` in a closure that calls `wg.Done()`
for a `wg` that the parent waits for. Low priority.
Result (`dd82dd5505`): as designed, with `cprover.GiveElement(&s[i],
&wg)` before the go statement and `cprover.TakeElement(&s[i])` at the
start of the function literal, which the inference adds; `Wait`
gives the elements back with arbitrary values. Per-byte owners of
elements needed constant sizes again: `rt.WaitReturned` sets them by
cases of 1 to 64 bytes. `rt.CheckAccess` now reads the per-byte owner
of every object with parts and compares the first and last byte of an
access (since `868c1f80c1`, every byte), and a plain read of an atomic
variable after `Wait` is fine with `cprover.AtomicDone` (see the known
gaps below).

**B3.11 The remaining findings of the review.** Twelve programs remain
unsound (B3.7). By effort, with the counts where they apply:

| Finding | Fix | Effort | Files |
|---|---|---|---|
| P6 `sync/atomic` | (done, `31cb52205e`, then step 4) reject with `--go-modular`; then loads arbitrary, read-modify-write atomic | S, then M | 40 / 171 |
| P11 `copy`, `clear` | (done, `cba0446e5a`; `clear` of a slice is a copy) check `ARRAY_COPY`/`ARRAY_REPLACE` (whole ranges) | S | 290 / 438 (copy) |
| P11b, P25 models, `reflect` | (done, `e5a0e0a4ec`) check the objects that pointer and slice arguments reach at calls of models, as writes | M | |
| P14 `len(ch)` | (done, `292530f91b`) arbitrary in `[0, cap(ch)]` | S | |
| P10 `TryLock` | (done, `292530f91b`) fails nondeterministically | S | 1 / 4 |
| P13 `Cond.Wait` | (done, `292530f91b`) as `Unlock` then `Lock` | S | |
| P15 `ChanInvariant` again, or after sends | (done, `0f82ff3ed1`) assert none is declared, and nothing was sent | S | |
| P30 goroutines of initialisers | (done, `fd99cb62a5`) no exemption of package variables if initialisers start goroutines | S | |
| P8 regions of two structs in one allocation | (done, `42e0ccfb98`) per-byte owners (B3.8) | M | |
| P23, P24 objects reachable from received values | (done, `321df0fb40`) arbitrary owners for all that the arbitrary value allocates | M | |
| P27 invariants that read unprotected state | (done, `953caba08c`) check the reads of invariants against protected or frozen objects | M | |
| `sync.RWMutex` (new) | (done, `0f75f3dccd`) lock invariants and inference with shared read access | M | 27 / 32 |

Result of the S fixes: the reproducers P6, P10, P11, P13, P13b, P14,
P15 and P30 now fail verification as they should. `copy` checks the
bytes read and written as one access each (`rt.CheckAccess`); `clear`
remains. All the findings of the table are fixed (P27 in step 6: while a
lock invariant is evaluated, each read must be of an object that its
mutex owns or that is frozen, or, where it is declared, the
goroutine's; protected objects with references get arbitrary values of
their types after `Lock`, not arbitrary bytes; gobreaker takes 37 s
instead of 30 s). The known gaps that followed are fixed too, see
"The known gaps" below.

**The known gaps (fixed).**

| Gap | Fix |
|---|---|
| an access over several parts whose ends have one owner, the middle another (missed) | every byte of an access has the owner of its first: an arbitrary byte is compared (a nondeterministic offset, also for symbolic sizes), where parts may be anywhere (`868c1f80c1`) |
| frozen data passed to read-only slice parameters of the standard library (false positive) | `may_write_through` decides on the GOTO program whether a function may write through a parameter; if not, its argument's check is a read (`f7cedc9878`) |
| a plain read of an atomic variable after `Wait` (false positive) | `cprover.AtomicDone`, which the inference adds after `wg.Wait()` for variables accessed atomically only in the goroutines it waits for (`fe36d3dcc5`) |
| `atomic.Value` rejected | values of the types the program stores, published pointers, not nil if only allocations are stored (`c4e2e62813`, `09cc47d657`) |
| elements given to goroutines: 1 to 64 bytes, 8 per path | any type, with a generated function that gives it back with a typed arbitrary value; 16 per path (`a315995913`) |
| cost (gobreaker 26 s to 38 s) | profiled: the typed values of protected objects after `Lock` cost 3.5 s, the framing of invariants 2 s, the checks of the calls of the standard library nothing measurable; the mark of parts is read only where parts may be (`e6a57749f4`): 36 s |

**Atomics (step 4).** Typed atomics (`atomic.Int64`, `Bool`, ...) and
the functions on integers are about equally common: 17 and 18 files of
the module cache, 108 and 75 of the standard library (`Pointer[T]`: 2 /
31, functions on `unsafe.Pointer`: 3 / 11, `Value`: 2 / 5). The models
are not instrumented, so atomic operations are not ownership checks.
Typed atomics are only accessed through their methods: with
`--go-modular`, each method can give the value an arbitrary value first
(what other goroutines stored), without annotations. The functions work
on ordinary variables, which the program may also access non-atomically
(such as an initialisation before the goroutines start): soundness
needs an owner "atomic" for those variables or fields (a part, as for
lock invariants), from an annotation or from the inference.
Result: both, as proposed. The typed atomics (`49da53919c`): each method
but `Store` starts from `rt.Shared[T]()`, an arbitrary value whose
objects others own; an object stored in an `atomic.Pointer` is frozen,
and so is one loaded from it. The functions (`df27e87ae1`, `cprover.Atomic`, owner
`ownerAtomic`, a part for fields): each function checks its variable
(`rt.AtomicAccess`): on one of `cprover.Atomic` it starts from arbitrary
bytes, on one the goroutine owns (or a mutex it holds) it is an ordinary
access, and anything else is reported; any other access of an atomic
variable is reported too. `--go-infer` makes the variables whose address
a function of `sync/atomic` takes atomic: package-level variables (in an
`init`), fields (in the publication function of the struct type, also
of types without mutexes), and local variables (before the go
statements that capture them or get their address). Remaining: the
functions on `unsafe.Pointer` variables of `cprover.Atomic`
(unsupported); `Value` and reads after `WaitGroup.Wait` are supported
since (see the known gaps above).

**The standard library and `RWMutex` (step 4).** Result: at each call
of the program to a function or method of the standard library (not of
`sync`), the objects of its pointer and slice arguments and a pointer
receiver are checked (`e5a0e0a4ec`), as written, or as read when passed
as interface values (to be formatted), except to `reflect`,
`encoding/...` and the `Scan` functions. This fixes P11b and P25; a
frozen object passed to a function that only reads it through a pointer
or slice parameter (such as `bytes.Equal`) was a false positive, fixed
by an analysis of the parameters (see the known gaps). Whether
code is the program's is now decided by the function's package, as the
packages converted from their source have files under GOROOT. `clear`
of a slice was already checked (it is a copy), and of a map through the
map's field. `RWMutex` (`0f75f3dccd`): `Lock` and `Unlock` are those of
a `Mutex` for lock invariants and ownership; `RLock` gives read access
to the protected objects, with the invariant assumed, and a write with
the read lock only is reported; the inference treats `RLock` as `Lock`.
A Houdini round on gobreaker takes 30 s instead of 26 s with one
goroutine (the checks of the calls of the standard library).


**B3.12 Houdini in cbmc (M).** A round on gobreaker is 0.4 s of the
helper, 14.5 s of symbolic execution, 2.6 s of conversion to SAT and
6 s of the solver; it took 2 rounds on gobreaker and 1 to 3 on the small
programs. Rounds after the first could reuse the formula: each
candidate assumed after `Lock` as `!on_i || c_i` with a ghost Boolean
`on_i`, and the solver run again under the assumptions `on_i` of the
candidates kept. `goto_symex_property_decider` already solves each
property under assumptions (`push`), so the loop is a variant of the
multi-property checker. Gain: rounds after the first in about 6 s
instead of 25 s, and no external script.
Result (`d8b1309c0f`): `houdini_symex_checkert` (goto-checker), which cbmc uses
with `--go-infer`. The helper guards each candidate's assertion and
assumption with `cprover.Candidate(c)`, a static Boolean with an
arbitrary value per candidate. After symbolic execution and conversion
(once), a round solves the properties under the assumptions that the
kept candidates' Booleans are true and the dropped ones' false (the
goals' disjunction is an assumption too, so that rounds do not add
constraints); the candidates whose assertions fail are dropped, until
none fails. The properties are then decided, with their traces, under
the kept candidates; those of the dropped ones hold vacuously and are
reported as dropped. On gobreaker the run (2 rounds, then the final
decision) takes 30 s instead of 2 runs of 30 s with one goroutine, and
80 s instead of 2 runs of 72 s with two, with the same 5 invariants
kept; the seeded race is reported. The script is removed.

**Order.** (1) The small soundness fixes of B3.11 (S), including the
rejection of `sync/atomic`: a day, and modular verification no longer
verifies the programs of the review that it gets wrong. (2) B3.9, the
largest restriction on real programs. (3) Per-byte owners, then P8 and
P23/P24. (4) Atomics, copies and models, `RWMutex`. (5) B3.12.
(6) B3.10, and P27.

## D. Plan after stage 3b (2026-11)

Decisions: Track A comes onto the working branch behind its option (A6,
the reuse of clauses across versions and harnesses, is not needed); the
leftovers of Track B are completed; the modular approach is ported to C
with pthreads, as much of it as possible as GOTO-level passes that all
front-ends share; Houdini becomes a general tool of cbmc. The broader
evaluation that C makes possible (SV-COMP's concurrency tasks, real C
code) then drives the work.

**D.1 Atomic functions on `unsafe.Pointer` (S).** `LoadPointer`,
`StorePointer`, `SwapPointer` and `CompareAndSwapPointer` on a variable of
`cprover.Atomic` are unsupported, as an arbitrary `unsafe.Pointer` may
point to an object of any type. As for `atomic.Value`: the converter
records the types of the pointers that the program converts to
`unsafe.Pointer` to store them (`unsafe.Pointer(p)` with `p` of type
`*T`); an arbitrary value is nil or a pointer to a frozen object of one
of those types, whose objects others own; a stored pointer is published.
A stored `unsafe.Pointer` whose origin type is unknown (a variable of
type `unsafe.Pointer`) stays unsupported.

**D.2 Track A on the working branch (M).**
1. Bring the spikes A1 to A5 (`932d980cb8` to `8aa3f5ffc5`) onto the
   working branch behind `--refine-scheduling` (and
   `--refine-scheduling-time-limit`); not A6 (`A6_SAVE`, `A6_LOAD`), and
   not the environment variable `A2_BUDGET` (the time limit replaced it).
2. Tests: the concurrency tests with `--refine-scheduling` as a test tag
   or a second test description, so that the mode stays tested.
3. Exit criteria, on the working branch as it is now: (a)
   `regression/cbmc-concurrency` and `regression/go` pass with
   `--refine-scheduling`; (b) the race oracle (341 harnesses,
   `~/go-scratch/race/oracle/run2.sh`) has the verdicts of the default
   encoding (results `MM14`); (c) the 802 SV-COMP tasks (`run_sv.py`):
   the same verdicts; the option changes nothing for tasks without
   threads, which a sample shows, and the 176 `pthread` tasks are
   compared one by one. Then speed. The default changes only if the
   verdicts are the same and the time is not worse in total.

**D.3 The leftovers of Track B.**

| Item | Work |
|---|---|
| B1.3 | `--enforce-contract` with package variables: havoc them on entry (they are part of the frame) instead of keeping their initial values, with `assigns` naming them |
| B2.4 | ghost parameters and results, `pure` functions in specifications (one return expression), ghost types |
| B3.1 | report a lock invariant that fails at `Unlock` at the `Unlock` of the program (the property's location), not inside `rt` |
| B3.3 | two-state invariants of atomic variables (`cprover.AtomicInvariant(&v, func(old, new T) bool)`): each atomic write asserts it, each read assumes what any sequence of such writes allows (its transitive closure from the initial value, for monotonic counters and flags) |
| B3.4 | goroutine preconditions for function values and method values (`go f(x)` with `f` a variable): the contract of the dynamic callee, by function-pointer dispatch |
| B3.6 | mixing: the environment goroutine of an abstract goroutine (havoc of its protected objects at points where it may hold the mutex, sends of values that satisfy the invariants), `--go-abstract-goroutine f` |
| B.5 | Gobra: the constructs of the corpus still rejected, each supported, approximated soundly or rejected with a reason |

**D.4 Modular verification of C with pthreads (L).** The parts of the
Go implementation that are GOTO-level in substance become passes of
`goto-instrument` (or of `cbmc`) that a front-end configures:
1. *Ownership instrumentation* (from `go_ownership.cpp`): a check before
   each access of shared memory, with the hooks that are language
   specific as flags on the GOTO program (which functions are the
   program's, which accesses are the runtime's, which allocations are
   received). Owners in shadow memory, parts per byte, the framing of
   invariants: in a C runtime library (`src/ansi-c/library`), from
   `rt.go`.
2. *Fork at thread creation*: with the modular mode, `pthread_create`
   runs the thread's function in a branch of its own, with a fresh
   identity, ending in `assume(false)`; `pthread_join` gives back what
   was given to the thread (as `WaitGroup.Wait` does).
3. *Lock invariants for `pthread_mutex_t`*: `__CPROVER_lock_invariant`,
   with the hooks of `pthread_mutex_lock` and `pthread_mutex_unlock` in
   the library's models; read-write locks; condition variables as in Go.
4. *Inference at GOTO level*: the lockset analysis, the candidate
   invariants and the transfers, on the GOTO program instead of Go's
   AST, so that Go and C (and later front-ends) share them; the helper's
   AST inference then moves to the GOTO pass where it can.
5. *Evaluation*: SV-COMP's `pthread*` and `ConcurrencySafety` tasks
   with the modular mode against whole-program BMC (verdicts and time);
   then real C code with threads.
Unions and pointer arithmetic: the owners are per object and per byte,
which does not depend on types; casts between pointer types are the
regions' only weakness (reported, as in Go).

**D.5 Houdini as a tool of cbmc (M).** `houdini_symex_checkert` is
generic but for two names.
* H0: a builtin `__CPROVER_houdini_candidate("c")` (a static Boolean
  per candidate) and `--houdini`, independent of `--go-infer`; the Go
  front-end uses the builtin; C regression tests.
* H1: candidate loop invariants for DFCC's loop contracts: a pass that
  proposes, per loop, comparisons of the loop's variables with each
  other and with constants of the loop, bounds of indices, and
  non-nullness, as clauses `!candidate || c`; DFCC turns them into the
  base case and the step; `--houdini` keeps the largest inductive set.
  Compare with `goto-synthesizer` on its tests and on SV-COMP loops, and
  use Houdini as its first stage.
* H2: candidate function contracts (pre- and postconditions of the same
  kinds) with DFCC's enforce and replace: classic Houdini.
* H3: k-induction: the kept candidates strengthen the step.
* H4: candidate lock invariants and thread-modular invariants of
  globals for C (with D.4).
* H5: assumption analysis: which assumptions a proof needs, and which
  make it vacuous.
* Limits to state with the results: only conjunctions of the given
  candidates; without induction (contracts, k-induction), invariants
  hold up to the unwinding bound only; external SMT2 solvers support
  only one flat push (the current single push per round).

**D.6 Order.** D.1; D.2; H0; D.3; D.4 with H4; H1, H2, H3, H5; then the
broad evaluation (D.4 step 5, H1's comparison), whose findings go back
into the passes.

### D. Results (2026-11)

**D.1** (`75d479936c`). Done as planned: the converter records the types
of the pointers stored through `unsafe.Pointer(p)`; an arbitrary value is
nil or a frozen object of one of them; a stored value of unknown origin
is reported as unsupported.

**D.2** (`7e708c9803` to `73741fc4b9`, cleanup `f8dcaea5da`). A1 to A5 are
on the working branch behind `--refine-scheduling` and
`--refine-scheduling-time-limit`, without the experiment switches; with
`--mm tso` or `pso` the option warns and adds the scheduling constraint at
once. The test profile `cbmc-concurrency-refine-scheduling` runs the
concurrency tests with it. Exit criteria:
* (a) `regression/cbmc-concurrency` passes with the option. Of
  `regression/go`, run with the snapshot binary of D.2, the 16 failures
  are all tests that were added or changed after the snapshot (B1.3 to
  B3.6); with the current build, all of `regression/go` passes with it.
* (c) SV-COMP, 802 tasks, 120 s and 6 GiB each: no verdict contradicts
  the default's. 22 outcomes differ, each between a verdict, a timeout and
  a memory-out. For the 176 thread tasks, 58 correct verdicts become 59,
  and the total time goes from 11040 s to 11691 s (+6 %):
  `queue_ok_longer` (3 properties) goes from a timeout to 7 s, while
  `triangular-longest-1` (no-overflow, 46 s) and `39_rand_lock_p0_vs`
  (116 s) time out, and `26_stack_cas*` (15 properties) time out instead
  of running out of memory. Of the other 626 tasks, only
  `array3_pattern*` differ (110 s and 115 s against the 120 s limit:
  timing noise; the option changes nothing without threads). On Go's
  `go-abstract-goroutine` test the option takes 431 s against 105 s.
* (b) The race oracle (341 harnesses, `run-mm6.sh`): the same outcomes
  as the default and as `MM14` (219 races, 109 without, 11 unwinding
  failures, 2 timeouts), in 5659 s against 4404 s (+28 %).
* Decision: the default stays the same, as the total time is worse
  (+6 % on SV-COMP's thread tasks, +28 % on the oracle). The
  option stays to be worked on: its losses are tasks where the
  refinement loop does not converge before the time limit.

**H0** (`1f4c547af5`). `__CPROVER_candidate("c")` and `--houdini` for all
front-ends; the Go front-end uses the same candidate variables.

**D.3.** B3.1 (`0504c40105`): a lock invariant that fails at `Unlock` is
reported at the program's `Unlock` (also a deferred one). B3.4
(`1eec2a1631`): goroutine preconditions of function values, by dispatch
on the function pointer. B1.3 (`c9866ae3aa`): with `--enforce-contract`,
package variables with references are arbitrary, with possible aliasing.
B3.3 (`ec32f1163e`): `cprover.AtomicInvariant(p, func(old, new T) bool)`,
checked for reflexivity, transitivity and at each write, assumed at each
read. B2.4 (`8ea9bb2772`): Gobra's ghost code, ghost parameters and pure
functions (inlined in specifications). B.5 (`e60d8c34c2`): predicates
(of `//@ pred` lines and `/*@ ... @*/` blocks, also methods), `fold` and
`unfold` (assertions of the instance), `pkgInvariant` (asserted by an
`init`), termination measures (checked at direct recursive calls) and
functions without a body (their calls need
`--replace-call-with-contract`); the Gobra corpus accepts 12 of 32 files
(was 7), most of the rest need predicates of `.gobra` files, which are
not read. B3.6 (`705cfd729b`): `--go-abstract-goroutine f` replaces the
goroutines of `f` by an environment that may lock a mutex of a lock
invariant once and give its objects arbitrary values that satisfy it,
asserts `f`'s preconditions and calls `Done` on its `*sync.WaitGroup`
parameters; one step only, as three cost more than 300 s instead of 86 s
on the test. It does not use `f`'s channels (a warning says so).

**D.4** (`8eaf94e929`, `ee5bee6511`). A pass on the GOTO program before
the library is linked (`goto-instrument/thread_modular.cpp`) with a
runtime in the C library (`library/thread_modular.c`):
`__CPROVER_lock_invariant(mutex, inv, object, size)`; `--thread-modular`
(each `pthread_create` runs the thread in a branch of its own, the
protected objects are arbitrary after `pthread_mutex_lock`, the
invariants are asserted at the program's `pthread_mutex_unlock` and at
each `pthread_create`, accesses of shared globals while other threads may
run must be protected by a held mutex, `pthread_join` havocs what threads
write); `--thread-modular-infer` (with Houdini; H4) infers which mutex
protects each shared global (a must-lockset analysis, atomic sections as
a mutex of their own) and candidate invariants (comparisons of integer
variables and struct fields with their initial values, 0, the program's
constants and each other). A flow-insensitive points-to analysis maps
accesses through pointers to globals; other accesses through pointers
are allowed only while no other thread runs; a variable that only one
thread, started once, accesses is its own.

The design is Go's; the code is new and language-neutral where Go's is
not: owners are per object in shadow memory, the shared variables come
from the GOTO program (which functions the threads run), and the lockset
analysis is on GOTO. What Go has that this does not yet: owners of heap
objects (Go's `OwnFresh` at allocation), give-back at join, channels.

SV-COMP's `pthread` and `pthread-ext` (176 tasks, unwind 6, 120 s, 6 GiB),
`--thread-modular-infer` against whole-program BMC:

| Property | Whole program: correct (true/false), wrong, alarms, out | Modular: correct, wrong, alarms, out | Time |
|---|---|---|---|
| unreach-call (76) | 21/7, 8, 1, 39 | 17/19, 6, 29, 5 | 4448 s / 462 s |
| no-overflow (58) | 23/0, 0, 7, 28 | 5/0, 0, 48, 5 | 3302 s / 424 s |
| valid-memsafety (42) | 5/2, 1, 4, 30 | 5/4, 0, 28, 5 | 3289 s / 435 s |

The wrong verdicts are the same in both: `fib_unsafe-*` with an unwinding
bound (6) that cuts `main`'s loop (12 iterations) before the assertion;
with `--unwind 13` both find the bug. The modular mode proves 8 tasks
that the whole program cannot in the time (`03_incdec`, `04_incdec_cas`,
`14_spin2003`, `35_double_lock_p3_vs`, `43_NetBSD_sysmon_power_sliced`,
`48_ticket_lock_low_contention_vs`), and is about ten times faster in
total. Of the 19 failures on expected-false tasks, 18 reach the error
label; modular counterexamples are not validated against the whole
program yet. Of the 29 unreach-call false alarms, 16 come from
unprotected or untracked accesses (stacks on the heap through pointers,
compare-and-swap on arrays) and 13 from invariants that the candidates
cannot express (`triangular`, `stateful`, `monabsex`, `sync01`). The
no-overflow alarms are counters that the havoc leaves unbounded, which
needs bounds that the candidates do not have.

Next for D.4, by these numbers: owners of heap objects (as Go's
`OwnFresh`), which removes most untracked accesses; candidates from the
guards of the threads' code (H1's generator, shared); validation of
modular counterexamples by a whole-program run restricted to the trace's
interleaving; then the comparison with whole-program BMC again.

**D.4, the findings acted on** (`c5cbdef809`). A closer look at the 29
false alarms changed the order: only one task (`singleton_with-uninit-
problems`) had an access through a heap pointer; most were lock-free
reads (a value read without the mutex, then compare-and-swap) and
monotonic counters. So, instead of heap owners first: a read of a
protected object without its mutex is allowed and sees an arbitrary
value (one that satisfies the invariant for the atomic sections, whose
changes are whole); the protecting mutex is the one held at all
*writes*; and each inferred integer variable or field gets the two-state
candidates "never decreases" and "never increases" (as Go's
`cprover.AtomicInvariant`), asserted at each write while threads run and
assumed by each havoc (after Lock, a read without the mutex, a join),
from the value the thread saw last. Result: 5 more tasks proved
(`01b_inc`, `09_fmaxsym-zero`, `11_fmaxsymopt-zero`, 7 properties); the
26 remaining unreach-call false alarms are 14 with unprotected accesses
(lock-free algorithms such as `butterfly`, stacks whose memory is
handed out by index, a variable initialised under one mutex and then
protected by another, read-write locks, which are not hooked yet) and 12
with invariants that the candidates cannot express. The one task with
accesses through heap pointers also has unprotected ones, so heap owners
wait.

Validation of counterexamples, as a portfolio: modular first; a SUCCESS
is the verdict (a proof up to the unwinding of the threads' own loops),
a FAILURE is decided by the whole-program run. On the 76 unreach-call
tasks: 30 correct proofs instead of the whole program's 21, the same 8
wrong (the `fib_unsafe-*` unwinding) and 1 false alarm, and less time
in total (4006 s instead of 4448 s); no-overflow 26 instead of 23,
memory safety 8 instead of 5. Restricting the whole-program run to the
modular trace's interleaving would make the confirmation cheaper; not
done.

**H1** (`510fd02275`). `--loop-invariant-candidates`: each loop without
an invariant gets a DFCC loop contract of candidates (comparisons of its
integer variables with each other, of a common type, with 0 and its
constants, with their values on entry; bounds of indices by object
sizes; for pointers: offsets within the object, the object on entry,
the same object and the order of offsets as other pointers); after DFCC
the assertions of the base case and the step are split per candidate,
and Houdini decides. On goto-synthesizer's tests: 11 of 13 as expected
(goto-synthesizer: 13; `array_uf` and `loop_contracts_synthesis_05`
need array invariants and assigns clauses), at about the same time
(0.2 to 0.6 s each). On SV-COMP's 626 tasks without threads, as proofs
for all loop iterations, the candidates prove almost nothing: 1
unreach-call task, 4 memory-safety and 1 no-overflow, against BMC's
bounded 250, 35 and 111 (BMC's results at unwinding 6 are not proofs:
42, 10 and 6 of them are wrong). The array tasks need quantified
invariants (`forall i < k: a[i] == ...`) and the overflow tasks bounds
relative to loop counters, which the templates do not have. The
comparison says where H1 helps: loops over buffers and pointers
(goto-synthesizer's domain), not array algorithms. Using Houdini as
goto-synthesizer's first stage (its CEGIS then only adds what Houdini
cannot) is the obvious next step; not done.

**H2** (`084556b1ee`). `--function-contract-candidates`: likely
contracts, decided by Houdini over the bounded executions of the whole
program (preconditions asserted at the calls, postconditions at the
returns). DFCC's enforce and replace check one function per run, so the
mutual (modular) Houdini over all functions in one formula needs a
change in DFCC (several functions enforced in one harness), or a loop
of runs with `--enforce-contract` and `--replace-call-with-contract`
per function; neither is done. The likely contracts print as
`candidate invariant: f requires c` / `f ensures c`.

**H3** (k-induction with the kept candidates). Not done. H1 is
1-induction (DFCC's base case and step); k > 1 needs a DFCC step case of
k iterations (or goto-instrument's `--k-induction` with the candidates
assumed at each of the k steps).

**H5** (assumption analysis; `7cd708e8e5`, `bd16586663`).
`--houdini-vacuity`: before the properties are labelled, each assertion
of the program's functions (not of candidates, the library or a
runtime, and not an assertion of false such as an error label's) gets a
reachability goal; Houdini decides them under the kept candidates, then
the unreached ones without candidates. Reported: properties that hold
because the kept candidates make them unreachable, with a minimal set
of the candidates responsible; and those that symex reaches on no path
(for example after a loop that the unwinding cuts). A first attempt
tested the satisfiability of the whole formula instead, which is not a
test of executions: CBMC folds the assumptions before each assertion
into that assertion's goal, so the formula without goals says nothing.

Findings on the modular SV-COMP proofs: (1) a soundness bug, fixed
(`aa956779c4`): after Lock the runtimes (C and Go) havocked each
protected object and assumed the invariant in turn, so an invariant over
several objects was assumed with the old values of those not yet
havocked; `03_incdec` and `04_incdec_cas` (3 properties) were "proved"
because the candidate `value == inc_flag` then cut off the decrementing
thread. They are now false alarms; the modular unreach-call proofs are
18 (portfolio 28). (2) Bounded vacuity: in `queue_ok*` the code after a
thread's 20-iteration loop is cut by `--unwind 6`, so the candidate
`queue.head == queue.tail` holds; whole-program BMC at the same bound
has the same weakness. With `--unwinding-assertions`, no thread task is
proved by either mode (the tasks' loops are unbounded: `while(1)
pthread_create`): the modular proofs are proofs up to the bound, like
BMC's. Unbounded ones need the threads' loops to get invariants (H1's
candidates in the thread-modular pass): a next step.

**The broad evaluation, so far.** SV-COMP's 176 thread tasks (modular,
and modular then whole program), its 626 tasks without threads (H1),
goto-synthesizer's tests (H1), the Go suite and the race oracle (D.2).
Not yet: real C code with threads (the next candidates are small
servers and libraries with pthreads and mutex-protected state, where
the lockset inference matters most), the Go benchmarks with H1 and H2,
and Go programs through the C-level pass (Go's runtime is not pthreads,
so this needs the Go front-end to emit the same hooks).

## E. Next steps (agreed 2026-11)

1. H5, Houdini's vacuity check (done: `7cd708e8e5`, with the soundness fix
   `aa956779c4` it led to).
2. The small gaps of `--thread-modular`: hooks of `pthread_rwlock_*`,
   `pthread_mutex_trylock`, condition variables and barriers; larger
   tables (lock invariants, held mutexes); protection per field rather
   than per object. Done (`b6bd38aae6`, `7ffbebdba3`, `c415b37c31`):
   read-write locks (a write under the lock for reading fails), the try
   variants (acquired if they return 0), spin locks, `pthread_cond_wait`
   (releases and acquires); barriers need no hook (they protect nothing);
   8 lock invariants and 8 held mutexes per thread; a lock invariant
   protects the region at its pointer, and accesses of a field are
   checked at the field's region. Also a fix of CBMC's model of
   `pthread_rwlock_unlock`, which failed for every writer. SV-COMP: 2
   more properties proved (`18_read_write_lock`), one timeout more
   (`43_NetBSD_sysmon_power_sliced`, a false alarm before: the larger
   tables cost). Inference per field done later (item 4's notes,
   `3ad695436e`).
3. Ownership for C: owners of heap objects at allocation and protection
   that changes over time (initialised by one thread, protected by a
   mutex later; memory handed out by index), as Go's owners and
   transfers. Owners of heap objects done (`b08e9108c7`): the thread
   that allocates an object owns it (owner 128 + its number in shadow
   memory); accesses through pointers to the heap check the owner (or a
   lock invariant). No change on SV-COMP's thread tasks (as expected:
   one task had heap accesses). Left, the larger half: protection that
   changes over time. Its two forms in the false alarms need more than
   owners: (a) parts of an array handed out by index under a mutex
   (`25_stack*`, `26_stack_cas*`: `memory[idx]` after `idx = next++`
   under `m`), which needs owners per part (as Go's per-byte parts) and
   the transfer at the protected counter; (b) objects published through
   protected pointers (lists, stacks of nodes), which after Lock are
   values other threads changed: a C heap has no typed arbitrary value
   to give them, so this needs a bounded heap model of the objects
   reachable from protected locations (as Go's received values with
   arbitrary owners, through the object factory). Both after item 4,
   unless real code (item 6) shows them first.

   Progress (2026-11, later). Form (a) done for a single counter
   (`2f6deb5021`, `147efd12cf`): under the counter's mutex,
   L = next; next = next + k, the only write of next and the only such
   take, gives the taking thread the elements L to L + k - 1 of the
   global arrays that no mutex protects (owner 128 + its number at the
   element, `__CPROVER_thread_modular_own_region`); the checks of these
   arrays use the elements' addresses. Sound because the counter only
   grows under its mutex: no two threads get the same part. This,
   with the guards of item 5's progress below, proves `25_stack` and
   `25_stack_longer-2`; `25_stack_longest-*` time out (120 s): the
   element checks at symbolic indices make the formula large. Also
   done: a thread created right before its join runs as a call
   (`3579a5d352`; unless it reaches pthread_exit, calls indirectly or
   recursively, or the program has thread-local variables), which
   proves `bigshot_s`. Not done: form (b), and several counters or
   per-array counters (`26_stack_cas*`, `36_stack_cas_p0_vs_concur`,
   `37_stack_lock_p0_vs_concur`).
   Then real code (item 6) showed the more common form first: objects
   on the heap whose own mutex field protects them, published where a
   thread starts (done, `baf6d8dbf4`); form (b), objects handed over
   through protected pointers, is item 6's (b) (done for singly linked
   lists).
4. One generator of candidates from the program's branch conditions,
   shared by the passes (thread-modular invariants, no-overflow bounds,
   H1's loops), and loop invariants for the threads' own loops in the
   thread-modular pass (H1's candidates there): without them, the
   modular results are proofs up to the unwinding only (no thread task is
   proved with `--unwinding-assertions`). Progress: candidates `x != y`, the two-state
   "x only becomes c" (each write keeps x or writes the constant c), and
   constants that reach x through locals (`40f3537c83`): 2 more tasks
   proved (`31_simple_loop5_vs`, `45_monabsex1_vs`, not vacuous). The
   threads' loop invariants: `--thread-modular-infer` with
   `--loop-invariant-candidates` first failed in DFCC, which
   instrumented the shadow-memory builtins (fixed, `DFCC: the
   shadow-memory builtins ...`); it now runs, but the base-case
   assertions of the candidates of the threads' loops lose their
   descriptions, so Houdini does not see them as candidates and they
   fail. Now Houdini recognises a candidate's assertion by its
   condition (`c8a8f1b976`), and the runtime's state is DFCC ghost state
   (`853e82a0b2`). On `31_simple_loop5_vs` with `--unwinding-assertions`
   the combination runs but proves nothing yet: one write-set check
   remains (the runtime writes `held[i]` through a pointer parameter),
   and Houdini keeps 3 of 247 candidates, dropping also the lock
   invariant `a != b` that proves the task without loop contracts, as
   the loop step havocs `a`, `b` and `c` (the loop's write set) before
   the lock. Both addressed in the commit after: the loops get the
   lock invariants of the mutexes not held at their heads as (candidate)
   clauses of their invariants, and the runtime writes no ghost state
   through pointers. Houdini still dropped `a != b` on that task. The
   cause (found with the trace of the first round's failing property;
   Houdini now lists, at verbosity 10, the property that drops each
   candidate, `cf9d98ca23`): without `--dfcc`, the DFCC harness of
   `--loop-invariant-candidates` is `main`, and DFCC, as for a proof
   harness, made all static-lifetime variables arbitrary, so every
   candidate that holds initially failed at the start of `main`. The
   program's entry now starts in its initial state (`60121d68e3`; this
   also affected H1 on sequential programs). Further fixes that the
   benchmark runs found: DFCC stopped on `pthread_exit`'s write of
   `__CPROVER_threads_exited` (no definite size; now ghost state,
   `290d62dc97`; the `triangular` tasks); DFCC did not instrument
   SV-COMP's `__VERIFIER_atomic_` functions (taken for CPROVER
   functions), whose calls to the runtime then lacked the write set and
   crashed the SAT encoding (`d629dcf5a0`; `02_inc_cas`, and the
   timeouts of the `26_stack_cas` tasks); `--houdini-vacuity`'s goals
   before DFCC's checks (which have no source location) lost their
   class (`9227acfa4a`); DFCC's inferred loop write sets dropped the
   globals that only callees write (`d92aa08f05`); the lock hooks
   havocked variables without two-state candidates through their
   region (`__CPROVER_havoc_slice`), which DFCC's inference cannot see
   and which crashed the construction of traces; each protected
   variable now has its own havoc function (`6ca737a6a0`); and loops
   without candidates had no contract, so DFCC left them to the
   unwinding: they now have the invariant true (`3896231b19`). With the
   last change every loop of the program is replaced by its step, so
   the results do not depend on `--unwinding-assertions` (the runs with
   and without it give the same results).

   Result, SV-COMP thread tasks (unreach-call, `--thread-modular-infer
   --loop-invariant-candidates --unwinding-assertions`, unwind 6, 76
   tasks): 13 correct-true, proofs for all unwindings (0 before); 26
   correct-false; 0 wrong (the `fib_unsafe` tasks, wrong before as their
   bounded runs were vacuous, now fail); 36 false alarms; 1 timeout
   (`reorder_2`, expected false); no crashes, no out-of-memory (4
   before, `queue_longer` and `stack_longer`). Proved: `01b_inc`,
   `09_fmaxsym*`, `11_fmaxsymopt*`, `14_spin2003`, `18_read_write_lock`,
   `29_conditionals_vs`, `31_simple_loop5_vs`, `35_double_lock_p3_vs`,
   `43_NetBSD_sysmon_power_sliced-pthread`, `45_monabsex1_vs`,
   `48_ticket_lock_low_contention_vs-pthread`; none vacuous by
   `--houdini-vacuity` (what it reports unreachable are DFCC's own
   checks of loop copies that symex does not reach, and one loop exit of
   `11_fmaxsymopt*` that the kept candidates rule out). For comparison,
   the latest modular run without loop contracts (`d4d`, bounded) had 19
   correct-true up to the unwinding and 6 wrong. Of its 19, not proved
   now: `fib_safe-*` (6; the invariant relates `i`, `j` and the number
   of steps, beyond the candidates), `queue_ok`, `queue_ok_longest` (the
   queue's indices are struct fields, and the element arrays need
   quantified invariants: item 7). `02_inc_cas` needs "value only
   increases" with the thread's local `v` below it (item 5). Known
   issue: in `43_NetBSD_sysmon_power_sliced` (the variant with its own
   lock emulation), DFCC's check that a loop step was unwound fails,
   beside the false alarms of its emulated mutex.

   Relational and disjunctive candidates (2026-11, after the above):
   the lock-invariant candidate `x != c` and the two-state candidate "x
   never becomes c" (each write keeps x or writes another value than c;
   a read without the mutex sees a value that the two-state candidates
   constrain), for the constants c of x, and the two-state candidates
   also for `_Bool` variables (`83c07a80ce`); and the program's
   conditions (branches, assertions, assumptions, assigned Boolean
   values) over the locations a mutex protects only, and their
   negations, as candidates of its invariant, at most 16 per mutex
   (`6ebe5c07df`). Proved: `39_rand_lock_p0_vs` ("seed never becomes
   0"), `46_monabsex2_vs` (`!l || s`, with "s never becomes 0"); their
   `-b` variants (expected false) still fail. The larger candidate sets
   made `pthread/queue` run out of memory in DFCC's inference of loop
   write sets, which inlined every callee into a copy of `main`
   (125000 instructions, 8 GB for the dominator analysis): functions
   that write only variables they name are now summarised by stubs
   while inlining (`418b0781aa`; 180 MB, 6 s; the contracts-dfcc suite
   passes). Result (same configuration as above): 15 correct-true, 25
   correct-false, 0 wrong, 34 false alarms, 2 timeouts (`reorder_2`,
   `reorder_5`, both expected false: 360 candidates and six Houdini
   rounds take 150 s on `reorder_5`).

   What the remaining false alarms need, by kind:
   - Knowledge of the other threads' progress after `pthread_join`
     (`stateful01-2`, `sync01`, `triangular-*`, `fib_safe-*`;
     `stack-1`, `stack_longer-2`, `stack_longest-2`, where the pushing
     thread's loop counter bounds the stack's top, and which need array
     invariants too): the
     final values follow from how many times each thread ran its
     critical sections, which lock invariants over the shared data
     alone cannot say. This needs ghost state of the threads' locations
     (Owicki-Gries auxiliary variables, such as "thread t did its
     increment"), inferred as candidates and assumed at the join: the
     same ghost state as item 5's.
   - Two-state invariants between variables (`03_incdec`: "value never
     decreases while `dec_flag` is 0"): two-state candidates guarded
     by another variable's value; item 5.
   - Protection that changes over time, item 3 (`bigshot_s`,
     `singleton_with-uninit-problems`: a thread initialises an object
     before `pthread_join`, others use it after; `25_stack*`,
     `26_stack_cas*`, `36`/`37_stack_*`: parts of arrays handed out by
     index).
   - Lock-free algorithms, item 5 (`02_inc_cas`, `04_incdec_cas`,
     `08_rand_cas`, `48_ticket_lock_low_contention_vs`, `butterfly`).
   - Arrays, item 7 (`queue_ok*`).
   Per-field protection (item 2's leftover) is done (`3ad695436e`): a
   struct whose fields different mutexes protect, or that holds its own
   mutex (`struct { pthread_mutex_t m; int n; }`), is protected per
   field, with a lock invariant, havoc function and candidates per
   field. No SV-COMP thread task needs it (no change in the results);
   real code does (item 6).
5. Lock-free algorithms, VCC-style (Cohen et al., TPHOLs 2009, CAV 2010):
   two-state invariants of shared objects checked at every atomic step,
   admissibility, and ghost state of the threads' locations (inferred as
   candidates); after 3 and 4, before or with 6.

   Progress (2026-11). The two-state candidates are VCC's two-state
   invariants of single objects, checked at every write (also through
   pointers now, `316bd35211`) and assumed by every havoc; a thread's
   knowledge is admissible when it is stable under these havocs (as
   "value > v" after its own swap under "value never decreases").
   Added:
   - Ghost progress state (`c6afa752e5`): for threads that main starts
     once, a counter of each constant increment that only such a
     thread runs (Owicki-Gries auxiliary variables); lock-invariant
     candidates x == c + k1*count1 + ...; only the counter's thread
     changes it; candidates of the counters' values at the thread's
     end, assumed by pthread_join. H1's loops in the thread may relate
     their variables to its counters.
   - Lock-invariant candidates of a mutex held at a loop's head as
     candidates of the loop's own (`4c792bf2e9`; waiting loops of
     condition variables), and H1's split of every candidate clause.
   - Guarded two-state candidates, "x never decreases while y is c"
     with "y never becomes c" (`a5529e3df3`).
   - Locks that the program implements itself (atomic functions
     assume(m == 0); m = 1 and the release; `a8b8ae2617`).
   - Single loads and stores of variables that atomic sections access
     are atomic sections of their own (`0d5b8b2d33`), and H1's
     candidates x != c (`5877951e1e`).
   - A soundness fix found on the way (`ec68b04d4d`): the inferred
     invariants were assumed at locks while main still ran alone (and
     had written the objects without the mutex): a contradiction made
     the rest of the program unreachable (vacuous results). They now
     hold from the first pthread_create on, and a lock neither havocs
     nor assumes while no other thread runs.

   Result (SV-COMP thread tasks, same configuration as item 4's): 21
   correct-true (15 before), 25 correct-false, 0 wrong, 28 false
   alarms, 2 timeouts. New proofs: `stateful01-2`, `sync01` (its
   consumer's wait loop never runs, which --houdini-vacuity reports),
   `02_inc_cas`, `03_incdec`, `04_incdec_cas`, `08_rand_cas`; none
   vacuous otherwise; unsafe variants made by hand (no decrement flag,
   other increments) fail. Not done: `triangular-*` and `fib_safe-*`
   (non-constant updates i = j + 1, i += j: the counters do not
   apply), `stack-1` and its variants (the progress counters and
   top <= count hold; the popped value needs an invariant of the
   array's elements, item 7), the ticket lock
   (`48_ticket_lock_low_contention_vs`: mutual exclusion from tickets
   needs ghost ownership of the lock) and `43_NetBSD_sysmon_power_sliced`
   (its emulated mutex, now recognised, is asserted held by its owner
   after the release by others: lock ownership as ghost state),
   `butterfly` (counting with atomic_int).

   Further progress (2026-11, later):
   - Ghost ownership of emulated locks (`3d493720ef`): for a lock
     variable that only its acquisition and release write, each
     release asserts that the thread holds it, the havocs keep it while
     the thread holds it, and loops that hold it get "v is locked".
     Proves `43_NetBSD_sysmon_power_sliced` (in 150 s, over the
     benchmark's 120 s). The ticket lock still needs ghost uniqueness
     of tickets.
   - Candidates from linear offsets x + a REL b (b - a), bounds c + k
     for the steps k of x, and x % k == init % k for a single step
     k > 1 (`d3015f1c22`).
   - Guards of any mutex, and guards that stay (`579e9d30ef`): "x never
     decreases once y is c" with "y only becomes c"; the havocs keep a
     guard while the thread holds its mutex
     (`__CPROVER_thread_modular_kept`, not at that mutex's own
     acquisition) or owns it as an emulated lock; loops get "y stays c"
     and "y stays not c". Two bugs found on the way, both fixed before
     the commit: refreshing a guard at the acquisition of its own mutex
     kept a stale value (03_incdec became vacuous: --houdini-vacuity
     reported it), and a guard that the thread owns as an emulated lock
     must not be refreshed.

   Result: 23 correct-true (21 before), 24 correct-false (25), 0
   wrong, 24 false alarms, 5 timeouts (`25_stack_longest-1/-2`,
   `43_NetBSD_sysmon_power_sliced` and the two before).

   Later still (2026-11, after item 6's (d)):
   - The benchmark script counted the failure of `reach_error`'s
     assertion against no-overflow and memory safety, which SV-COMP's
     properties do not: they now run with `--no-assertions`. That
     showed a soundness bug of CBMC's contracts (`1ac56d4446`):
     goto_convert marks the assertions it converts as the user's, and
     the instrumentation of loop and function contracts converts its
     checks so (a loop invariant's inductiveness, decreases clauses,
     requires and ensures clauses), which `--no-assertions` then
     dropped, while the loops and calls still assumed what they would
     have checked: a loop invariant that is not inductive verified
     successfully, and so did `queue`'s no-overflow (H1's invariants).
     The checks are no longer the user's. With both, the same build
     proves 28 unreach-call (as before), 21 no-overflow (15 counted
     before) and 21 memory safety (14) tasks, 0 wrong, in 5,585 s.
   - Assignments x = y + d (d > 0) of another shared location, by
     threads started once, count as progress too (`a16b5b9605`), with
     candidates "x <= m + d1*count1 + ..." for groups of locations that
     only such counted assignments, constant increments and copies
     x = y - d write (m their largest initial value). Proves the
     `triangular-*` tasks (i = j + 1 and j = i + 1 in two threads):
     unreach-call of the three `-1` variants, no-overflow of all six.
     31 unreach-call, 25 no-overflow, 20 memory safety proofs, 0 wrong,
     in 6,507 s: the triangular tasks take 30-70 s rather than 10-25 s
     (more candidates: H1's loops relate the new counters to their
     variables), and three tasks near the limit (`25_stack_longer-1/-2`,
     about 105 s either way) timed out at 120 s in this run.
   Not done: `fib_safe-*` (i += j: no linear bound), `butterfly`
   (success < 6 needs the order of the threads' writes), the ticket
   lock (mutual exclusion from unique tickets: a quantified invariant
   over the threads' tickets).
   - H1 relates a thread's progress counters to the variables that a
     loop assigns (`4597c785e2`): "count - i never grows (shrinks) from
     its value at the loop's entry", which bounds a counter that the
     iterations increment at most once each, under a condition. Proves
     the no-overflow of `queue`, `queue_longer` and `queue_longest`
     (amount == enqueues - dequeues, with the enqueues at most 20).
   - Counters that hand out parts of arrays (item 3) are recognised in
     atomic functions that give the index to the caller through a
     pointer (`996562fb75`; `*curr = next_alloc_idx, next_alloc_idx +=
     2`), under the atomic sections too: proves
     `37_stack_lock_p0_vs_concur` (all three properties).
   - A DFCC bug on the way (`e8d4bfb67e`): the check that a loop's (or
     a replaced contract's) assigns clause is included in the write
     set around it loops over the clause's targets, and --unwind, not
     the largest clause, bounded it: an unwinding assertion of DFCC's
     library failed at `--unwind 2` with 7 targets (and in
     `36_stack_cas_p0_vs_concur` at 6).
   SV-COMP's thread tasks then: 32 unreach-call, 31 no-overflow and 22
   memory safety proofs (28, 21 and 21 with the fixed harness before
   this list), 0 wrong, in 7,236 s; `26_stack_cas*` (still failing) take
   55-95 s rather than 20-30 s, as DFCC's inclusion checks now unwind as
   far as their clauses. Not done: `36_stack_cas_p0_vs_concur` (once
   Houdini drops candidates, DFCC's check that the CAS loop may write
   memory[newTop + 1] fails, although the loop's write set has that
   element: not understood yet), `26_stack_cas*` (an emulated lock
   through a pointer parameter is not recognised, and DFCC's write set
   checks fail). Tried since: an atomic function of at most two steps
   whose only pointer parameter it only dereferences gets a copy for each
   global variable whose address a call passes, which find_emulated_locks
   then recognises (the patch is kept apart, not committed). Then
   `26_stack_cas`'s only failure is that of `36`, DFCC's check of
   memory[newTop + 1] in the CAS loop, but all `26_stack_cas*` tasks time
   out at 120 s (failing in 50-100 s before; the bugs of the `-1` tasks
   are no longer found in time). In the failing trace, the loop's write
   set has the element when the loop is entered (the base case's write
   passes its check), its inclusion check passes, and then its havoc
   finds the element's entry not writable and the step's check fails,
   with no write of the set's entries in between that the trace shows:
   still not understood.
   Found since: symex propagated the entry's is_writable as `ptr#2 !=
   NULL ? 1 : 0`, a value merged from constants (`b2d7c8bb5d`), ptr
   being a parameter of the library function that inserted the entry.
   The inclusion check's branch for !is_writable took ptr == NULL as a
   fact about the (by then dead) ptr, after the merge ptr was NULL, and
   the havoc's read of is_writable simplified to 0 with ptr's new value
   set. Such values refer to their symbols' generations at the time they
   were stored: conditions on earlier generations are no longer applied
   (`ce4d3dc799`), and a propagated value is used only while the
   pointers in it are of their latest generation (`bc5a986a98`; it also
   proved `y = p != NULL; p = NULL; assert(y == 0)`). That proves
   `36_stack_cas_p0_vs_concur` (all three properties) and removes the
   failure from `26_stack_cas*`: 33 unreach-call, 32 no-overflow and 23
   memory safety proofs, 0 wrong, in 6,979 s. With the copies of the
   lock functions committed (`581429915c`), `26_stack_cas*` then took
   100-210 s: 5M variables, most from the array theory's constraints on
   the shadow memory of `memory` (its lock owners). The checks read the
   owner of the whole object at `(char *)p - __CPROVER_POINTER_OFFSET(p)`,
   whose offset `(size_t)i * 4 - (size_t)(int)(size_t)i * 4` the
   simplifier did not reduce to 0, so the byte extract lowered the
   641-element shadow to its 2,564 bytes, read at every index. The
   simplifier now removes casts through integer types of the other
   signedness (`c65bcd78dd`): 1M variables and 62 s for
   `26_stack_cas_longer-1` (23 s without MiniSat's simplifier).
   SV-COMP's thread tasks then (`e16c`): 37 unreach-call, 39 no-overflow
   and 30 memory safety proofs, 0 wrong, 26 bugs found, 14 timeouts, in
   6,080 s. All `26_stack_cas*` properties are right (65-114 s each), and
   the `25_stack_longest*` tasks, which timed out, take 22-27 s. Left
   among the tasks that hold: `fib_safe*`/`fib_unsafe*` (no-overflow),
   `fib_safe*` (unreach-call), `butterfly`, `48_ticket_lock`,
   `singleton*`, `twostage_3` (mutexes through global pointers; DFCC's
   checks in `__isoc99_vsscanf`), `bigshot_s` (strcpy of 8 bytes at
   `--unwind 6`: the harness's fixed bound), and timeouts
   (`queue_ok_longer`, `reorder_2`/`_5`, `43_NetBSD_sysmon_power_sliced`,
   `28_buggy_simple_loop1_vf`).
   Since: mutexes that global pointers point to (`b527c9165d`, for
   `twostage_3`), whose lock invariants the first pthread_create
   declares; DFCC passed the write set of a function with a variable
   number of arguments (sscanf) as one of the variable ones, so that its
   writes failed their checks (`8e5d75e059`); and Houdini's MiniSat
   simplifies on the first solve only (`ce385480e0`; on 49 tasks and
   properties 2,745 s before, 1,562 s, the same results, where
   --no-sat-preprocessor timed out on the queue tasks). Then (`e16e`): 37
   unreach-call, 42 no-overflow and 30 memory safety proofs, 0 wrong, 31
   bugs found, 4 timeouts, in 2,486 s. `twostage_3`'s no-overflow is
   proved; its memory safety (and `reorder_2`/`_5`'s) fails on CBMC's
   models, not on the threads: argv's strings are arbitrary pointers, and
   --memory-leak-check reports memory that a global still points to at
   the end. `28_buggy_simple_loop1_vf`'s overflow of `i + 1` looks real
   (with x > INT_MAX), though SV-COMP expects none.
6. Real C code with threads: the evaluation that reorders what is left.

   Done (2026-11): three thread pools, each with a harness of its own
   (main creates the pool, adds jobs that count under a mutex of their
   own, waits, and asserts the count), at `--unwind 3
   --no-unwinding-assertions --thread-modular-infer`, against whole-
   program BMC at `--unwind 4` (16 GB, as all runs; before: with
   `--loop-invariant-candidates`, which avoided the crash, 24 and 33
   failures for the first two, most of them accesses of the pool that
   the threads could not reach):

   | Program | Lines | Whole program | Modular, before | Modular, now |
   |---|---|---|---|---|
   | mbrossard/threadpool | 305 | out of memory (298 s) | Houdini crash | 337 s, 2.4 GB, 11 failures |
   | zstd `lib/common/pool.c` | 368 | out of memory (708 s) | Houdini crash | 597 s, 4.3 GB, 8 failures |
   | Pithikos/C-Thread-Pool | 571 | timeout (900 s) | Houdini crash | timeout (1,700 s, symex) |

   The failures that are left: in threadpool, one real bug
   (`threadpool_free` destroys a mutex that it holds: undefined by
   POSIX), the call of the task's function pointer (7 properties), the
   field `started`, which `threadpool_create` increments without the
   mutex while the workers run (2; the workers only touch it after the
   shutdown: a false alarm), and the overflow of the harness's counter
   (1); in zstd's pool, the call of the job's function pointer (7) and
   the counter (1). zstd's workers are race-free and its queue's
   accesses within bounds (up to the bound); so are threadpool's but for
   `started`. C-Thread-Pool's real races (C11's): main spins on
   `num_threads_alive` without the mutex, `thpool_wait` reads the
   queue's `len` under another mutex, and `threads_keepalive` is a
   plain flag.

   What it took (commits `9f286a8593`, `44b8a7c2cb`, `9b18c02cd1`,
   `baf6d8dbf4`, `b6e11e5672`): a Houdini crash on recursion
   unwinding assertions; models of `pthread_cond_destroy` and
   `pthread_detach`; accesses through pointers checked at their fields,
   and a soundness fix (a thread's reads of an object that main writes
   were unchecked if no thread wrote heap objects); the protection of
   the objects that threads reach through pointers (by struct type: the
   fields that a mutex field of the same object protects, read-only
   fields, and the objects that read-only pointers point to; published
   where a thread starts; candidates of their integer fields); ghost code
   without the program's checks (the pointer checks within the
   candidates made symex 70 times slower); and two flags that let symex
   leave out the runtime's cases of user invariants and of the atomic
   sections (7 times fewer steps on zstd's pool; SV-COMP's thread tasks:
   the same verdicts, 9% less time).

   What real code needs next, in this order:
   (a) Function pointers in protected arrays and lists: all three pools
       keep the jobs' functions there. After a havoc, the call through
       the pointer fails. This needs invariants of the array's elements
       (item 7): "each element in the queue holds a function that the
       program adds". Done for arrays (`b84b8b998f`): candidates of the
       elements' function-pointer fields between a head and a head plus
       a count, or a head and a tail (around a size), universal through
       an arbitrary element (a witness) that the havoc at Lock chooses
       and assumes them for and the release asserts them for; a thread's
       read assumes them at its index (if no thread writes the array).
       The queues needed candidates of their own too: tail == head +
       count around the size, a flag that keeps the comparison it is
       assigned (queueEmpty = (queueHead == queueTail)), and the
       protection of a field that main alone accesses under the mutex
       (the tail). Now threadpool has 4 failures (656 s, 4.0 GB): the
       real bug, `started` (2) and the counter; zstd's pool 1 (1,153 s,
       7.6 GB): the counter. SV-COMP's thread tasks: the same formulas;
       21 proved in this run, as 08_rand_cas and 25_stack_longer-2 took
       117 s and 104 s (the limit is 120 s; 92 s and 98 s before, solver
       variance). Lists (C-Thread-Pool) are (b).
   (b) Objects handed over through protected pointers (item 3's second
       form): C-Thread-Pool's jobs, libuv's work items (an intrusive
       queue under a global mutex), Redis's background jobs (lists).
       Havocking the protected pointers made them point anywhere, and
       symex then looked up the shadow memory of all objects (C-Thread-
       Pool's timeout). Done for singly linked lists (`b43ae3381e`,
       `829ada0fda`): a protected pointer field whose type points to a
       node type with one field of its own type (the link) is the root
       of a list, and the mutex owns the nodes that its roots reach.
       - At Lock, the roots point into a fresh universe of nodes (one for
         each root, at least 2), whose contents satisfy the nodes'
         candidates (a function-pointer field holds a function of the
         program, or NULL). Node i links to NULL, to a node j > i, or to
         its overflow segment: nodes that the thread does not see (owner
         126, which no access may touch: the heap's analogue of an
         unwinding assertion), of a ghost length, which end in NULL or a
         node j > i. Every list whose roots point to distinct nodes, each
         with one predecessor, has such a view.
       - Candidates of the shape, over ghost walks along the lists that
         the generated code computes before it evaluates them: a root is
         NULL iff a count is 0; a count is the length of a root's list
         (in the count's type: the segments are at most 2^(w-1) long
         together, w the count's width, so that a signed count may
         overflow but none wraps around to 0); a root is NULL or the last
         node; a root is on another's list. Without the length, "front is
         rear iff len <= 1" is not inductive: a pop cannot tell a list of
         two from one of three.
       - Handover in: a write of a pointer to an object of the thread
         into a root, or into the link of a node of the mutex, gives the
         object to the mutex (at most 2 in a critical section). At the
         release, each root's list must be a chain of the mutex's nodes;
         the reachable nodes satisfy the node candidates and become the
         mutex's of the past (126: other threads may change them), the
         others the thread's (at all their bytes). Publication marks the
         nodes that the roots reach 126 (at most 6).
       - A read without the mutex gives a root NULL or a node of the
         thread that no access may touch, rather than a universe.
       The C-Thread-Pool-style queue of `thread-modular-list1` is proved
       (with the length, "rear is on front's list", "rear is the last"
       and the jobs' functions; the queue holds at most 8 jobs, else the
       overflow of len is a failure: nothing bounds the pushes); in
       `thread-modular-list2`, main's write of a job that it pushed
       fails. Variants fail as they should: no unlink at the pull, a
       pushed job's link left uninitialised (not a chain), a write of
       front without the mutex, a job without a function.
       On the way: the runtime's object of a lock invariant is
       thread-local (`b72c9bf08a`; symex knew no object in the havoc and
       invariant functions), the accesses of protected fields call their
       object's havoc directly (`714c823260`; C-Thread-Pool, one worker,
       `--unwind 2`: 684,194 steps rather than 1,108,160), and shadow
       memory no longer compares the addresses of string constants with
       other objects' (`551f9a6dca`; a crash in the SAT conversion, with
       no smaller reproduction than C-Thread-Pool). With these, at
       `--unwind 3` with `--houdini-vacuity`, threadpool takes 266 s and
       2.4 GB (420 s and 3.3 GB before) and zstd's pool 509 s and 4.1 GB
       (868 s, 6.0 GB), with the same failures. SV-COMP's thread tasks:
       the same verdicts on unreach-call (23 proved), and in all 5,665 s
       (5,572 s before); twostage_3-2's memory safety took 140 s rather
       than 105 s (a time-out at 120 s) with as many steps and the same
       Houdini rounds: the formula differs only in the renaming of the
       now thread-local object variable.
       Not done:
       - C-Thread-Pool itself: symex ends (208 s, one worker, `--unwind
         2`), but the SAT conversion runs out of memory (27 GB). Two
         likely causes, not measured yet: shadow memory has the types of
         the objects that it shadows, so an owner written at all bytes
         of a node is a byte update of its pointer fields; and each read
         without the mutex runs a havoc function (`thpool_wait` reads
         the queue's `len` under another mutex, in a loop; the havocs of
         the three lock invariants are 300,000 of the 684,194 steps).
         Measured since (`0a8c1b40f6`): neither. The runtime's check of
         an access that the pass does not resolve statically found the
         lock invariant by the owner in shadow memory, an entry that
         symex does not know, and for a read without the mutex called
         its havoc through the table's function pointer: every havoc,
         each with the object of any entry, so that the heap havocs
         wrote every field of every object of the table (one write of
         thcount_lock's count became 710 writes, over the jobs, the
         thread array, the semaphores' mutexes byte by byte), and the
         pointers read from these objects pointed anywhere afterwards
         (60% of the 610 MB of the equation's text were the three heap
         havocs). Now such a read havocs the bytes it reads, and the
         heap havocs are out of reach of function pointers (the table
         has their kinds; a generated function calls them). 258,883
         steps, symex 75 s, an equation of 224 MB; the conversion fits
         (14-23 GB), and the Houdini rounds take more than 40 minutes
         with MiniSat (one run of a variant completed in 22 minutes, 14
         GB: the counters' overflows, `len - 1` and `len + 1` (the queue
         is unbounded), and `done == 1` fail, no access does). The same
         change: threadpool 278 s and 2.0 GB (413 s, 3.0 GB), zstd's
         pool 392 s and 3.8 GB (509 s, 4.1 GB), the same failures;
         SV-COMP's thread tasks the same verdicts. On the way: DFCC's
         inference of loop assigns, which inlines the callees that it
         cannot summarise, had to learn that the runtime's havoc of the
         bytes at the checked pointer is another thread's write (else it
         inlined the check at each call site in a loop: 9.4 GB rather
         than 0.9 GB on `43_NetBSD_sysmon_power_sliced`).
         CaDiCaL (`--sat-solver cadical`, CaDiCaL 3.0.0) rather than
         MiniSat: on C-Thread-Pool, it ran out of memory at 37 GB while
         it took the 48 million variables and 229 million clauses
         (MiniSat: 14-23 GB), which showed that Houdini took a solver's
         error for unsatisfiability (`cacf1ef1ab`). On SV-COMP's thread
         tasks near the time limit (600 s and 6 GB each): CaDiCaL is 2
         to 6 times faster on `04_incdec_cas` (10 s against 34-40 s),
         `08_rand_cas` (15 s, 70-94 s), `stack-1` (5 s, 21-25 s),
         `26_stack_cas` (17 s, 67-70 s), `43_NetBSD_sysmon_power_sliced`
         (90 s, 170 s) and `queue_ok_longer` (82-89 s, 116-244 s), 4 to 5
         times slower on `25_stack_longer-*` (362-542 s, 99-103 s), and
         runs out of the 6 GB on `25_stack_longest-*` (MiniSat proves
         `25_stack_longest-1`'s unreach-call and memory safety in 557-584
         s), `reorder_*` and `twostage_3*`. No solver is better on all;
         the memory is CaDiCaL's limit. MiniSat without its simplifier
         (`--no-sat-preprocessor`) on the same tasks (300 s): 31 proofs
         rather than 29, in 3,739 s rather than 4,968 s; the first solve
         of Houdini, with the simplifier's elimination, took most of the
         time (85 of 100 s on `25_stack_longer-2`): `triangular-longer-1`
         2 s rather than 61-76 s, `08_rand_cas` 11 s rather than 75-110 s,
         `43_NetBSD_sysmon_power_sliced` 40 s rather than 161 s,
         `25_stack_longest-*` proved in 134-194 s (time-outs before), but
         `queue_longer`'s three tasks time out (44-65 s with it), and
         threadpool's harness takes 941 s rather than 459 s (1.5 GB
         rather than 2.4 GB). Not a default either.
       - A read of a node without its mutex sees the node's old value
         (the runtime havocs the protected object, not the node). The
         havoc of the bytes read (the checks given the access's size,
         and the heap's havocs out of the runtime's table) was tried: 6%
         more steps on C-Thread-Pool, and no fewer havocs. (Steps were
         the wrong measure: see the item above, which does this for the
         runtime's check; the reads of protected fields that the pass
         resolves statically still havoc the object.)
       - One list of a node type at a time per thread (the universe is
         per node type); doubly linked and intrusive lists (libuv's
         queue, Redis's `list`) are not lists here.
   (c) Dispatch of the lock invariants at compile time: the runtime's
       table scan (8 entries, function pointers) is still most of the
       steps (`__CPROVER_thread_modular_check`); the pass knows the
       mutex at most locks and could call its havoc and invariant
       directly. Done for the acquisitions and releases of mutexes that
       the pass knows (`db78a032a4`; the table stays for the checks of
       accesses, joins, thread starts, atomic sections and emulated
       locks): threadpool 420 s and zstd's pool 868 s at `--unwind 3`
       with `--houdini-vacuity` (656 s and 1,153 s before without it),
       the same results. SV-COMP's thread tasks: the same verdicts (23
       proved); their total time grew from 1,577 s to 1,745 s, but with
       identical formulas (`--program-only` gives the same equation as
       before `b84b8b998f`): the SAT solver's times differ between
       builds.
   (d) Protection that changes with a phase: threadpool's `started`
       (written without the mutex before the shutdown, read after it).
       Done (`33443726df`): a protected field x that main writes
       without its mutex m while threads run (the threads access it
       under m) is main's until a flag f of the object that m protects
       is not 0, if
       the threads never write f and main, once threads run, assigns it
       only constants other than 0, while it holds m. The lock invariant
       of m gets "if f is not 0, m owns x" (over the owners in shadow
       memory), and its candidates that mention x hold while f is not 0.
       Main's write of f hands x over to m (if main owns it); publication
       gives x to m if f is not 0, else keeps it main's; the havoc of m's
       objects keeps x if the thread owns it (the invariant then has f be
       0: no other thread can have set it), else gives it to m with an
       arbitrary value if f is not 0, and to none of the thread's accesses
       (owner 126) if f is 0. In `thread-modular-phase1` (threadpool's
       pattern) all accesses are proved; main's write after the shutdown
       (`-phase2`) and a thread's read before it (`-phase3`) fail.
       Threadpool at `--unwind 3` with `--houdini-vacuity`: the write of
       started and the lock invariants where pthread_create starts a
       thread no longer fail (265 s and 2.6 GB; 111,170 steps). But that
       harness never reached threadpool_destroy: main's loop of 3 adds
       needs `--unwindset main.0:4` (without, "shutdown <= 0" is kept,
       and `--houdini-vacuity` reports the threads' exit unreachable).
       With it, before this change the
       write of started failed (322 s, 2.7 GB, 109,618 steps), and now
       does not (413 s on a loaded host, 3.0 GB, 125,029 steps: the
       shadow memory's in the havoc and invariant functions). What still
       fails: the real bug, `started - 1`'s overflow (no candidate bounds
       started below: "started >= 0" is not inductive for one thread's
       decrement, which needs the number of threads that have not yet
       counted down, as (f)), `done == added` and the overflow of done
       ((f)). SV-COMP's thread tasks: the same verdicts (twostage_3-2's
       memory safety is found to fail again, rather than timing out), in
       5,678 s.
       On the way (`6eb5aeee1c`): the accesses of an element of an array
       field of an object that a pointer points to (the pool's pthread_t
       array, which main reads at its joins) were checked as accesses of
       an object that --thread-modular does not track (failing whenever
       threads run); they are checked at the array's address now.
       Not done: a flag that goes back to 0 (no handover back to main:
       the field stays the mutex's), a phase of a global variable, more
       than one flag per field. Done since (`9bfbb3fe5d`):
       pthread_create's write of the thread's identity into its first
       argument is an access (a thread that wrote the same object raced
       with it unseen).
   (e) Arrays of mutexes indexed by a worker (Redis's `bio_mutex[i]`
       protects `bio_jobs[i]`).
   (f) The harnesses' functional assertions (all jobs ran) need ghost
       counts of the queue's operations; the counters' overflow is the
       same problem.
       Design (2026-11). The progress counters of item 5 count the
       increments of one thread that the program starts once; a pool's
       workers are started in a loop, and done's overflow in threadpool
       needs "done <= the jobs taken <= the jobs added <= 3", over
       counters of many threads and two mutexes. Ghost counts:
       - Totals: each counted site s (x = x + k, of a global x or of a
         protected field of a pool object, any thread) gets a total
         A_s, a ghost global incremented with x, and a contribution
         a_s, a thread-local ghost incremented with it: A_s is the sum
         of all threads' a_s. A pthread_create of start routine f
         counts too (A_f, incremented where it starts the thread; the
         new thread's a_f is 1). The totals are not program variables
         (no access checks, no candidates of add_candidates).
       - Views: a thread's value of a total is exact while it holds the
         total's mutex (that of x), or if only it runs s (main's adds).
         The views change with the mutex's objects (where the thread
         acquires the mutex, with the havoc of its objects, before its
         invariant is assumed; before a join), so that the lock
         invariants see the objects and the totals of one moment.
       - Snapshot: the facts below are assumed over a snapshot of the
         totals (after each acquisition, before each update, after a
         join), whose values are the views where these are exact, else
         arbitrary.
       - Thread invariants (Houdini candidates): "a_i >= a_j" (taken >=
         done, started >= exited), asserted after each update of a_i or
         a_j (only the thread changes them). If every thread keeps
         one, so does the sum of the other threads': A_i - A_j >= a_i -
         a_j, a fact (the sum rule).
       - Global invariants (Houdini candidates) over the totals: "A_i <=
         A_j" and "A_i <= c" (the constants of main's conditions),
         asserted (over the snapshot) after each update of a total that
         they mention, and facts. They hold at all times, not only
         while a mutex is free, and relate totals of different mutexes:
         done's thread, which holds done's mutex, knows the jobs taken
         (the pool's mutex) through them.
       - Lock invariants (Houdini candidates) relate x to its totals: "x
         == c + k1*A_1 + ...", as for item 5's counters; of a pool
         object's field, of one object (the tracked object, the first
         that pthread_create publishes, before threads run; only its
         updates count), so that the totals of several objects do not
         mix.
       Then threadpool: at done++, done == A_done (done_lock), A_take -
       A_done >= 1 (the sum rule: the thread has taken a job it has not
       done), A_take <= A_add (checked at the take: count == A_add -
       A_take > 0 under the pool's mutex), A_add <= 3 (main's: only main
       adds, its value is exact). Later: when main is alone (it joined
       all the threads it started, and threads start none), every other
       thread has ended: the threads' end invariants ("a_take == a_done"
       at the end) give the totals' (A_take == A_done); with "once a
       thread has exited, count == 0" (a conditional candidate over a
       total), done == added. zstd's pool needs its ring buffer's
       relation to the totals; C-Thread-Pool reads the queue's length
       under the other mutex (a race).
       Done, the totals, the sum rule and the global invariants: the
       totals of global locations, of the fields of pool objects (of the
       tracked object; a lock through a pointer that the pass does not
       know turns the ghost counts off, but a lock of a struct type's
       mutex field, which is a global variable's only if it has that
       type), and of the starts of threads. Their type is two bits wider
       than the counted locations (at least 66 bits): a narrower one
       bounded the totals by its range, which proved, wrongly, that a
       thread that counts jobs that it did not take, of which main
       starts unboundedly many, does not overflow done
       (`thread-modular-ghost-counts3`). The ghost counts are off where
       the loops get contracts (`--loop-invariant-candidates`): the
       contracts havoc the threads' contributions, which no loop
       candidate relates yet (a small pool went from 6 to 86 seconds,
       with no more proved; SV-COMP's thread tasks went from 2 to 120
       seconds on stateful01-2, and queue's tasks timed out). Threadpool
       at `--unwind 3 --unwindset main.0:4`: done++ no longer overflows
       (4 totals; 449 s on a loaded host, 2.3 GB); what fails is the
       real bug, `started - 1` (a field with a phase: main's writes
       without the mutex have no total, and the relation needs the
       starts' total), and `done == added` (the end rule, and "count ==
       0 once a thread has left": next). On the way (`161aa256d8`): the
       progress relations multiplied a decrement's counter by 2^w - 1.
       Done too, the end rule: end invariants "at its end, own(i) ==
       own(j)", asserted where a thread ends (where its start routine
       returns, and before pthread_exit); once main is alone (it joined
       as many threads as it started: the runtime's count, which the
       accesses of objects that no lock invariant protects rely on too)
       and only main starts threads, every other thread has ended, so
       total(i) - own(i) == total(j) - own(j), a fact. And conditional
       candidates of the tracked object's mutex: "once total(g) != 0, x
       == 0" and "once total(g) != 0, f != 0" for the totals g of the
       threads' updates (not main's), the counted fields x and the flags
       f (fields that the program assigns only constants, or choices of
       constants), and "while f is c, total(i) == 0" (c not 0). The
       threads' updates of a field with a phase count too (they hold the
       mutex; main's do not, and the field has no relation to its
       totals). Threadpool's `done == added` is proved (528 s and 2.4
       GB, against 282 s and 2.0 GB without the ghost counts, side by
       side on a loaded host; 434 s with fewer global candidates,
       `ae2bc6fca7`): at its end, a worker has done the jobs it took
       and decremented started once; so when main is alone, the jobs
       taken are the jobs done and every worker has decremented started,
       which a worker does only once the queue is empty for good ("once
       total(started -= 1) != 0, count == 0", with "while shutdown is 1
       (the immediate shutdown of threadpool_create's failure), total(
       count += 1) == 0"): the jobs added were all taken. What fails:
       the real bug and `started - 1`. Done since (`84f945714c`):
       main's updates of a field with a phase have a total of their own
       (never exact where a thread holds the mutex), related to the
       field while the phase's flag is not 0 ("while shutdown != 0,
       started == 0 + main's increments - the threads' decrements"), and
       the havoc of a total's view keeps the bounds that Houdini keeps
       (else main's count was any value in a worker's view, and the
       relation, modulo 32 bits, bounded nothing). A worker decrements
       started once, so `started - 1` no longer overflows: threadpool's
       only failure is its real bug (481 s, 2.4 GB). zstd's harness
       asserted nothing: zstd's debug.h makes assert nothing
       (DEBUGLEVEL 0); with
       `__CPROVER_assert` (harness zp2) and `--unwindset main.0:4` (as
       threadpool's, to reach POOL_joinJobs), "the jobs all ran" and
       done's overflow fail with and without the ghost counts: they need
       the ring buffer's relation to the totals (its enqueue is no
       counted step). The ghost counts cost there: zstd's pool takes
       3,205 s rather than 862 s (zp1, which asserts nothing: 2,800 s
       rather than 605 s, 1,919 s with fewer global candidates; CaDiCaL
       1,991 s).
       Done since (2026-11-25), and zp2 is proved: "the jobs all ran"
       and done's overflow hold (0 of 2,698 properties fail; 1,248 s,
       4.7 GB; without the ghost counts, side by side, 443 s and both
       fail). Four pieces, each needed (on a ring-buffer pool like
       zstd's, three jobs and two workers, without any one of the first
       three done == 3 fails):
       - The ring's indices count (`236c1ce7ff`): p->x = (p->x + 1) %
         p->n has a total if another field wraps around the same size
         under the same mutex. Such a total has no lock relation (x is
         no multiple of it); the lock invariants' candidates relate the
         indices: "t == h + (T - H) around n" and "0 <= T - H < n" (or
         <= n). With them, h == t means T == H, and h != t means T > H.
       - Equal totals as lock invariants (`1bb6c86cd1`): "total(i) ==
         total(j)" for the totals of a mutex whose sites are in the same
         functions (the head's advance and numThreadsBusy++), asserted
         at releases; the global candidates, asserted after each update,
         cannot say it.
       - Totals never decrease (`f8f0f661af`): the havoc of a view keeps
         it at least what it was, and a snapshot that is not exact is at
         least the view. Main sees numThreadsBusy's decrements under the
         pool's mutex, and needs them under done_lock.
       - Main keeps the pool fields that no thread writes
         (`0557d50395`): shutdown, which POOL_add checks before it
         queues; its havoc made main skip jobs.
       Also cheaper, for all Houdini runs (`bba19eefc3`): the candidates
       that fail in a model are dropped before the next solve, rather
       than at the end of a round that the next round repeats: threadpool
       takes 44 solves rather than 116, and 262 s rather than 414 s side
       by side, with the same result. Not taken: totals of the counted
       locations' width plus 2 (34 bits for ints) gave threadpool the
       same result about 30% faster, but the facts over the totals
       (total >= own, the sums, never decreasing) hold only if the
       totals do not wrap around, and a total grows with each update
       even where the field stays small (busy++ and busy--): 2^33
       updates are minutes of a busy pool, 2^65 are out of reach.
       Whether to count (the policy): threadpool and zp2 both need the
       ghost counts (threadpool without them: 185 s, 3 false failures;
       with them: 286 s, only its real bug), so they stay on wherever
       they apply; a run without them first, then with them on failure,
       would have cost both the sum of the two.
       SV-COMP's thread tasks after the merge of develop (with
       `fff808d2fc`, which summarises the thread-modular runtime in the
       inference of loop assigns again: without it, 46 of the 176 runs
       ran out of memory): 37 proofs of unreach-call, 30 of memory
       safety and 39 of no-overflow, 0 wrong, 31 bugs found, 4 timeouts,
       2,586 s. Lost were the no-overflow proofs of reorder_2, reorder_5
       and twostage_3: upstream's DFCC counts as loop locals only the
       variables declared in the loop (#9185: the others are not fresh
       in each iteration), so it checks the write of a thread's identity
       into `pthread_t setPool[iSet]` (a VLA of the input's size), the
       inferred object_whole(setPool) enters the loop's write set, and
       for a negative iSet the library's "CAR size is less than
       __CPROVER_max_malloc_size" failed. With `32f647ff17` (a whole
       object's range covers at most __CPROVER_max_malloc_size bytes,
       beyond which pointer offsets are negative), all 176 verdicts are
       those of before the merge: 37/30/42 proofs, 0 wrong, 31 bugs
       found, 4 timeouts, 2,444 s.
       Unbounded, with loop contracts (2026-11-26, `8f4a4b35a8` ..
       `3bbb40aeae`): the ghost counts are on in the SV-COMP mode
       (`--loop-invariant-candidates --unwinding-assertions`), and zp2
       is proved for all iterations of the workers' and main's loops
       (0 of 100,590 properties fail, 1,924 s, 6.9 GB, no vacuity; the
       results above unroll the workers' loops 3 times and are bounded).
       What it took, each step measured on the harnesses in that mode
       (threadpool / zp2 failures, from 101 / 80):
       - DFCC's loop assigns inference, more precise and still sound (its
         checks of all writes stay): writes through inlined callees'
         parameters as the caller's arguments (*mutex is p->m, not all
         of *p), through pointers of unknown aliases, summaries as whole
         objects, an assigned member makes an address non-constant
         (`8f4a4b35a8` .. `e4fdb2d537`); the runtime's havoc functions
         count field by field, its own state not (`b886449a96`): 51 /
         29. A version that skipped the runtime's writes altogether gave
         6 / 2, but was unsound (its havocs in later iterations went
         unchecked) and was replaced before it was used.
       - The heap's lock invariants as candidates of the loops that hold
         an object's mutex at their heads, the loops that wait
         (`eea6659e6c`): 15 / 6; main's acquisitions keep the fields that
         only main writes (`1dd7fc6520`); the havocs of joins and atomic
         sections, which the runtime does through its tables, on a path
         that never runs for the inference (`1b3e948cd3`); an index into
         an array widens to the array (`c297a5bbff`): 11 / 2.
       - Candidates of loops over the fields of objects behind pointers
         (`580a50e6b3`, `3341b79683`), the ghost counts with candidates
         of the loops that update totals (`f164013b0e`: totals and
         contributions never decrease, contributions grow alike and as
         the loops' integers, main's totals as its loops' integers; sums
         in types where they do not overflow, as the program's overflow
         checks see the invariants' evaluation), and the owners of the
         fields with phases at the heads of held loops (`1d68355be4`):
         2 / 0. Threadpool's failures are its real bug and `done ==
         added`, which the bounded mode proves.
       - A soundness bug of the loop mode, also before (`eae9ba70f4`):
         the runtime's count of the threads that a thread started and
         has not joined was DFCC's ghost state, which the loops'
         contracts do not havoc, so after a loop that starts two
         threads it was 1, and after one join main was alone while the
         other thread ran (an assertion that the other thread can break
         held). The count is now a target of the loops that start or
         join threads, with candidates (it grows or shrinks as the
         loops' integers), and the ghost counts' facts are assumed at
         the acquisitions where no other thread runs too. SV-COMP's
         thread tasks: the same 176 verdicts (no proof relied on it).
         zp2's proof did (2026-11-27): it fails from this commit on, see
         below.
       - What loops that join threads leave known (`3bbb40aeae`): the
         candidates of the lock invariants of the objects that the
         function's pointer parameters point to, at the heads of loops
         that do not hold their mutexes, and the ghost counts' facts at
         the heads of the loops that start or join threads, after their
         contracts' havocs (the end rule after the loop). Threadpool:
         only its real bug fails, `done == added` holds for all
         iterations (587 s, 2.9 GB, no vacuity). zp2 was not run to the
         end at this commit then (it timed out at 4,000 s on a loaded
         host).
       On the way, a bug of the candidates' labelling: an enclosing
       loop's contract copies an inner loop's instrumentation, and the
       candidates were checked in the first copy only, so the second's
       base case failed (`352c3fc68e`). SV-COMP's thread tasks: the same
       176 verdicts as before (37/30/42 proofs, 0 wrong, 31 bugs found,
       4 timeouts), 2,787 s rather than 2,346 s (on a loaded host).
       Houdini still keeps all candidates under `--property`, whose
       filter disables their assertions: not to be used to check
       soundness.
   Correction (2026-11-27): zp2 is not proved from `eae9ba70f4` on.
   Each run to the end (7,000 s limit, `--houdini-vacuity`, user times,
   up to six runs at a time; logs `~/bench/real/harness/zp2/out-*`):
   `f164013b0e` and `3341b79683` verify (2,949 s and 2,866 s, 176 and 167
   Houdini solves); `eae9ba70f4` (with the polarity hint below, 3,495 s),
   `3bbb40aeae` (5,783 s) and HEAD with two uncommitted restrictions of
   the candidates (`~/bench/patches/J4-*`, `K-*`: 5,188 s) fail alike:
   the queue's bounds (`queueTail < queueSize`, ...) are lost, so the
   accesses `ctx->queue[ctx->queueTail]` and the job's function pointer
   fail, and with them "the jobs that POOL_add queued all ran". The proof
   relied on the stale children count. With it fixed, Houdini dropped
   the lock invariant's `queueEmpty >= 0`, then the bounds. Why (a trace
   of the dropping solve, from a spike that prints the traces of chosen
   dropped candidates): the loop that starts the pool's threads counts
   them in a field, `ctx->threadCapacity`, and the candidates "the count
   of the children grows as" a loop integer covered locals and
   parameters only; so after the loop the count could be 0, main's
   acquisitions (`__CPROVER_lock_static`: no other thread) kept main's
   view, which its own loop's contract had havocked (`queueEmpty` was
   -2147483646), and the release in POOL_joinJobs failed the invariant.
   The loops' integers now include the integer fields that a loop
   assigns through pointers that it does not assign (`ba34ab1915`), and
   zp2 is proved again for all iterations (1,738 s user, 6.8 GB, no
   vacuity, 74 Houdini solves; with the DFCC fixes below too, the same
   817 of 1,316 candidates kept, 3,729 s, of which one solve took
   1,599 s: the solves' times vary that much between runs of formulas
   that differ in 0.04 % of their variables); threadpool fails only its
   real bug (411 s). The two restrictions (free clauses only at loops that join,
   pointee-field candidates only of pointers that the loop passes to
   calls) changed none of the failures and stay uncommitted (patches in
   `~/bench/patches`), as they are not needed. What the "slowdown" at HEAD was: more Houdini solves
   (280 at `3bbb40aeae` rather than 176), for the dropped candidates.
   Houdini's solver now prefers models that fail properties
   (`a0c7afd4fc`): each solve drops the candidates of every property its
   model fails, and MiniSat's default polarity gave models failing few.
   Same kept candidates and verdicts everywhere; zp2 (HEAD with the two
   restrictions) 276 to 116 Houdini solves and 96 to 31 vacuity solves,
   5,188 to 3,381 s; threadpool 112 to 68 solves, 503 to 474 s; 44
   regression tests 686 to 564 solves; SV-COMP's thread tasks the same
   176 verdicts, 2,955 to 2,890 s (`~/bench/e21a`, `e21b`).
   CI's validation (2026-11-27): `regression/cbmc-concurrency` and
   `regression/cbmc` run with `--validate-goto-model
   --validate-ssa-equation` in CI, and 38 resp. 13 of this work's tests
   failed there (the runs above used no validation flags). Five were the
   runtime's `__CPROVER_havoc_slice` sizes, read from shared memory, which
   symex renames in expressions only (`eb68cd6ac3`). The other 33 and 13
   all use `--loop-invariant-candidates`, hence DFCC, whose output does
   not validate upstream either (`regression/contracts-dfcc` runs without
   the flags; a plain `--dfcc main --enforce-contract foo` model fails):
   function symbols at call sites keep their types from before DFCC adds
   the write set parameter ("type inconsistency"), DFCC registers `free`
   and `malloc` as instrumented without bodies in the function map, a
   return value of the wrong type, and parameters whose module DFCC sets
   after inserting them into the symbol table (whose module map then
   misses them; `symbol_table_baset::validate` checks this only for the
   module that sorts last, as it compares `find_if`'s result with the
   map's end rather than the range's). Also contracts of functions that
   are only declared got empty goto functions whose parameters have no
   symbols. Fixed in `11f4ec4b0b` .. `d8741a381a` (the module map's check;
   symbols inserted with their modules; the map of instrumented
   functions only for functions the model still has; the havoc target of
   the hook's return type; the functions DFCC changes get their new types
   at calls and addresses, also in static initialisers, as an address of
   the old type was another object; no goto functions for contracts), and
   `regression/contracts-dfcc` now validates the models that `--dfcc`
   instrumented (`523f26f509`). All suites pass with CI's flags (cbmc,
   cbmc-concurrency with both profiles, contracts-dfcc with both
   profiles, contracts, goto-instrument, go; the two `array_struct_smt`
   tests of contracts-dfcc fail before and after, on
   `--cprover-smt2`). SV-COMP's thread tasks after these and
   `ba34ab1915` (`e22`): the same 176 verdicts, 2,627 s.
   Triage of SV-COMP's thread tasks (2026-11-27, `e20`: 32 false alarms
   and 4 timeouts on expected-true properties; per-property logs
   `~/bench/e20b/logs`, plain BMC in `e20b/sel-ua.txt` and
   `sel-bmc.txt`), by what fails:
   - Only the abstraction's own checks (a wrapper could report unknown):
     `bigshot_s` (2, the unwinding assertion of the library's `strcpy`:
     library loops get no candidates, and the string is 8 characters
     long at `--unwind 6`), `butterfly`'s no-overflow (the thread-modular
     checks of its `atomic_int` accesses), `48_ticket_lock_low_contention_vs`
     (3, a ticket lock is no lock the inference knows).
   - Interleavings that the lock invariants cannot express, in programs
     that plain BMC unwinds completely: `butterfly`'s unreach-call (a
     litmus test without loops) and `singleton_with-uninit-problems`'s
     unreach-call; plain BMC with `--unwinding-assertions` proves both.
   - Values that follow from the numbers of iterations: `fib_safe-*`
     (12) and `fib_unsafe-*`'s no-overflow (6). Plain BMC needs the loops
     unwound completely (`fib_safe-5` with `--unwind 13`: proved in 20 s).
   - Publication through creates and joins: in `singleton` and
     `singleton_with-uninit-problems` (memory safety) a thread that its
     creator joins writes `v`, and the threads created after the join use
     `*v`; the atomic sections are taken to protect `v` but not `*v`, and
     `v`'s validity is no candidate. The writes through the unknown `v`
     also reach the runtime's tables, so the runtime's own pointer checks
     fail too.
   - CBMC's models (plain BMC fails the same way): `reorder_2`,
     `reorder_5`, `twostage_3` (memory safety): argv's strings are
     arbitrary pointers (`vsscanf`'s `*s`), the VLA size check
     (`3c68ada99b`) reports the negative sizes that `sscanf` may return
     (undefined behaviour, but not in SV-COMP's memory safety), and
     `--memory-leak-check` reports memory that a global still points to
     at the end (`twostage_3`, `singleton`).
   - A wrong expected verdict: `28_buggy_simple_loop1_vf`'s no-overflow
     (`i + 1` overflows for x = UINT_MAX; the thread's loops alone under
     `gcc -fsanitize=signed-integer-overflow` report 2147483647 + 1,
     `~/bench/e20b/witness/loop1.c`).
   - Timeouts: `queue_ok_longer` (3; 400-element loops; plain BMC times
     out too) and `43_NetBSD_sysmon_power_sliced` (its first solve takes
     122 s; proved in 160 s).
   Confirming failures by plain bounded BMC (`--unwind 6`, no unwinding
   assertions: its failures are real) would turn 28 of the 32 false
   alarms into unknown (the 4 left are the models' and the wrong
   verdict), but confirms only 9 of the 31 bugs found (8 need deeper
   unwinding, 10 time out, 4 run out of memory).
   The models' part (2026-11-27): argv's first 8 members point to
   strings of arbitrary length (`3976c6e4f4`), and memory that a global
   pointer (or a pointer field of a global struct) still points to at
   the end of main is no leak (`3703b90d0b`; `--memory-cleanup-check`
   still reports it). `reorder_2`, `reorder_5` and `twostage_3` (memory
   safety) then fail only the VLA size check: `atoi` of argv may be
   negative, `int pool[n]` with n < 0 is undefined behaviour, which the
   check reports (`3c68ada99b`, kept under `--bounds-check`). SV-COMP's
   expected verdict (true) is then a benchmark bug, as is
   `28_buggy_simple_loop1_vf`'s, to be reported eventually. With these,
   the Houdini option check and the SMT2 fix below (`e24`): the same 176
   verdicts as `e22` (2,714 s).
   CI's other profiles of `regression/cbmc` (2026-11-27): the Houdini
   tests failed with `--paths lifo` (the single-path checker checks the
   candidates as plain assertions; loop-invariant-candidates12 ran for
   more than 50 minutes), with `--incremental-smt2-solver` (no pushed
   assumptions) and with every SMT2 solver: `check-sat-assuming`'s
   literals had no separators, so that two assumptions were one unknown
   name. Now cbmc rejects `--paths`, `--stop-on-fail`,
   `--graphml-witness`, `--localize-faults`, `--incremental-loop` and
   `--incremental-smt2-solver` with Houdini (`38e59a24b3`; the tests are
   tagged for the paths-lifo and new-smt-backend profiles), and the
   SMT2 back end separates the literals (`7418c5e2e4`): the Houdini
   tests pass with `--cprover-smt2`, `--z3` and `--cvc5`, keeping the
   same candidates (only the numbers of solves differ, as the SAT
   solver's decisions are MiniSat's). SV-COMP witnesses
   (`--graphml-witness`) with Houdini are not supported. Open:
   `arrays-uf-auto1` (from `5182a8a177`) does not finish in the z3
   profile, which CI's `make test-z3` job runs: cbmc's SMT2 conversion
   (`unflatten` of a 2,100-element char array under nested `with`s)
   runs for more than 20 minutes and 4 to 25 GB, also with upstream's
   `smt2_conv`; 64 s with `--cprover-smt2`.
   Publication (2026-11-27): main's writes before it starts its first
   thread are no interference (`89ee409608`: a forward analysis from
   main of the instructions that run before any pthread_create; the
   threads see the values main gave), so `singleton`'s v keeps its value
   in the threads; and the atomic sections protect the heap objects that
   such fixed global pointers point to when the threads access them
   through the pointers only in atomic sections (`75013cfea9`: a lock
   invariant of the atomic sections for the object, declared at the
   first pthread_create, whose havoc is havoc_object). `singleton` and
   `singleton_with-uninit-problems` (memory safety) are proved (`e25`:
   proofs 37/32/42, 31 bugs, 30 false alarms, 4 timeouts; the other 174
   verdicts as `e24`); zp2 and tp1 unchanged (817 of 1,316 kept, proved,
   3,732 s; tp1's real bug, 404 s). Not done: mutexes rather than the
   atomic sections for such objects (their acquisitions havoc directly,
   static dispatch; `thread-modular-atomic-pointee2`, KNOWNBUG), and
   `singleton_with-uninit-problems`'s unreach-call (v[0] is 'X' or 'Y'
   at the end: a candidate of the object would need "once written",
   as the object is uninitialised at the first pthread_create).
   The 30 false alarms left (`e25`): `fib_safe-*` (12) and
   `fib_unsafe-*`'s no-overflow (6), `48_ticket_lock_low_contention_vs`
   (3), the VLA sizes of `reorder_2`, `reorder_5`, `twostage_3` (3,
   SV-COMP's), `bigshot_s` (2), `butterfly` (2),
   `singleton_with-uninit-problems`'s unreach-call and
   `28_buggy_simple_loop1_vf` (SV-COMP's); the timeouts:
   `queue_ok_longer` (3) and `43_NetBSD_sysmon_power_sliced`.
   The SV-COMP harness (2026-11-29): SV-COMP's conventions
   (`sv-benchmarks/c/CONVENTIONS.md`, since after SV-COMP 2026) let
   `malloc`, `calloc` and `realloc` return NULL, which `run_sv.py` did
   not model; with `--malloc-may-fail --malloc-fail-null` for all
   properties (`e27-u6`) the 176 verdicts are those of `e25`, so no
   earlier result relied on allocations that cannot fail.
   Loops without contracts (`bigshot_s`'s `strcpy`: the C library's
   loops get no candidates, and the string takes 8 iterations), measured
   on SV-COMP's thread tasks with allocations that may fail:
   `--unwind 8` and `10` prove `bigshot_s` (unreach-call and memory
   safety; proofs 38/33/42, 28 false alarms, nothing else changes, the
   same time: 2,571 s at 10 alone); candidates for the library's loops
   (a spike, `~/bench/patches/library-loop-candidates-spike.patch`) prove
   only `bigshot_s`'s memory safety, as the loop's contract havocs the
   copied string, and crash on 12 tasks (`reorder_*`, `twostage_3`:
   symex's `havoc_rec` reports an unsupported expression); both
   together equal the candidates alone, as contracts replace the loops
   that the unwinding would unwind. The harness now unwinds 10 (`e27-u10`).
   `43_NetBSD_sysmon_power_sliced` (2026-11-29, 150 s against the 120 s
   limit): symex 24 s, conversion 6 s, and MiniSat's first solve 121 s
   (2.1 million variables, 6.4 million clauses; the pthread variant is
   42,723 steps against 455,395 and takes 4 s). Dispatching the emulated
   lock statically, as pthread mutexes are (a spike,
   `static-emulated-locks-spike.patch`), changes nothing (150.5 s). Not
   checking at run time the accesses that the atomic sections protect
   inside the function's own atomic sections (a spike,
   `atomic-static-checks-spike.patch`; such checks always pass) cuts
   symex to 17 s and the steps to 343,319, but not the solve (149 s).
   The cost is in the formula of the atomic sections, whose acquisitions
   and releases (the emulated lock's functions, and the implicit atomic
   sections of the program's 17 reads of `MTX`) go through the runtime's
   table; their static dispatch is the next thing to try.
   The ticket lock (2026-11-30; design and decisions in
   `thread-modular-ticket-locks.md`): the pass recognises a ticket lock
   (or takes one that `__CPROVER_ticket_lock(&t, &s)` declares) and
   refines it to a ghost emulated lock, whose side conditions that
   depend on values and paths are assertions (`a4ea138314`). With it
   (`e28`): `48_ticket_lock_low_contention_vs` is proved for all three
   properties (proofs 39/34/43, 31 bugs, 25 false alarms, 4 timeouts,
   2,639 s; the other 173 verdicts as `e27-u10`). Fixed on the way:
   the C11 atomics' builtins in a thread crashed the pass, as their
   instructions had no location (`bdca542630`). Not done: tickets taken
   with C11 or GCC atomics (pointers to the counters,
   `thread-modular-ticket-lock9`, KNOWNBUG) and wrapping 8 or 16-bit
   counters (`...10`). The lockset analysis then got summaries of the
   program's functions (`429344d905`): a call of a function that acquires
   a mutex or the ghost lock (a wrapper such as `void lock(void)`) holds
   it afterwards, and one that releases it does not. Before, such
   wrappers left the variables that they protect without a mutex, and
   their accesses failed (`thread-modular-lock-wrapper1`,
   `thread-modular-ticket-lock12`); a wait on a condition variable is no
   release (`...3`, `...4`). With the summaries (`e29`): the same 176
   verdicts as `e28`; zp2 proved (817 of 1,316 kept), tp1's real bug
   only. The 25 false alarms left (`e28`, `e29`): `fib_safe-*` (12) and
   `fib_unsafe-*`'s no-overflow (6), the VLA sizes of `reorder_2`,
   `reorder_5`, `twostage_3` (3, SV-COMP's), `butterfly` (2),
   `singleton_with-uninit-problems`'s unreach-call and
   `28_buggy_simple_loop1_vf` (SV-COMP's); the timeouts:
   `queue_ok_longer` (3) and `43_NetBSD_sysmon_power_sliced`.
   Still open, for later: `fib_safe-*`, `fib_unsafe-*` (values that
   follow from the numbers of iterations) and `butterfly` (interleavings
   that lock invariants cannot express); `singleton_with-uninit-problems`'s
   unreach-call; `queue_ok_longer`; `arrays-uf-auto1` in the z3 profile
   (someone else looks into it); the candidates' constants outside their
   type's range (`48_ticket_lock`'s "t >= 4294967296" is "t >= 0" for a
   32-bit `t`: harmless, as Houdini checks the expression, but its text
   is wrong); and the UNKNOWN statuses of some properties after Houdini.
   Items 4 and 5's leftovers (no-overflow bounds, ticket locks with C11
   atomics or wrapping counters, non-constant progress) come after
   these: SV-COMP's tasks need them, the real code did not.
   SV-COMP's no-data-race property (2026-12-02; design and numbers in
   `thread-modular-race-check.md`): the harness runs the 137 local tasks
   of `pthread` and `pthread-ext` with it (`SV_PROPS=no-data-race.prp`).
   The bounded `--data-race-check` finds 42 of the 61 races and proves 10
   of the 76 race-free tasks, with no wrong verdict (`e30-dr*`,
   `e31-dr*`; its false race on undivided arrays is fixed,
   `b9ed5d6b60`). The thread-modular mode's checks are no race check (39
   wrong proofs, `e32-tmnormal`), so `--data-race-check` with
   `--thread-modular(-infer)` selects race mode (`9eedd8a1c0`): every
   access of a shared location holds its mutex, without the normal
   mode's exemptions. With the read guards (P2, P4, `c6c67a3cd8`), atomic
   objects (P3, `2d3e214205`) and initialisation behind a gate (P1,
   `28b561a993`, with `669a50b4f4`), race mode proves 73 of the 76
   race-free tasks and none of the racy ones (`e38-race`); the normal
   mode keeps its 176 verdicts (`e39`).
   Left: two value-dependent tasks and `queue_ok_longer` (timeout). A
   failure in race mode means an unprotected access, not a race: the
   verdicts combine a race-mode proof (TRUE) with a race that the bounded
   check finds (FALSE); combining them in the harness is still to do.
7. Array invariants (quantified), designed anew: those of the elements
   of a protected array (a queue's jobs and their function pointers) are
   done (item 6's (a)). Done too (`db33dd9579`): the integer arrays that
   a global mutex protects, with candidates "every element of a <= c"
   (<, >=, >) for the constants of the values that the program writes
   into a (followed through locals and parameters) and its initial
   value. As for heap arrays, they hold at a thread-local witness that
   each havoc of the array chooses (and assumes them at) and each release
   asserts them at; pthread_create asserts them at an arbitrary index; a
   read under the mutex, directly or through a pointer to the array
   only, assumes them at the element, in the functions of threads that
   never write the array. stack-1 (pop's value is never UNDERFLOW needs
   "every element of arr <= 5"), stack_longer-2 and stack_longest-2 are
   proved, for all three properties: SV-COMP's thread tasks now have 26
   proofs of unreach-call (12 of memory safety, 13 of no-overflow), no
   wrong verdict, in 5,884 s (5,665 s before).
   Relational too (`0da3e4750b`): array fields of struct variables, and
   "every element of a == the element of b at its index" for two arrays
   of one type; one witness per mutex (chosen by its first havoc, in
   irep_idt's order, which is protected_by's and the runtime table's),
   loop clauses at the witness for loops in critical sections (whose
   loop contracts havoc the arrays), and reads through a pointer to the
   struct variable. queue_ok needed two more pieces: progress counters
   of increments through a pointer to one global (`4e63c02488`:
   queue.tail == the producer's count) and conditional candidates over
   flags (`a91c3d6ef2`: "while dequeue_flag is TRUE, queue.tail == 20").
   Then queue_ok and queue_ok_longest are proved for all three
   properties (queue_ok_longer times out): 28 proofs of unreach-call,
   14 of memory safety, 15 of no-overflow; 6,351 s (5,921 s without the
   queue_ok tasks, 5,884 s before). Also fixed (`aac54ca064`): a read
   without the mutex assumed the element candidates at a new witness,
   which for an array of one element is the element read.
   Not done: "every element below top" (a pop that writes the popped
   slot: candidates over a range [0, x) of a protected count x), and
   relations between elements at different indices (a ring buffer's
   head and tail).
   goto-synthesizer is a baseline to compare with and a source of tests,
   not a basis; H2's contracts checked by DFCC (several functions per
   run, or a run per function); H3.
8. Low priority: replaying the modular counterexample's interleaving;
   `--refine-scheduling`'s convergence; the abstract goroutine's
   environment (one step, no channels); `.gobra` files; Go through the
   C-level pass.

## C. Order

Tracks A and B are independent. In B, B1.0 and B1.1 come first; B2.0
and B2.1 can run alongside B1; stage 3 needs B1.6, B2.3 and B3.0.
