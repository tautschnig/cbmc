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

Profiles of the hard Go harnesses (see `~/bench/prof`, summarised in
`go-data-races.md`):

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
guard and read-from literals) is added. The source is public
(github.com/yinliangze/yogar-cbmc, on CBMC 5.x); check its licence
before reusing code rather than ideas.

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

**A1. EOG validator, offline (M).** After a SAT result, build the EOG
from the model (guards and chosen `rf` literals) and derive orders with
YOGAR's rules 1 to 3; report cycles. Run it on models of the current,
complete encoding (`regression/cbmc-concurrency`, Go oracle harnesses):
it must never find a cycle there. Decides: the validator is correct
and fast enough to run once per refinement.

**A2. Reachability without the scheduling constraint (L).** Behind an
option, encode only `rf` and value equalities; refine with kernel
reasons from A1. Properties: assertions only (no race, no deadlock
check). Compare on the SV-COMP `pthread*` directories against the
current encoding and against YOGAR's published refinement counts.
Decides: whether refinement counts stay small (YOGAR: mostly fewer than
80) for CBMC's encoding of threads.

**A3. Synchronisation in the EOG (M).** Map CBMC's atomic sections,
spawn and join, `_Atomic` objects and Go channel headers to EOG edges or
derivation rules. An atomic section is a block of events that no other
thread interleaves with: either one EOG node, or extra rules. Decides:
a semantics, with tests where each construct alone makes a model
spurious.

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

**A5. Deadlocks and final-state reads (M).** `__CPROVER_deadlocked`
and `__CPROVER_blocked_until` read values after all goroutines: the
last write of each object. Without `ws`, "last" is not encoded; a
final-state read becomes a read whose write must not be followed by
another, which refinement can check like `fr`. Decides: whether
deadlock-checked Go harnesses work under A2's abstraction.

**A6. Reusing kernel sources (M).** Store kernel sources (ISSTA 2025)
between runs. The open question, not answered by the paper, is event
identity across runs: (source location, spawn site, unwinding iteration
of each enclosing loop) is a candidate. Two uses: successive versions of
a program, and harnesses that share code (all Go tests share the models
of `sync` and of channels). A reused clause is sound only if all its
events exist with the same identity; check this, do not assume it.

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

**B1.1 A contract by hand (S).** One Go function with integer
parameters and one result; add the contract symbol the C front-end
would produce (built by the front-end from marker calls such as
`cprover.Requires(cond)` and `cprover.Ensures(cond)`); run
`--enforce-contract` on it and `--replace-call-with-contract` in a
caller. Questions: Go's results (several results, named results,
results set by deferred functions), panics (a panic inside a function
with a contract violates it, as in Gobra), and DFCC's C library
symbols in a Go model.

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

**B1.4 Loop contracts (S).** Invariants, assigns and decreases on Go
loops (`for`, `range`, range-over-func), against DFCC's loop normal
form check.

**B1.5 Methods and interfaces (M).** Contracts on methods; for an
interface method, a contract on the interface and a check that each
implementation satisfies it (behavioural subtyping), used at
dynamically dispatched calls.

**B1.6 The concurrency boundary (S).** DFCC's write sets are passed
along calls; writes of goroutines that a function starts are not in
them. Until stage 3, reject contracts on functions that (transitively)
start goroutines or use channels, `sync` or `sync/atomic`, and do not
replace calls to such functions. Test that each case is rejected.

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

**B2.4 Pure functions and ghost code (M).** `pure` functions: Go
functions checked to have no side effects. Ghost variables, statements
and parameters: executed by CBMC; the Go compiler never sees them, as
they are comments. Ghost types: `seq` and `set` as arrays with a length;
`mset` and `dict` later or never.

**B2.5 Interface specifications (M).** Gobra's interface contracts and
implementation proofs on top of B1.5; `pred` members of interfaces are
stage 4 material.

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

**B3.2 Channel invariants (M).** Send asserts the invariant of the
value and gives up the permissions to what it points to; receive
assumes and takes them. Buffered and unbuffered channels, `close`,
`select`.

**B3.3 `sync.WaitGroup` and `sync/atomic` (M).** Atomic variables with
two-state invariants (VCC): each atomic update must preserve the
invariant, and every goroutine may assume it after havocking the
variable.

**B3.4 Goroutines (M).** `go f(x)` asserts `f`'s precondition and gives
up its permissions; the goroutine body is checked against `f`'s
contract; permissions come back through a channel, a `WaitGroup`, or
never.

**B3.5 Ownership in GOTO (L).** Without separation logic, the
permissions of B3.1 to B3.4 need a run-time representation: ghost
ownership state per object (CBMC's shadow memory, `src/goto-symex/
shadow_memory.*`, can hold it), asserted at each access. Decides: the
permission model (exclusive, shared read, protected by a lock or
transferred by a channel) and its cost.

**B3.6 Mixing (M).** A program in which some goroutines are verified
by contracts and the rest by whole-program BMC with the memory model.

### B.5 Stage 4: what remains of Gobra

With B2.2's corpus, list what is still rejected and why. Expected:
recursive predicates with `fold`/`unfold` and `unfolding` (proof
guidance for a deductive verifier; BMC can use a predicate as a
bounded check, but cannot assume one in a precondition without
generating the heaps that satisfy it), magic wands, quantified
permissions over slices (possibly as ranges of assigns), `outline`
blocks, closure specifications, termination measures beyond
`decreases`. For each: support, approximate soundly, or reject.

## C. Order

Tracks A and B are independent. In B, B1.0 and B1.1 come first; B2.0
and B2.1 can run alongside B1; stage 3 needs B1.6, B2.3 and B3.0.
