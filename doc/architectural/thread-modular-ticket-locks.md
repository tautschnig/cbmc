# Ticket locks in thread-modular verification: design

Status: implemented (2026-11-30): option A, on by default with
`--thread-modular`, and the annotation of option C
(`find_ticket_locks` in `src/goto-instrument/thread_modular.cpp`; tests
`regression/cbmc-concurrency/thread-modular-ticket-lock*`). Not yet:
C11 and GCC atomics, whose builtins access the counters through
pointers (`thread-modular-ticket-lock9`, KNOWNBUG), and wrapping
counters (`...10`). Acquisitions and releases in functions of their own
(`...12`) work since the lockset analysis has summaries of the
program's functions (also for pthread mutexes,
`thread-modular-lock-wrapper1`).
Part of item 5 (lock-free algorithms) of `go-verification-roadmap.md`,
section E.

## 1. Problem

A ticket lock (Mellor-Crummey and Scott, 1991) is a fair spin lock of two
counters: `t`, the next ticket, and `s`, the ticket now served. To
acquire it, a thread takes a ticket (`l = t; t = t + 1`, atomically) and
waits until `s == l`; to release it, the thread increments `s`. SV-COMP's
`pthread-ext/48_ticket_lock_low_contention_vs` (unreach-call,
valid-memsafety and no-overflow, all expected true) is:

```c
volatile unsigned s = 0;
volatile unsigned t = 0;
void __VERIFIER_atomic_fetch_and_inc(unsigned *l)
{
  assume_abort_if_not(t != -1);
  *l = t;
  t = t + 1;
}
unsigned c = 0;
void *thr1(void *arg)
{
  unsigned l;
  __VERIFIER_atomic_fetch_and_inc(&l);
  __VERIFIER_atomic_begin(); while(l != s) {} __VERIFIER_atomic_end();
  c = 1; if(!(c == 1)) ERROR: reach_error(); c = 0;
  __VERIFIER_atomic_begin(); s++; __VERIFIER_atomic_end();
  return 0;
}
int main()
{
  pthread_t t;
  while(__VERIFIER_nondet_int()) pthread_create(&t, 0, thr1, 0);
  thr1(0);
}
```

`--thread-modular-infer` fails all three properties: the atomic sections
protect `s` and `t`, but no mutex protects `c` at all its accesses, so the
checks of `thr1`'s three accesses of `c` fail ("a lock invariant protects
it, whose mutex the thread holds"). Plain BMC cannot prove the task
either, as threads are created in an unbounded loop.

The other ticket tasks of SV-COMP, `06_ticket` and
`47_ticket_lock_hc_backoff_vs` (a backoff loop that reads `s` while
waiting), only have the no-data-race property, which this work does not
check. `48_..._vs-pthread` (a pthread mutex instead) is proved already.

