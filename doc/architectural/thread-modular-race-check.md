# Data-race freedom in thread-modular verification: design

Status: decided (2026-12-01, section 9). Implemented: race mode
(`9eedd8a1c0`), P3 (`2d3e214205`), P2 and P4 (`c6c67a3cd8`): 62 of the 76
local race-free tasks proved, none of the 61 racy ones (`~/bench/e36-race`);
P1 (the gates of section 7, `28b561a993`, with `669a50b4f4`): 73 of the
76, none of the 61 racy ones (`~/bench/e38-race`); P5 (write-once flags,
section 13): 74 (`~/bench/e42-p5`). Option B's static analysis: the
opt-in pre-pass `--static-race-check` (section 12,
`static-race-prepass.md`): with race mode 75 of 76 in about half the
time (`~/bench/e44-tip`).
Related: `go-data-races.md` (section 16, the bounded check
`--data-race-check`), `thread-modular-ticket-locks.md`,
`go-verification-roadmap.md` (item 6).

## 1. Problem

SV-COMP's property `no-data-race` (rules page, 2026): "If there exist two
or more concurrent accesses to the same memory location and at least one
is a write access, then all accesses must be atomic." Atomic are
`__VERIFIER_atomic_*` functions, `__VERIFIER_atomic_begin/end` sections
(deprecated in the rules, but used by the tasks), C11 `_Atomic` objects and
the GCC `__atomic` builtins.

CBMC's memory model checks this property for bounded executions
(`--data-race-check`). On the 137 local `pthread` and `pthread-ext` tasks
with the property (76 expected race-free, 61 racy; `--unwind` 2, 4 and 10,
120 s, 6 GiB; `~/bench/e30-dr*`, `e31-dr*`), the best of the three bounds
finds 42 of the 61 races and proves 10 of the 76 race-free tasks, with no
wrong verdict (after `b9ed5d6b60`, which removed 8 false races on arrays
that field sensitivity does not divide). Of the 66 race-free tasks it
leaves undecided, 37 create threads in a loop (`while(nondet)
pthread_create(...)`, or a loop whose bound the unwinding does not reach),
which no bound unwinds completely, and 35 have a modular unreach-call
proof (`e28`), so the thread-modular mode reaches their state spaces.

## 2. What the thread-modular checks establish

The pass infers, for each shared object (a global variable, a field, or an
object that threads reach through pointers), what protects it: a mutex
(pthread, an emulated `__VERIFIER_atomic_acquire` lock, the ghost lock of
a ticket lock), the atomic sections (as one mutex), ownership by the
thread that allocated the object, or nothing (read-only while threads
run). Every shared access gets a check (`__CPROVER_thread_modular_check`
and its variants in `src/ansi-c/library/thread_modular.c`), which passes
if, while other threads may run, the thread holds the protecting mutex,
owns the object, or reads an object that is read-only. Before the first
`pthread_create` and once all children are joined, every check passes.

For properties of values (unreach-call, memory safety, overflow) the mode
deliberately accepts accesses that are races:

1. A read without the protecting mutex passes and sees an arbitrary value
   (a "racy read", the havoc of the object's lock invariant).
2. The pass makes single plain accesses of variables that the atomic
   sections protect atomic (`add_implicit_atomic_sections`), and a
   ticket lock's plain release `s++` an atomic section
   (`find_ticket_locks`).
3. A thread's reads of a global that only main writes while threads run
   are not checked (main's writes are).

These are sound for values: they over-approximate what a read may see.
They are not sound for races. Measured (`~/bench/e32-tmnormal`, the
current mode on the no-data-race tasks): 73 successful runs, 39 of them on
racy tasks, that is 39 wrong race-freedom proofs.

## 3. Race mode, and why it is sound

Race mode removes the three exemptions: a read without the protecting
mutex fails its check, the pass adds no atomic sections of its own, and
the threads' reads of globals that main writes while threads run are
checked. Accesses that the pass generates (the candidates' evaluations, the
runtime's own reads) are no program accesses and are not checked.

The argument is that of concurrent separation logic (Brookes, TCS 2007,
Theorem 28) and of the type systems for race freedom (Abadi, Flanagan,
Freund, TOPLAS 2006, Lemmas 15-17 and Theorem 18). An invariant of every
reachable state: each shared location's protection tag (the shadow field
`lock-owner`) is one of: a thread (owned), a mutex, read-only, or none;
the threads' held locksets are disjoint (mutual exclusion); a check passes
only for the owner, a holder of the mutex, or a read of a read-only
location. Two concurrent accesses of a location, one a write, would then
both pass their checks under one tag: two owners, two holders, or a write
of a read-only location, each a contradiction. Accesses inside atomic
sections are atomic; an access outside them of a location that the atomic
sections protect fails (it does not hold their mutex), which is the race
between an atomic and a plain access.

What the argument trusts, and how it is discharged:

- Mutual exclusion of the locks: pthread mutexes by the C library's model;
  emulated locks by their recognition (only the lock functions write the
  lock variable, atomically) and the check that only the holder releases
  (`lock-ownership`); the ghost lock of a ticket lock by the lemma of
  `thread-modular-ticket-locks.md` (section 5.2) and its assertions.
- Happens-before by creation and join: `find_before_threads` (main before
  its first thread), the children count (after all joins), and creations
  that the creator joins right away (`sequentialise_create_join`).
- The consistency of the protection tags between the threads' separate
  runs, which the mode's soundness for values needs as well.
- Every access is seen: accesses through pointers to objects that the pass
  does not track fail (`__CPROVER_thread_modular_untracked`); a call of a
  function without a body fails ("undefined function should be
  unreachable", probe `bodiless-pointer`); a call of a C library function
  (whose body is linked after the pass) writes the objects that its
  pointer arguments may point to.

A failed check is no race witness (the protection may be too coarse), so
race mode proves race freedom but does not find races: as in Goblint
("unknown") and RacerF ("may" races).

## 4. Prior work

PDFs and a survey (`SURVEY.md`) are in `~/bench/papers/race-mode/` (not in
the repository); the ASE 2016 Goblint paper (Vojdani et al.) could not be
fetched.

- Lockset disciplines: Eraser (TOCS 1997, dynamic), Locksmith (PLDI 2006,
  TOPLAS 2011), RELAY (FSE 2007), RacerD (OOPSLA 2018), Kahlon et al. (CAV
  2007). RacerD documents the race that ownership without publication
  misses (an object written after it was published); Eraser's
  Exclusive-to-Shared transition and Locksmith's uniqueness analysis
  address the same.
- Goblint's digests (Schwarz, Erhard, arXiv 2511.11055): on 794 race-free
  SV-COMP tasks, 15 need no digest (only atomic accesses), locksets alone
  prove 128, locksets with the single-threaded flag 492, with thread ids
  535, with joins 681, and all digests 712, without a wrong verdict on the
  235 racy ones (their Fig. 8). Creation and join ordering matter as much
  as locks.
- Concurrent separation logic (O'Hearn, Brookes, TCS 2007): race freedom
  as a corollary of resource invariants and ownership; ownership moves into
  a lock's invariant when an object is published under the lock.
- Thread-modular shape analysis for unboundedly many threads (Gotsman et
  al., PLDI 2007) and Miné's AstréeA (LMCS 2012).
- Bounded tools (Deagle, Dartagnan, Ultimate GemCutter) decide race-free
  tasks only with complete unwinding or a thread bound, as CBMC's
  `--data-race-check`.

## 5. Options

- A. Race mode of the thread-modular checks (section 3). Spike S1.
- B. A static lockset and may-happen-in-parallel analysis on GOTO programs
  (Goblint-like digests: locksets, thread ids, joins): a separate
  analysis, imprecise with pointers, but cheap; it would answer
  "race-free" where its digests suffice and leave the rest to A or C.
  Prototyped as spike B (section 12).
- C. The bounded check alone (measured: section 1).
- A and C together: a race-mode proof is a TRUE verdict, a race that the
  bounded check finds is a FALSE verdict (with a trace), and the rest is
  UNKNOWN. A failure in race mode is not a FALSE verdict.

## 6. Spike S1 (2026-12-01)

The spike (`~/bench/e32-tmrace/spike.patch`, environment variable
`CBMC_TM_RACE`, on `a25dc5602a`) changes `thread_modular.cpp` and the
runtime as in section 3: the runtime checks fail a read without the mutex;
no implicit atomic sections; no atomic section around a ticket lock's
release; threads' reads of globals in `other_writes` are checked;
assertions of class `candidate` are no accesses. Runs:
`--thread-modular-infer --loop-invariant-candidates --unwinding-assertions
--unwind 10 --no-standard-checks --no-assertions`, 120 s, 6 GiB, 3 jobs.

| Expected | Race mode (S1) | Bounded, best of `--unwind` 2 and 10 | Both |
|---|---|---|---|
| race-free (76) | 58 proved, 17 failed, 1 timeout | 10 proved (1 not by S1: `butterfly`) | 59 proved |
| racy (61) | 0 proved (60 failed, 1 DFCC error) | 40 races found | 40 found |

No wrong verdict. Race mode took 830 s for the 137 tasks (the bounded
check at `--unwind 10` 7,388 s). `48_ticket_lock_low_contention_vs` is
proved race-free; its variant `-b`, whose wait and release of `s` are not
atomic (expected racy), fails the checks of `s`. The DFCC error
(`41_FreeBSD_abd_kbd_sliced`, racy) is "Found loop body instruction with
incoming edge from outside the loop": a `goto ERROR` into a loop.

The 17 race-free tasks that S1 does not prove, by cause:

| Cause | Tasks | What would prove them |
|---|---|---|
| A variable that one thread initialises under a lock behind a state flag (`lock(L); if(state == 0) { init; state = 1; } unlock(L)`), used under other locks afterwards | 11: `25_stack*` (5), `26_stack_cas*` (5), `08_rand_cas` | a phase per variable (P1) |
| Reads hold another lock than the one inferred, while every write holds both | 2: `01b_inc`, `39_rand_lock_p0_vs` | the intersection of the writes' locksets (P2) |
| C11 `atomic_int` accesses only | 1: `butterfly` | atomic objects (P3) |
| Plain reads of an emulated lock's variable by its holder | 1: `43_NetBSD_sysmon_power_sliced` | holder reads (P4) |
| Race-free because the protected write happens once (the first thread's) | 2: `09_fmaxsym-zero`, `11_fmaxsymopt-zero` | value-dependent; not planned |
| Timeout | 1: `queue_ok_longer` | |

Soundness probes (`~/bench/race-mode/probes`, all racy except
`flag-handoff`): an emulated lock that another thread frees, `memcpy`
into a shared array, a function without a body that writes through a
pointer, a read after joining one of two threads, atomic and plain
accesses of one variable, a thread created in a loop, and an object
written after its publication. Race mode fails each of them (no missed
race); `flag-handoff` (data ordered by an atomic flag) is a false alarm,
as for every lockset discipline. `_Atomic` objects' accesses fail their
checks too (to be handled by P3).

Three bugs of the modular mode turned up and are fixed: a thread's
function that main also calls made its variables "private"
(`f6d21e3e76`, a wrong proof of an assertion); shadow memory failed an
invariant when no object had shadow memory yet (`8c9f91dd95`, also
upstream); and a call of a library function counted as a write only of
the objects whose addresses it got (`memset(&g, ...)`), not of what a
pointer argument points to (`memset(p, ...)` with `p = g`): the write was
no access, and an assertion that another thread's `memset` refutes was
proved (`d2e798b6d0`, `thread-modular-library-pointer1`). With the
three fixes, SV-COMP's 176 thread task-properties keep their verdicts
(`e33`), zp2 stays proved and tp1 fails only its real bug.

## 7. Precision improvements, by tasks gained

- P1 (11 tasks). Phases of global variables: the writes of a variable
  that a thread makes while it holds L and has read `state == 0`, before it
  writes `state = 1`, where `state` is protected by L, written only there
  and only from 0 to 1, and every other access of the variable in the
  threads comes after a critical section of L that read `state != 0` (or
  after the thread's own initialisation), are ordered before all other
  accesses. The heap analysis has phases for fields (`find_phases`); this
  is the same for globals (implemented as gates: "P1 in detail" below).
- P2 (2 tasks). Each location has the intersection W of the locksets of
  its writes; a write must hold all of W (it holds the inferred lock now)
  and a read one lock of W. Pairs of a write and a read then share a lock,
  and pairs of writes share all of W.
- P3 (1 local task; Goblint: 15 of its 794 need nothing else). Accesses of
  objects of `_Atomic` type are atomic: no check, and a read sees an
  arbitrary value (the object is protected by nothing, so its value must
  be havocked for the analysis of the rest to stay sound).
- P4 (1 task). A read of an emulated lock's variable by a thread that
  holds the lock races with no write: the lock functions write it only
  when it is free (acquire) or by the holder (release).

Implemented (2026-12-02): P3 for global variables, then for every
access through an lvalue of an atomic type (a field, an element, through
a pointer: the type of the lvalue as the program writes it, see
`accesst::atomic`), which also closed a hole of the first version: it
took every access of an `_Atomic` variable for an atomic one, also a
plain write through an `int *` (`thread-modular-race-atomic-alias1`, a
race that race mode proved race-free); P2 and P4 as one
mechanism, the read guards of a location: locks whose holding orders a
read with every write (for P2 the other locks of the writes' lockset,
each write asserting that it holds them; for P4 the emulated lock, for
its own variable). Measured (`e36-race`): 62 proofs, +4 (`01b_inc`,
`39_rand_lock_p0_vs`, `43_NetBSD_sysmon_power_sliced`, `butterfly`); the
mode without `--data-race-check` keeps SV-COMP's 176 verdicts (`e37`).
P1 combines with P2: in `25_stack`, without the initialising write the
other writes of `top` hold `m` and the atomic sections, so `m` protects
it and the reads in atomic sections are guarded.

P1 in detail (race mode). A gate is a global flag F that a lock L
protects: L is F's mutex, whose acquisitions give F arbitrary values (an
emulated lock only if only its operations write it). F has a constant
initial value c0, and all writes of F are assignments `F = e`, with
constants other than c0 once threads may run, so that F is never c0 again
once a thread changed it. Each thread has two ghost flags of the gate. It
is `initialising` after it read F == c0 while holding L, until it writes
F; it must write F before it releases L (asserted at every release that
may release L: emulated and atomic-section releases by name, a pthread
mutex by key or, through pointers, by comparing addresses at run time).
So while threads run, a single critical section of L reads c0, and it
writes F. A thread has `passed` the gate once its view of F is not c0
(after a read of F, or recomputed after a write of F, also by main before
the threads start); its accesses then come after that critical section.
Every access of a variable X of the gate is allowed if no other thread
runs, or if the thread is initialising and holds L, or if it passed the
gate and its own check (X's lock, guards) allows it. These conditions
alone make the accesses of X race-free, whatever the static analysis
found. The static analysis finds the gates' variables (the global
variables that the phase's code writes: after a branch on F == c0, while
L is held, until a write of F, and the functions that only the phase
calls) and leaves the phase's accesses of them out of their locksets; a
wrong mark gives a false alarm, not a missed race. A variable of two
gates, a flag or a lock is no gate variable, and with lock invariants of
the program's own there are no gates. The initialiser's view of X is
exact (no other thread wrote X since the threads started), and the lock
invariants get no candidates that mention X, whose phase writes are under
no lock whose invariant would be checked there. Known limits (KNOWNBUG
tests): the branch must test F itself, not a copy
(`thread-modular-race-phase7`), and a thread that releases L before it
writes F fails the release assertion even where no race follows
(`thread-modular-race-phase5`).

Measured (`e38-race`, 2026-12-02): 73 proofs, +11 (`25_stack*` and
`26_stack_cas*`, 5 each, and `08_rand_cas`), none of the racy tasks.
`26_stack_cas`'s lock functions take the lock's address: their copies
(`specialise_pointer_locks`) replace all calls, and the originals, which
then cannot run, no longer count as writers of the locks (the dead
functions of `find_owned_locks`), so the gate's emulated lock is owned.
Left: `09_fmaxsym-zero` and `11_fmaxsymopt-zero` (value-dependent, not
planned) and `queue_ok_longer` (timeout).

## 8. Interface options

- I1. `--data-race-check` with `--thread-modular(-infer)` selects race
  mode: one option for the property, checked by the mode in use. The
  memory model's bounded check is not combined with the modular encoding.
- I2. A separate option (`--thread-modular-race-check`), leaving
  `--data-race-check` the bounded check only.

In both, race-mode failures could keep the class `thread-modular` or get
the class `data-race` with a text that says the access is unprotected
(not that a race exists). Other properties in the same run are checked
with the exemptions removed, which can only add failures (the exemptions
over-approximated values that race mode now rejects).

What stays unchanged: the mode without the option, for all other
properties, keeps its exemptions.

## 9. Decisions (2026-12-01)

1. Race mode (option A) is implemented; for SV-COMP verdicts it is
   combined with the bounded check (a race-mode proof is TRUE, a race that
   the bounded check finds is FALSE, the rest UNKNOWN).
2. Interface I1: `--data-race-check` with `--thread-modular(-infer)`
   selects race mode (the memory model's bounded check is then off); the
   access checks get the property class `data-race`, with a text that says
   the access is unprotected (not that a race was found).
3. All of P1 to P4, in an order of our choosing, in parallel where
   feasible.
4. Option B (a static lockset and may-happen-in-parallel analysis) gets a
   spike, run in parallel in a worktree of its own.
5. Throughout: prefer architectural changes that remove a group of point
   fixes or make a class of bugs impossible (the user's request). The
   first is the marking of the pass's own instructions (section 11); then
   the read guards, one mechanism for P2 and P4 (section 7); the gates'
   runtime conditions (P1), which leave the static phase analysis only
   precision to decide, not soundness; and the functions that cannot run
   (`find_owned_locks`), one place for the imprecision of dead code rather
   than an exemption per generated function.

## 10. Tests

The probes of section 6 as regression tests (the racy ones: race mode
fails, and the bounded check finds the race; `flag-handoff` as a test of a
known false alarm), a test per exemption that race mode removes (each a
racy program that the current mode proves and race mode does not), the
ticket lock's two variants, and per improvement P1 to P4 a race-free test
and a racy variant of it. Done: `regression/cbmc-concurrency`'s
`thread-modular-race-*` (P1: `-phase1` to `-phase7`).

## 11. Ghost instructions (architecture)

The spike skipped the assertions of property class `candidate`: one kind
of the pass's own instructions. Others read shared variables too (the
ticket lock's side conditions, the progress counters' and ghost counts'
updates), and each new kind would need its own exception. Instead, every
instruction that the pass generates for its own reasoning is marked ghost
(a flag on its source location, set where it is created), and race mode
checks only unmarked instructions. The default is sound: an unmarked
ghost instruction is checked like the program's (at worst a false
alarm), and a program access is never skipped unless an instruction that
contains it is marked by mistake. The pass's transformations that move a
program access into a new instruction (the implicit atomic sections'
condition reads) are off in race mode.

## 12. Spike B: a static analysis (2026-12-02)

Option B, prototyped in a worktree of its own (`~/cbmc-go-staticrace`,
local tag `exp/static-race-spike`, base `60f738a0bd`; results and patch in
`~/bench/e35-static/README`), not for merging: a flow-insensitive,
field-insensitive points-to analysis with escape analysis, and Goblint's
digests of locksets (pthread mutexes, spin locks, read-write locks,
atomic sections, emulated locks), unique thread ids (creation histories),
thread creation (main's accesses before a site run before its threads)
and joins; it answers race-free or unknown, and fails closed on accesses
through unknown pointers, functions without bodies, recursion, inline
assembly, and the C library's features that CBMC does not model.

Results on the 137 local tasks: 59 of the 76 race-free ones proved, none
of the 61 racy ones, in 21 s summed (at most 0.4 s a task; race mode:
about 800 s). With race mode as it is now (`e38-race`, 73 proofs), it
adds one task (`queue_ok_longer`, where race mode times out): 74 of 76
together. The four tasks it proved and race mode did not before P2 to P4
are those that P2 to P4 then gained. Three rounds of independent review
found 58 racy probes that it proved; 57 are fixed. The one left,
`__attribute__((cleanup))`, is CBMC's C front end dropping the cleanup
call (the bounded check misses it too); the last round still found 13,
so the list is not known to be complete. Its holes were in trusting
CBMC's library models and front end, and in pointers rebuilt from
non-pointer data, not in the digests.

Assessment: as a source of protection facts for race mode it would make
race mode's soundness depend on a second analysis: not recommended. As a
pre-pass (its proof a TRUE verdict, else race mode, a FALSE verdict only
from the bounded check) it is cheap, but on these tasks it adds one
proof, and its TRUE needs, first, library functions from an explicit list
of summaries (failing closed otherwise), points-to with offsets, and
another review round. The user decided (2026-12-02) to make it a
pre-pass now, with those three items done and soundness regressions
watched: `--static-race-check` (opt-in, with `--data-race-check`;
`b62d30e730` to `e58ac86fa9`, design in `static-race-prepass.md`). A
proof discharges the data-race properties only (race mode then falls back
to the normal modular mode for the other properties, and with none left
the run ends); library functions come from an explicit table, failing
closed; points-to tracks byte offsets; the C front end records the
constructs it drops (cleanup attributes, file-scope assembly, OpenMP,
...), so that the analysis answers unknown for them. Three more review
rounds found 31 wrong proofs, all fixed or excluded by stated
assumptions; the last round's 9 fixes were not reviewed again.
Measured at `e58ac86fa9` (`~/bench/e44-tip`): race mode alone 74 of 76,
the pre-pass with race mode 75 (`queue_ok_longer` added), no wrong proof,
409 s instead of 796 s; the normal mode's 176 verdicts unchanged.
Sharing the lock-operation recognition (`lock_operations.h`) made the
stricter emulated-lock matcher of the analysis the pass's too, which
removed two wrong proofs of race mode (`lock-operations-emulated1/2`).

## 13. The race-free tasks left (analysis, 2026-12-02)

After P1 (`e38-race`), three of the 76 race-free tasks are unproved.

`09_fmaxsym-zero` and `11_fmaxsymopt-zero`. The threads compute the
maximum of `storage`, which is zero-initialised and never written, and
store it into `max` (initially `0x80000000`) under `m`: `if(e > max) max
= e;` (09 per element, 11 once from a local maximum). After `m`'s
release, each thread reads `max` without the lock (`assert(e <= max)`).
Race mode fails exactly these two (09) and one (11) unprotected reads.
No race: `e` is always 0, so the only write of `max` happens in the
first critical section of `m` (`max` is `INT_MIN` there and 0 after),
and every unprotected read comes after the reading thread's own critical
section, so after that write. P1's gate does not apply: the flag is
`max` itself, its write is not of a constant (`e`), and no branch tests
`max == c0`. Capability (P5, write-once locations behind a gate):

- the gate's condition that writes of F once threads run are constants
  other than c0 becomes a runtime assertion at each such write
  (`untracked() || F' != c0`), as P1's other conditions already are; the
  static rule remains only as the choice of candidates;
- a location X (a gate variable, or F itself) whose writes the static
  analysis finds only in initialising code (after a read of F under L,
  in the same critical section) is write-once: each write of X while
  threads may run asserts `untracked() || (initialising && holds(L))`,
  and then a thread that passed the gate may read X without any lock
  (no write after the single initialising critical section). Its view
  of X must be fresh: the write-once locations get arbitrary values when
  a thread that is not initialising passes the gate (its passed flag goes
  from 0 to 1), and keep them, as X no longer changes;
- the initialising section may begin at any read of F under L (the
  runtime decides whether it reads c0), not only at a branch on F == c0.
The soundness argument is P1's, with one more step: all writes of X while
threads run happen in the single initialising critical section, which
happens before every access by a thread that passed.

Implemented (2026-12-02) for the flag itself (write-once locations other
than the flag: not yet): the runtime gate condition, the write-once flag
(find_write_once: its writes come right after a read of it under its lock
in the same critical section, on all paths, and the threads read it
without the locks of its writes), and, for the lock invariants, each
candidate C over a gate's flag F also as "F == c0 || C" (09 needs "max ==
INT_MIN || max >= 0": without it, a thread's view of max after acquiring
`m` may make it write without initialising). Gate variables whose checks
hold without the gate (the writes share locks, and every read holds one)
are no longer made gate variables, so that the generalised flags add no
gate where none is needed. Measured (`e42-p5`): 74 proofs, +1
(`09_fmaxsym-zero`), none of the racy tasks. `11_fmaxsymopt-zero` stays
unproved: each thread first computes its own maximum in a loop, whose
contract keeps no lower bound of it (`my_max` may be `INT_MIN` after the
loop, so a thread may read `max == INT_MIN` and not write it, which the
release assertion reports); it needs a loop invariant such as "my_max >= 0
after the first iteration", or the loop's two iterations unwound instead
of a contract (KNOWNBUG `thread-modular-race-write-once5`).

`queue_ok_longer` (SIZE 400; `queue_ok_longest`, SIZE 800, takes 11 s).
Race mode proves it in 241 s, beyond the harness's 120 s: Houdini's final
check (UNSAT, all kept candidates and properties) takes 227 s, its other
35 solves 10 s; the formulas of SIZE 400 and 800 have about the same
size (597,000 and 490,000 variables). A sweep of SIZE (`~/bench/
analysis3/sweep`): the final check takes 9 s (100), 44 s (200), 51 s
(300), 123 s (350), 260 s (400), 233 s (450), 499 s (500), and at most
3 s from 600 on (its largest solve is then a satisfiable one).
The jump is MAX_FLATTENED_ARRAY_WIDTH (16,384 bits, `5182a8a177`): the
queue's `int element[SIZE]` and `stored_elements[SIZE]` are bit vectors up
to 512 elements and in the array theory beyond. They take part in
equalities between whole versions (the havocs of loop contracts and of
lock acquisitions), which cost all bits. With `--arrays-uf-always` the task
takes 16 s. Capability: the SAT back end's choice between bits and the
theory per array by its use in the equation (whole-version equalities
favour the theory; many element reads through pointers favour bits, as in
`address_space_size_limit3`, the reason for the threshold), rather than by
width alone; to be measured on the regression suites, the Go race
oracle, SV-COMP's thread tasks and the pools before choosing.

Measured (`~/bench/e43-ufalways`, 2026-12-02), the extreme point, the
array theory for every array (`--arrays-uf-always`), on the 137 tasks of
no-data-race in race mode and the 176 of the normal mode:
`queue_ok_longer` is proved in all four properties (it timed out), and
every other verdict is the same, except that three tasks abort in the
array theory (`arrays.cpp`, add_array_constraints: "unexpected array
expression: member", for the array member of `pthread_mutex_t`'s union in
`sync01`, `40_barrier_vf`, `43_NetBSD_sysmon_power_sliced-pthread`). The
normal mode took 2,219 s instead of 2,739 s. So the theory must first
handle array-typed members (and whatever else the bit level handles
alone) before any choice moves more arrays to it. On the way, a wrong
proof of field sensitivity for unions (also on upstream develop): a
global union's whole copy after a write at a symbolic index of its array
member takes a stale value (`~/bench/defects/union-copy-stale`, a draft
report).

Upstream's work on the array theory (2026-12-03, `~/bench/e47-arrays`):
PR #8905 ("[WIP] Array theory improvements") has the fix of the abort:
`07ca35095d0` accepts members of any struct operand in `collect_arrays`
and `add_array_constraints`, and then treats them as base arrays without
constraints (spurious counterexamples: its own tests
`arrays-uf-always-member-soundness` and `-large-struct-soundness` fail);
`7be66fceade` (members of non-symbols are indexed as bit vectors) and
`f258b247291` (a symbol's literals are tied to its elements, up to
MAX_FLATTENED_ARRAY_SIZE elements) fix those. Cherry-picked onto this
branch (a scratch build, not committed): `07ca35095d0` alone removes the
three aborts and gives the right verdicts on the five affected tasks in
all four properties; the five commits together too, but 2.5 times slower
on `queue_ok_longer` and `43_NetBSD_sysmon_power_sliced-pthread`. Branch
tautschnig/array-theory-improvements (20 commits, April 2026) works on
QF_AX/QF_ABV benchmarks (weak equivalence graph, lazy constraints) and has
only the first of these fixes.
This branch does not need them for a per-array choice: its U_AUTO mode
(`05551c420c`) already keeps arrays that are members of a bit vector at
the bit level (indexing reads their bits), and gives the theory's symbols
bits by their elements. Lowering U_AUTO's threshold MAX_FLATTENED_ARRAY_WIDTH
(an experiment through an environment variable, `threshold-env.patch`, not
committed) from 16,384 to 8,192, 1,024 or 0 bits: `queue_ok_longer` is
proved in all four properties (12 to 25 s), and `sync01`, `40_barrier_vf`
(-b) and `43_NetBSD_sysmon_power_sliced-pthread` keep their verdicts, with
no abort; #8905's three soundness tests pass at 0 and 1,024 bits. What is
missing is the measurement of a lower threshold (or a choice by use) on the
regression suites, the Go race oracle and the SV-COMP tasks, as above.

## 14. The wide SV-COMP run (2026-12-03)

`~/bench/e46-wide`: the 1,227 no-data-race tasks of the 40 directories of
SV-COMP's Concurrency.set (sv-benchmarks `7b449fd`; 917 race-free, 310
racy), `--unwind 10`, 120 s and 6 GiB per run, 4 jobs; cbmc of
`2c86ff0c45` (built from its tree before the commit, so it reports
`fba3befdf2-dirty`). Three configurations: the static analysis alone
(`SV_STATIC_ONLY`, `--no-built-in-assertions`), race mode, and race mode
with `--static-race-check` (`summary.txt`, `~/bench/tools/e46-summary.py`):

| Configuration | Proofs | Wrong proofs | Time |
|---|---|---|---|
| static analysis alone | 660 | 0 | 204 s |
| race mode | 291 | 6 | 6,945 s |
| race mode with `--static-race-check` | 294 | 6 | 8,593 s |
| static analysis, else race mode | 697 | 6 | 3,963 s |

Race mode proves 37 tasks that the analysis does not (25_stack*,
26_stack_cas*, 08_rand_cas, 09_fmaxsym-zero, 48_ticket_lock..., goblint's
04-mutex_*, ldv-races, pthread-locked-creation, pthread-race-challenges'
thread-join-array-*, weaver's parallel-lamport and popl20-counter-fun);
the analysis proves 406 that race mode does not (283 of pthread-wmm,
weaver 156 to 45).

The six wrong proofs of race mode came from its points-to analysis
(`compute_points_to`), which missed what some pointers point to, so that
accesses through them were not checked: pointers that only their
initialisers set (`__CPROVER_initialize` was not followed:
pthread-atomic-qualifier/atomic-qual-atomic-ptr-deref), a thread's
variable published through a global pointer, taken for the thread's own
variable (ldv-races/race-3_2b-container_of-global), a pointer that
pthread_join sets (pthread-join-result/shared-buffer; CBMC's model of
pthread_join does not even store the result, upstream issue #9318), and
a thread's variable whose address the new thread gets and its creator
writes by name (three of pthread-race-patterns). The normal mode had the
same hole (a thread's assertion on such a variable was proved). Fixed in
`b05bd3b0c6` (and `290f29ad98`, stdio streams): every access of an
object that the analysis does not know is checked. Of the 285 race-free
proofs, 282 remain (`~/bench/e51-fixes/proved.txt`); the 3 lost are
threads that read a variable of their creator through a pointer while it
runs (pthread-divine/tls_basic, ldv-races/race-3_1- and
race-3_2-container_of-global): KNOWNBUG thread-modular-race-escape3. The
normal mode's 176 verdicts of the local tasks are the same
(`~/bench/e51-fixes/normal.txt`).

Race mode with the fixes (`~/bench/e52-wide-race`, build of `01015dc0cf`,
6 jobs while the regression suites ran): 282 proofs, 0 wrong; the
static analysis, else race mode: 688 proofs, 0 wrong (the 9 proofs that
changed are the 6 wrong ones and the 3 lost above). The 7
28-race_reach_* tasks then aborted in symex (havoc_rec, "unsupported
expression": DFCC's havoc of a write set that may point to a string
literal of the thread-modular runtime), as 8 others did before; fixed by
the open PR #9496 (cherry-picked as `0578063849`), after which 14 of
these 15 run out of
memory or time (`~/bench/e54-havoc`), and pthread-complex/bounded_buffer
still fails an invariant (boolbv_equality: "types of expressions on each
side of equality should match").

Other results that are no verdicts, race mode: exit 6 for 22 tasks, of
which 7 (goblint-regression/28-race_reach_*) were DFCC's "loop without
contract nested in a loop with a contract" on fake loops that share a
head (fixed in `b5a1d7b2a3`; they now time out), and 15 "too many
addressed objects" (libvsync, pthread-complex/safestack_relacy*,
pthread-protocols' fork-ordered and lock-recursive; with `--object-bits
16`, libvsync/caslock runs and finds its race: the harness should retry
with more object bits, as SV-COMP's wrapper of cbmc does); 8 invariant
violations (havoc_rec on an unsupported expression: pthread-divine/
divinefifo*, goblint-regression/09-regions_*; boolbv_equality "types of
expressions on each side of equality should match":
pthread-complex/bounded_buffer), 5 out of memory (ldv-linux-3.14-races),
10 timeouts.

Race mode with `--static-race-check` proves only 3 tasks more than race
mode alone: with built-in assertions (the harness's default), a static
proof discharges the data-race properties only (`2c86ff0c45`: no property
is skipped), and the normal modular mode then checks the others, among
them its own runtime's limits, which fail on 391 of the analysis' 660
proofs ("at most 8 lock invariants" on 266 of pthread-wmm). The analysis
does not use CBMC's library models, so its proof needs none of their
assertions; the two-step harness (`SV_STATIC_FIRST`: the analysis alone
with `--no-built-in-assertions`, then race mode with the default options)
is sound and gets the union. `--no-built-in-assertions` must not reach
race mode itself: it removed every assertion that is not the user's, also
race mode's own checks, so that race mode proved a racy program
(`01015dc0cf` rejects the combination).

Loops that DFCC does not instrument (probes `~/bench/e48-dfcc-loops`,
with `--loop-invariant-candidates`): a jump into a loop's body (no natural
loop) and a loop that gotos build with two latches get no contract and
are unwound (sound with `--unwinding-assertions`; Houdini now counts
their candidates as unused, `6bead3e8fa`); `continue` in `while` and
`for` loops, `goto` to the head, and the exit label inside a loop are
instrumented. Still rejected (exit 6, "loop without contract nested in a
loop with a contract"): a backward goto from an inner `for` loop's body
to a label before that loop (`p9_nested_goto_out.c`); no SV-COMP task of
the wide run has it. Unwinding instead of failing would be sound
(dropping the contracts of such a loop and of the loops around it), but
proves only loops with small bounds; DFCC could instead normalise such
loops (one latch per head, as ensure_one_backedge_per_target does, and
splitting the nodes of irreducible loops).

Atomic accesses, the sound answer per case (C11, N1570):
- A copy of a struct (or union) that has atomic members, through an
  lvalue of the struct's type: a non-atomic access of all its bytes, so
  a race with any concurrent write of a member, atomic or not (5.1.2.4p25
  needs both conflicting actions atomic; an access of a member of an
  atomic struct is undefined, 6.5.2.3p5). Both checks do so (data_race21,
  22, 28).
- An access through an atomic lvalue of an object whose declared type is
  not atomic (`*(_Atomic int *)&x` of `int x`): 6.5p7 permits the access
  (a qualified version of the effective type), but 6.2.5p27 lets an
  atomic type differ in size, representation and alignment, and C has no
  atomic operation on a non-atomic object (C++20 added atomic_ref for
  that), so whether the access is atomic depends on the implementation
  (GCC and Clang on x86-64 use the same representation and atomic
  instructions for lock-free sizes). The sound answer for every
  conforming implementation is a plain access: the memory model's check
  answers so (data_race29, data_race_atomic_cast1, formerly the KNOWNBUG
  norace_atomic_cast1). Race mode took it for atomic (`f14ab2ab76`, by the
  lvalue's type); aligned since `thread-modular-race-atomic-cast1`
  (`thread_modulart::through`): atomic only where the accessed part of a
  global variable is declared atomic (by name, the lvalue's types are the
  declared ones; through a pointer or a cast, whose part the analysis does
  not know, all parts of the variable must be atomic), or for a heap object
  (no declared type: its effective type is that of the lvalue that stores
  into it, 6.5p6; race mode assumes that a heap object is accessed through
  atomic lvalues only or plain ones only); plain for objects that the
  analysis does not know. An option could assume the GCC/Clang behaviour,
  reported as an assumption (not done).
- Programs that declare no atomic type (the memory model's gate): all
  accesses are plain, also those through casts to atomic types
  (data_race_atomic_cast2), the sound answer above.
- One instruction that accesses an object through an atomic and a plain
  lvalue on different paths (`c ? *(int *)&flag : flag`): all its
  accesses of the object are plain (norace_atomic_mixed1), a false race at
  worst. Precise would be one event per access, guarded by its path.

Race mode on the racy probes of the static analysis' soundness watch
(`~/bench/e53-race-probes`: the 242 probes classified racy, `--64
--unwind 3`, 90 s): with `01015dc0cf` race mode proves 38 of them
race-free (54 with `2c86ff0c45`; the fixes above removed 16, and added
none). In 13, the bounded check of the memory model finds the race: the
lock protocol is not followed, or the program replaces the library's
functions: a plain copy or clearing of a mutex that another thread holds
(memcpy-mutex, mutex-memset), its re-initialisation while held
(mutex-reinit, u-init-after-create), a release by a thread that does not
hold it (intrinsic-start, u-cross-kind-release, u-cond-wait-unheld,
u-cond-wait-other-mutex), the program's own pthread_mutex_lock/unlock,
pthread_join or malloc (user-mutex, line-spoof, user-join, user-malloc),
and a thread started by a constructor (ctor-spawn). Race mode trusts the
calls of these names and the protocol. In the other 25 the bounded check
reports no race either (for p01-fp-create it was not run), as CBMC does
not model what makes them racy: constructors and destructors, cleanup
attributes, init_array sections, inline assembly, C11 threads and
call_once, pointer laundering through integers and unions, the C
library's own state (localtime_r, mktime, rand_r), stdout assigned, the
result of pthread_join (join-value-read, issue #9318). The
static analysis answers "unknown" for all 38: 29 with unresolved constructs
or unreliable locks, 9 with unprotected pairs only. A gate that lets race
mode prove only where the analysis finds no unresolved construct and no
unreliable lock would remove those 29, and cost 14 of race mode's 282
proofs of the wide run (`race-proved-static.txt`: 04-mutex_07/17/42,
06-symbeq_15, 28-race_reach_06/07/08/24/41/42, race-1_1-join,
thread-local-pthread-value, parallel-lamport, popl20-counter-fun), of the
28 that the analysis does not prove itself. Not done: the decision is the
user's.
