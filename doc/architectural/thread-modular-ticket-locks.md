# Ticket locks in thread-modular verification: design

Status: proposal (2026-11-29), for discussion. Nothing of it is
implemented. Part of item 5 (lock-free algorithms) of
`go-verification-roadmap.md`, section E.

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

Not fetched (please provide the PDFs if needed): Flanagan, Freund and
Qadeer, "Thread-modular verification for shared-memory programs" (ESOP
2002; the host failed TLS verification), the closest tool-style
precedent for inferring rely-guarantee annotations with Houdini; and
Mellor-Crummey and Scott, "Algorithms for scalable synchronization on
shared-memory multiprocessors" (ACM TOCS 1991; paywalled), the origin of
the ticket lock.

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

## 5. Option A in detail

### 5.1 Recognition

Over the program's functions, before `find_emulated_locks`:

1. A *take* is an atomic section (explicit, or an atomic function such
   as `__VERIFIER_atomic_fetch_and_inc`, or a lowered
   `__atomic_fetch_add` / `atomic_fetch_add`) whose only effect on shared
   state is `x = t; t = x + 1` for one global unsigned `t`, where `x` is a
   thread-local variable or the target of a pointer to one (`*l = t`). An
   `assume(t != UINT_MAX)` before it may be part of it.
2. A *wait* follows the take, with no write of `l` in between: a loop
   whose only exit is taken when `s == l` (read in an atomic section, or
   as one atomic read), for one global unsigned `s`. The loop must not
   write shared state; reads and calls without side effects on shared
   state (`pause(l - s)`) are allowed.
3. A *release* is an atomic increment of that `s` (`s++`, `s = s + 1`,
   `atomic_fetch_add(&s, 1)`), or `s = l + 1`.
4. Side conditions, checked statically: `t` is written only by takes,
   `s` only by releases (and both only by their initialisers before
   that), and all takes and waits of one lock use the same `t` and `s`.
   The initial values satisfy `s == t` at the first `pthread_create`
   (asserted there).

Anything else is not a ticket lock, and the program is verified as
today.

### 5.2 The lemma

Under 5.1's conditions, and if no take wraps `t` around, at most one
thread is between its wait's exit and its release.

Proof sketch. Ghost state: for each thread, its ticket `l` (from its
last take) and whether it is waiting, holding (past the wait's exit,
before its release) or neither. The invariant I has three parts.
(a) `s <= t`. (b) The tickets of the threads that are waiting or
holding are distinct and in `[s, t)`. (c) If a thread holds, its ticket
is `s`. Initially no thread waits or holds and `s == t`. A take sets
`l = t` and makes `t` one larger. The new ticket is the old `t`, which
no other waiting or holding thread has, since their tickets are below
it; so (b) holds, and with no wrap-around (a) does too. A wait's exit
needs `s == l`. By (b), no other waiting or holding thread has ticket
`s`. If another thread held, its ticket would be `s` by (c), so none
holds, and (c) holds for the new holder. A release is executed by the
holder, which side condition 4 asserts. It makes `s` one larger, its own
ticket plus one, and the thread is no longer holding. The holder's
ticket was the smallest in `[s, t)`, so (b) still holds, and nobody
holds afterwards. Nothing else writes `s` or `t` (side condition 4).
Mutual exclusion is (c) with (b).

The lemma is what CIVL proves per program as a refinement (section 3).
Here it is proved once, for the pattern.

### 5.3 Instrumentation

- A ghost `G` per recognised lock (a global `_Bool`), an emulated lock
  for the rest of the pass: acquisition `assume(G == 0); G = 1` at the
  wait's exit (in its atomic section), release `G = 0` at the release.
- Asserted (dynamic side conditions): at each take, that `t` does not
  wrap around (`t != UINT_MAX`, or the program's own assumption makes it
  hold); at each release, that the thread holds `G` (the existing
  "the thread holds the lock that it releases" check of emulated locks).
  At the release `s = l + 1`, also that `l == s`.
- As each write of `s` (in the release) happens while the thread holds
  `G`, the lockset analysis lets `G` protect `s` (S1 below: "G protects
  s"); the wait's reads of `s`, without `G`, are then racy reads, which
  the runtime havocs, as other threads' releases change `s`.

### 5.4 Spike S1 (2026-11-29)

`~/bench/repro/ticket/s1.c` is the task with the abstraction of 5.3
written by hand: `__VERIFIER_atomic_acquire` (`assume(G == 0); G = 1`)
after the wait, and `__VERIFIER_atomic_release` after `s++`. It was run
with the `e25` binary at `--unwind 6 --thread-modular-infer
--loop-invariant-candidates --unwinding-assertions`. The pass recognises
the emulated lock, infers "G protects c" and "G protects s", and the
checks of the accesses of `c` pass. Two properties still fail,
`main.assigns.6` and `.7` ("Check that c is assignable", "... s ...").
In the wait loop, the read of `s` without `G` is a racy read, which the
runtime havocs with `__CPROVER_thread_modular_havoc$s`. That havoc
function also refreshes the guards of `s`'s guarded candidates, here
`c`. The loop's inferred write set (DFCC) does not include `c`, because
`inference_havocs` covers acquisitions but not racy reads. This is a
limit of the existing loop write-set inference, not of the ticket lock;
A's implementation must fix it (the racy reads' havocs in the
never-executed block of loop contracts, as for acquisitions).
`s1-noloop.c`, without the creation loop, fails the same way.

## 6. Recommendation

A, with C as the interface for code that the recognition does not match.
B is the general solution, but it needs invariants over ownership shadow
fields at symbolic indices and an array invariant over an unbounded
range. Both are new machinery, and B's soundness argument for unhavocked
shadow fields is open. A reuses the emulated-lock machinery, and S1
shows that the rest of the proof then goes through once the loop
write-set limit is fixed.

Tests for A: the task's pattern; the same lock with C11 atomics and
with GCC builtins; a negative test for each side condition (a second
writer of `t`; `s` written outside a release; a release by a thread that
does not hold the lock; a take that may wrap `t`; a wait whose exit is
not `s == l`), each with its failure or with no recognition; and
KNOWNBUG tests for the counters packed into one word and for 16-bit
tickets that wrap.

## 7. Out of scope, and open questions

- Packed counters (one word, `xadd`) and wrapping 8 or 16-bit tickets.
  Wrap-around is safe in practice only while fewer threads wait than
  there are ticket values. The lemma would need that bound, which a
  thread-modular proof does not know.
- Queue locks (MCS, CLH), whose waiting threads spin on their own nodes.
  They are ownership hand-over through pointers, which is
  `heap_protectiont`'s territory.
- Questions for the user: (1) whether the static side conditions may be
  checked only statically, or should also be asserted at run time where
  possible (for example `t`'s single writer: a two-state check that each
  write of `t` is a take); (2) whether A's recognition should run by
  default with `--thread-modular-infer`; it has no tunable parameter;
  (3) whether to add the annotation (C) now or only when real code needs
  it.