Real code writes ticket locks with C11 or GCC atomics
(`atomic_fetch_add(&next, 1)`, `while(atomic_load(&serving) != my)`,
`atomic_store(&serving, my + 1)` or `atomic_fetch_add(&serving, 1)`),
which CBMC lowers to atomic sections (`c_typecheck_gcc_polymorphic_builtins.cpp`):
at the GOTO level they have the same shape. Kernel implementations
(Linux's ticket spinlocks before qspinlock, DPDK's `rte_ticketlock_t`,
Concurrency Kit's `ck_spinlock_ticket`) pack both counters into one word,
use 8 or 16-bit counters that wrap around, and update the word with one
`xadd`; section 7 leaves them out.

## 2. Why the inference cannot prove it

Mutual exclusion holds because tickets are unique: `t` grows by one at
each take, so no two threads hold the same ticket; a thread passes the
wait only when `s` is its ticket; and `s` changes only when the thread
whose ticket it is releases. So while thread A is in its critical
section, `s == l_A`, and any other thread B with `l_B == s` would have
A's ticket.

The lock invariants that the inference can state are over shared
variables (`s <= t`, "t never decreases"). Uniqueness relates the tickets
of different threads, which are thread-local: no lock invariant over `s`
and `t` implies it, and Houdini's candidates do not mention other
threads' locals. The proofs in the literature (section 3) add ghost
state for it.

## 3. Prior work

PDFs, and their text from `pdftotext`, are in
`~/bench/papers/ticket-lock/` (not in the repository).

- Owicki and Gries, "An axiomatic proof technique for parallel programs
  I" (Acta Informatica 1976, `owicki-gries-1976.pdf`): auxiliary
  variables that record what threads did, so that one thread's proof
  can state what others may do. The ghost lock and tickets below are
  auxiliary variables of this kind.
- Iris (Jung et al., POPL 2015, `iris-popl15.pdf`; "Iris from the ground
  up", JFP 2018, `iris-from-the-ground-up-jfp18.pdf`); the ticket lock
  is case study 9 of the Iris lecture notes (Birkedal and Bizjak,
  `iris-lecture-notes.pdf`, section 9). The proof uses an
  authoritative ghost resource that holds the owner counter and the set
  of issued tickets `{i | 0 <= i < next}`. A thread owns an exclusive
  `issued(n)` token for the ticket it took, and an exclusive `locked`
  token while it holds the lock. The lock invariant holds either the
  `locked` token and the protected resource (the lock is free), or the
  `issued(owner)` token (the thread with ticket `owner` has entered). The
  wait spins until `owner == n`; then it exchanges `issued(n)` for
  `locked`, and the exclusivity of the tokens gives mutual exclusion.
  Option B below is this proof, encoded in CBMC's ownership runtime.
- VeriFast: Fasse and Jacobs, "A flexible specification approach for
  verifying total correctness of fine-grained concurrent modules" (arXiv
  2312.15379, `sassy-verifast-ticketlock-2312.15379.pdf`), proves a
  ticket lock in VeriFast with ghost code of the same kind (its section
  6.1 and figure 15). That work is about termination; for safety, its
  ghost state matches Iris's.
- CIVL: Hawblitzel, Petrank, Qadeer and Tasiran, "Automated and modular
  refinement reasoning for concurrent programs" (CAV 2015,
  `civl-cav15.pdf`); Kragl and Qadeer, "The Civl verifier" (FMCAD 2021,
  `civl-verifier-fmcad21.pdf`, slides `civl-fmcad21-slides.pdf`). CIVL
  proves that the implementation of an operation refines an atomic
  action (the slides show a spin lock's acquire refined to `assume b ==
  false; b := true`), and the layers above use the atomic action; the
  CAV 2015 paper and the slides list the ticket algorithm (ticket lock)
  among CIVL's examples. Option A below is such a
  refinement of the ticket lock to a plain lock, with the proof done once
  for the pattern rather than per program.
- Farzan, Kincaid and Podelski, "Proving liveness of parameterized
  programs" (LICS 2016, arXiv 1605.02350,
  `farzan-kincaid-podelski-liveness-parameterized-2016.pdf`): the ticket
  protocol, as an idealisation of Linux's spin locks, is their running
  example. They prove mutual exclusion and liveness for any number of
  threads with proof spaces; this confirms that the protocol needs
  reasoning about unboundedly many threads, which bounded BMC lacks.
- Thread-modular abstract interpretation: Miné, LMCS 2012
  (`mine-lmcs12.pdf`); Schwarz et al., "Improving thread-modular
  abstract interpretation" (SAS 2021, arXiv 2108.07613); Schwarz et al.,
  "Clustered relational thread-modular abstract interpretation with local
  traces" (ESOP 2023, arXiv 2301.06439). These analyses propagate values
  from unlocks to locks of mutexes they know, as this work's lock
  invariants do. A ticket lock is not a mutex they know, and relational
  clusters relate globals, not one thread's locals to another's, so they
  have the same limit as section 2.
- Schwarz, Ang and Mathur, "Validating concurrent correctness witnesses with
  ghosts by thread-modular abstract interpretation" (POPL 2027, arXiv
  2611.23792, `ghost-witness-validation-popl27-2611.23792.pdf`).
  SV-COMP's correctness witnesses for concurrent programs carry ghost
  variables and invariants over them. The paper validates witnesses with
  resource invariants and with "phase" ghosts. If this work produces
  correctness witnesses, the ghost lock of option A is the kind of ghost
  variable such witnesses carry.
- VCC: Cohen et al., "A practical verification methodology for
  concurrent programs" (MSR-TR-2009-15, `../vcc-concurrency3.pdf`; also
  TPHOLs 2009 and CAV 2010): two-state invariants and ghost state of
  threads. This work's two-state candidates ("t never decreases") come
  from VCC. The report verifies a spin lock (its section 2); a ticket
  lock there would need ghost tickets as in Iris.

- Flanagan, Freund and Qadeer, "Thread-modular verification for
  shared-memory programs" (ESOP 2002, `flanagan-freund-qadeer-esop02.pdf`;
  its fonts defeat `pdftotext`, read the pages as images): a checker
  (Calvin) that reduces a multithreaded program to one sequential
  program per thread, using an environment assumption, a two-state
  relation over the shared store, which the programmer writes for each
  thread, and a guarantee that each thread's atomic steps satisfy. Locks
  are variables that hold the identity of the thread that holds them
  (for a mutex, `m = i` iff `m' = i`: no other thread changes whether
  thread i holds it), and the paper's reader-writer lock is specified so
  too. This work's havocs and two-state candidates are such environment
  assumptions, inferred rather than written; a ticket lock in Calvin
  would need, as here, the knowledge that no two threads hold the same
  ticket.
- Mellor-Crummey and Scott, "Algorithms for scalable synchronization on
  shared-memory multiprocessors" (ACM TOCS 1991,
  `mellor-crummey-scott-tocs91.pdf`), section 2.2 and figure 2: the ticket
  lock, two counters (requests and releases); `acquire` does
  `fetch_and_increment` of the request counter and waits (with
  proportional backoff) until the release counter equals the ticket;
  `release` increments the release counter. Its comments say that the
  counters' overflow is harmless (the waiting subtracts modulo the word
  size). That holds while fewer threads wait than there are ticket
  values; the lemma of section 5.2 does not assume it, and asserts that
  the counter does not wrap around instead (section 7).

## 4. Options

### A. Recognise the pattern and refine it to an emulated lock

The pass recognises a ticket lock at the GOTO level (section 5.1) and
adds a ghost lock variable `G` for it, treated like an emulated lock.
At the wait's exit, inside its atomic section, the thread acquires `G`
(`assume(G == 0); G = 1`). At the release's atomic increment of `s`, it
asserts that it holds `G` and sets `G = 0`. Everything after that is the
existing machinery for emulated locks (`find_emulated_locks`,
`find_owned_locks`): the lockset analysis then finds that `G` protects
`c`.

The `assume(G == 0)` is sound because of a lemma proved once for the
pattern (section 5.2), provided its side conditions hold. The pass checks
the static ones when it recognises the pattern and asserts the dynamic
ones in the instrumented program, so that a violation is a failed
property, never a silent assumption.

### B. Ghost tickets in the instrumented program (Iris's proof)

The take gives the thread ownership of its ticket value, as
`own_counted_parts` gives a thread the parts of an array that a counter
hands out once each: a ghost array `tickets` indexed by ticket, whose
element `l` the taker owns through the runtime's `lock-owner` field. At
the wait's exit the pass asserts, rather than assumes, that `G` is free.
That needs a lock invariant of the atomic sections, `G -> owner of
tickets[s] is the holder`, and the thread's knowledge that it owns
`tickets[l]`. It also needs an array invariant that no thread owns the
elements from `t` on, so that a havoc of `t` cannot hand out a ticket
twice.

### C. An annotation

The program declares `__CPROVER_ticket_lock(&t, &s)` (or a contract of
its acquire and release functions). The pass checks the protocol of
section 5.1 for these variables and then proceeds as A. This costs no
recognition heuristics, but the program must be changed, which SV-COMP's
tasks cannot be.

### Comparison

| | A | B | C |
|---|---|---|---|
| Soundness rests on | the lemma (once, on paper) and the checked side conditions | the encoding alone | as A |
| Variants it covers | those the recognition matches (section 5.1) | any whose invariants Houdini finds: CAS-loop takes, trylock, backoff | any the annotation names, whose protocol the checks accept |
| New machinery | recognition, ghost lock, checks | ghost tickets with ownership, invariants over shadow fields at symbolic indices, an array invariant over `[t, ∞)` | as A, plus the annotation |
| Solver cost | that of an emulated lock (spike S1) | a ghost array with symbolic indices, read in every invariant of the atomic sections | as A |
| Risks | a recognition that matches more than the lemma covers | the ownership shadow is not havocked: a thread's run sees no ownership that threads run later in the trace set, which the invariant over `tickets[s]` must not turn into an over-constraint (unsound) | as A |

## 5. Option A in detail (as decided)

### 5.1 What the pass looks for

For a pair of global variables `t` (the next ticket) and `s` (the ticket
served) of one unsigned integer type, either named by an annotation
`__CPROVER_ticket_lock(&t, &s)` (option C) or found as below:

1. *Takes.* Every write of `t` is a take: in an atomic section (an
   explicit one, or an atomic function such as SV-COMP's
   `__VERIFIER_atomic_fetch_and_inc`; C11's `atomic_fetch_add` is a
   builtin that writes through a pointer, not yet recognised), an
   assignment `x = t` (to any lvalue, as `*l = t`) followed by `t = t + 1`
   or `t = x + 1`, with no other write of `t` between them.
2. *Releases.* Every write of `s` is `s = s + 1` (or `s = x + 1` after
   `x = s`). It need not be atomic: only the holder of the lock writes
   `s` (asserted, see 5.3), so there is no concurrent writer.
3. No write of `t` or `s` through a pointer or by a library function.
4. *Waits.* At least one exit of a loop that is taken when `s == X`, for
   an expression `X` that does not read `s`: a conditional jump out of
   the loop on `s == X` (as `while(l != s) {}` and `while(1) { if(s ==
   l) break; }`), the fall-through of a conditional jump on `s != X` into
   a jump out of the loop, or the same with a local `y` that the loop
   assigns `s` once. Only these exits may lead to where they leave the
   loop (jumps that are never taken, as `while(1)`'s test, do not count),
   and an exit inside an atomic section must leave it there.
5. Without a declaration, each wait's `X` must be what a take stored:
   the variable that the take's atomic section assigned `t` in the
   wait's function, a variable whose address the wait's function passes
   to the take's function (`*l = t`), or that function's result (`v =
   t; return v`). This keeps an atomic counter of identifiers and a
   counter that a loop compares with something else from looking like a
   ticket lock (`thread-modular-ticket-lock8`).

Without an annotation, the pass takes as `t` each global that satisfies 1
and 3, and as `s` each that satisfies 2 and 3 and has a wait (4) whose
`X` is linked to `t`'s takes (5); if several `t` qualify for one `s`, it
recognises none of them and says so (an annotation then names the
pair).
With an annotation, a pair that fails 1 to 4 gets a failing property at
the annotation ("the ticket lock (t, s): ..."), so that a declared lock
that the pass cannot handle is not verified silently as something else.
Anything not recognised is verified as before.

The pass does not check that `X` is the thread's ticket, nor that the
thread took a ticket before the wait: the assertion at the wait's exit
does (5.3), on each path.

### 5.2 The lemma

Ghost state: for each thread, its ticket (from its last take, if it
holds one) and whether it holds the lock (from a wait's exit, where its
ticket is `s`, until its release). Under 5.1's conditions and 5.3's
assertions (no take wraps `t` around; a thread holds at most one ticket;
it exits a wait only when its ticket is `s`, and not while it holds the
lock; only a thread that holds the lock writes `s`), at most one thread
holds the lock, and while a thread holds it, `s` is its ticket.

Proof. By induction over the steps. Initially no thread holds the lock;
the values of `t` and `s` do not matter. A take changes neither the
holders nor `s`, and gives the thread a ticket that no other thread
holds: `t` grows by one at each take and does not wrap around, so each
take gives a value that no earlier take gave. A wait's exit by thread B
comes after B read `s` equal to its ticket (the jump's condition and the
assertion at the exit). At that read no thread held the lock: if thread
A did, `s` would be A's ticket, which B does not hold, as tickets are
distinct. From that read to B's exit, no thread writes `s` (only a
holder does) and no thread acquires (only one whose ticket is `s`, that
is B). So at B's exit nobody else holds the lock, and afterwards only B
does, with `s` its ticket. A release (a write of `s`) is done by the
holder (asserted): afterwards nobody holds the lock. No other step
writes `s` (5.1). So at most one thread holds the lock: mutual
exclusion.

The lemma is what CIVL proves per program as a refinement (section 3);
here it is proved once, for the pattern.

### 5.3 Instrumentation

Per lock: a global ghost `G` (`ticket_lock$<t>`), and two thread-local
ghosts, the thread's ticket and whether it holds one. They are not
`__CPROVER_` names, so that each thread starts with its own (the forked
thread's thread-locals get their initial values, see `fork_threads`).
`G` is an emulated lock: two generated atomic functions, `assume(G ==
0); G = 1` and `assume(G == 1); G = 0`, which `find_emulated_locks`
recognises, so that the rest of the pass treats `G` as it treats
SV-COMP's `__VERIFIER_atomic_acquire` (the lockset analysis then finds
that `G` protects `c`).

- At each take's increment: assert "a thread holds at most one ticket of
  the ticket lock"; assert that `t` (or `x`) is not the type's maximum
  ("the ticket counter does not wrap around"); then the ghost ticket is
  the taken value, and the thread holds a ticket.
- Where the wait's exits lead (after the atomic section that they
  leave, if any; only the exits lead there, 5.1.4): assert
  that the thread does not hold `G` ("... not acquired twice": the
  generated `assume(G == 0)` would otherwise cut the thread's own paths
  silently); assert that the thread holds a ticket and that `X` is it
  ("it is the thread's turn"); then acquire `G`. `X == s` held at the
  comparison and, by the lemma, `s` stays the thread's ticket until it
  releases, so this is the thread's turn even if the exit is not in the
  comparison's atomic section.
- At each release, before the write of `s`: release `G`, which asserts
  "the thread holds the lock that it releases" (the existing check of
  owned emulated locks); the thread then holds no ticket. `G` is
  released before `s` changes, so that `s`'s writes are not under `G`
  and the waits' reads of `s` are no racy reads of a variable that `G`
  protects. A release outside an atomic section becomes one: only the
  holder writes `s`, so readers see the old or the new value either
  way, and the atomic sections then protect `s` (whose reads in the
  waits become atomic too, see `add_implicit_atomic_sections`).

### 5.4 Which side conditions are asserted, and what that adds

Question (a) of 2026-11-30: if the side conditions are checked
statically, what do assertions in the program add? They add precision
where a static check must over-approximate, and checks that a static
analysis of the program's text cannot do at all; for the conditions
that are syntactic they add nothing.

| Condition | Statically | What an assertion adds |
|---|---|---|
| takes are atomic fetch-and-increments of `t` (5.1.1) | the shape, exactly | nothing |
| only takes write `t`, only releases write `s` (5.1.1-3) | direct writes exactly; writes through pointers only by the points-to analysis, which must reject any pointer that may point to `t` or `s` | a runtime check could accept pointers that the analysis cannot separate, but it would be a check at every write through such a pointer; not done (no recognition instead) |
| `t` does not wrap around | only whether an `assume` precedes the increment | decided by the solver from the program's assumptions and the lock invariants: needed for code without the `assume` |
| a thread holds at most one ticket; no second acquisition while holding | a must-analysis of takes and releases, imprecise across calls and loops | exact on each path |
| the wait's `X` is the thread's ticket | a data-flow analysis from the take to the wait, through pointers (`*l = t`) and returns | exact on each path, and it makes the recognition of the waits (5.1.4) a matter of finding where to acquire, not of proving that it is right |
| only the holder writes `s` | a must-lockset at each release, imprecise across calls and loops | exact on each path (the existing check of emulated locks) |

So the static checks are those of the program's shape (5.1), and the
value-dependent and path-dependent conditions are assertions (5.3).

### 5.5 Spike S1 (2026-11-29)

`~/bench/repro/ticket/s1.c` is the task with the abstraction written by
hand: `__VERIFIER_atomic_acquire` (`assume(G == 0); G = 1`) after the
wait, and `__VERIFIER_atomic_release` after `s++`. It was run with the
`e25` binary at `--unwind 6 --thread-modular-infer
--loop-invariant-candidates --unwinding-assertions`. The pass recognises
the emulated lock, infers "G protects c" and "G protects s", and the
checks of the accesses of `c` pass. Two properties still fail,
`main.assigns.6` and `.7` ("Check that c is assignable", "... s ...").
In the wait loop, the read of `s` without `G` is a racy read, which the
runtime havocs with `__CPROVER_thread_modular_havoc$s`. That havoc
function also refreshes the guards of `s`'s guarded candidates, here
`c`. The loop's inferred write set (DFCC) does not include `c`, because
`inference_havocs` covers acquisitions but not racy reads. 5.3 releases
`G` before the write of `s`, so that `G` does not protect `s` and the
waits do not read `s` racily. The write sets' limit is a separate, older
one (section 7).

## 6. Decisions (2026-11-30)

Option A, recognised by default (no tunable parameter), with the
annotation of option C now. Static checks for the program's shape,
assertions for the rest (5.4). B stays the general solution if real
code needs variants that A does not recognise.

Tests: the task's pattern; the same lock with C11 atomics, with GCC
builtins and with the annotation; a negative test for each side
condition (a second writer of `t`; `s` written outside a release; a
release by a thread that does not hold the lock; a take that may wrap
`t`; a wait whose `X` is not the ticket; two tickets in one thread), each
with its failure or with no recognition; and KNOWNBUG tests for the
counters packed into one word and for 16-bit tickets that wrap.

## 7. Out of scope, and open questions

- Packed counters (one word, `xadd`) and wrapping 8 or 16-bit tickets
  (Mellor-Crummey and Scott's own lock relies on wrap-around being
  harmless). Wrap-around is safe only while fewer threads wait than
  there are ticket values. The lemma would need that bound, which a
  thread-modular proof does not know; it could be an assumption that the
  user states, reported as such.
- Queue locks (MCS, CLH), whose waiting threads spin on their own nodes.
  They are ownership hand-over through pointers, which is
  `heap_protectiont`'s territory.
- The loops' inferred write sets do not include the variables that the
  runtime's havocs at racy reads write (5.5); a fix of its own.
