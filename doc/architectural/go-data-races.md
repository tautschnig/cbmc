# Data-race detection for the Go front-end: design

Status: implemented, opt-in (`--go-race-check`). Sections 1 to 7 are the
original design; sections 8 to 15 record the implementation with shadow
memory and its evaluation against Go's runtime/race tests; section 16 the
check in the memory model, which `--go-race-check` uses since
`9d64406da7`. The instrumentation with shadow memory
(`--go-race-check-shadow-memory`, `--go-race-observations`,
`src/go/go_race_check.cpp`) was removed after run MM10: the memory
model's check found every race it found, faster; sections 1 to 15 remain
as the record of its design and measurements.

## 1. What must be reported

GoMem §Memory_model: "A read-write data race on memory location x
consists of a read-like memory operation r on x and a write-like memory
operation w on x, at least one of which is non-synchronizing, which are
unordered by happens before". Write-write races are defined in the same
way. A memory location is a variable, a struct field or an array element
(GoMem: "a read of an array, struct, or complex number may be
implemented as a read of each individual sub-value"), so two goroutines
that write different elements of one slice do not race.

The happens-before edges are those of GoMem: `go` statements, channel
operations (including "the kth receive from a channel with capacity C is
synchronized before the completion of the k+Cth send"), `sync.Mutex` and
`RWMutex`, `Once`, `sync/atomic` (sequentially consistent), and, from the
package documentation, `WaitGroup` and `Cond`.

The result is a property per access site, of class `data-race`, failing
if a race involving that access is possible within the unwinding bound.
GoMem allows an implementation to react to a race by reporting it and
terminating the program. Otherwise, a racy read of a value of more than
one word may observe a torn value and corrupt memory arbitrarily. gc's
race detector reports and continues by default (`halt_on_error=0`). We
report the race, and properties that may be checked after it are UNKNOWN
(section 11).

## 2. What the front-end already provides

- Goroutines are CBMC threads (`__CPROVER_ASYNC_1`, `convert_go`), and
  goto-symex encodes their interleavings sequentially consistently.
- Every synchronising operation of the models (channels, `select`,
  `sync`, `sync/atomic`) is an atomic section (`rt.AtomicBegin`,
  `rt.AtomicBeginWhen`, `block_until`), and blocking is `assume`. So the
  happens-before edges of §1 hold in every interleaving the encoding
  admits, without being represented explicitly.
- Shared data are mostly heap objects (escaping variables, closure
  environments, slices, maps, channel buffers), symex dynamic objects
  rather than named globals.

## 3. Approach: conflicting accesses that can be adjacent

By the classic result behind DRF-SC (Adve and Hill; Boehm and Adve), a
program has a data race if and only if it has a sequentially consistent
execution in which two conflicting accesses, at least one not
synchronising, are adjacent. Since the encoding already enumerates all
SC interleavings (within the bounds), it suffices to make adjacency
observable. That is the scheme of goto-instrument's `--race-check`
(`src/goto-instrument/race_check.cpp`), per location instead of per
named object:

```
write of x:  W[x] := 1; <the write>; W[x] := 0; assert(!W[x] && !R[x])
read of x:   R[x] := 1; <the read>;  R[x] := 0; assert(!W[x])
```

Another goroutine scheduled between a set and a reset makes the
assertion of a conflicting access fail. One flag per location and kind
suffices even with several readers, as the checker explores the
interleaving in which the racing pair is adjacent. Accesses inside the
models' atomic sections are synchronising: they are not flagged
themselves, but still check the flags (GoMem counts an atomic access
racing with a plain one as a race).

A probe confirms the scheme in CBMC (`~/go-scratch/race-probe`,
`flag_threads.c`): with a shared flag array per element, the racy access
is found and an access to another element is not flagged.

### Rejected alternatives

- **goto-instrument `--race-check`** as is: it excludes heap objects
  (`symex_dynamic::dynamic_object*`, so almost all Go data), names
  objects statically (no array elements: "we don't distinguish the array
  elements for now", `rw_set.cpp`), instruments assignments only (not
  reads in conditions or arguments), and needs points-to sets before
  symex.
- **A happens-before query in goto-symex's partial-order encoding**
  (`partial_order_concurrency`, `memory_model_sc`): precise and without
  instrumentation, but the encoding has no happens-before relation of
  its own (only one total order), nor a notion of synchronising
  accesses; a new memory model with hb clocks and pairwise
  "unordered" queries over events of the same object, with offset
  comparisons for elements, is a much larger change to symex and to
  the formula.

## 4. Where the flags live

The flags must be per byte (or element) of every object, heap objects
included, and visible to all threads.

**Option A (preferred): CBMC shadow memory, made thread-aware.**
`__CPROVER_field_decl_global("W", (_Bool)0)` and `__CPROVER_set_field`
/ `__CPROVER_get_field` give byte-granular fields for globals, locals
and heap objects (initialised at `ID_allocate`), resolved through the
value sets of the access, which the front-end has exactly (the address
of the accessed lvalue). It does not work across threads today: the
probe `sm_threads.c` misses the race, because the shadow symbols
(`SM__…`, `get_fresh_aux_symbol`) are not shared, so their accesses are
not shared events, and the registry of shadowed objects
(`shadow_memory_statet::address_fields`) is per symex state, which each
thread copies at spawn. The fix belongs in goto-symex (and helps C
programs too): shadow symbols shared (static lifetime), and a registry
that objects allocated by any thread join (with the repetition that
multi-path symex already does for the shared value summary). Costs: each
access adds a few shared events and a case split over its value set.

**Option B (fallback, front-end only): a global flag array indexed by
pointer.** `W[POINTER_OBJECT(p) * 2^offset_bits + POINTER_OFFSET(p)]`
in one unbounded array, which the array theory handles. No symex changes,
but every flag access is to the same shared object, so the memory model
relates all of them pairwise: likely quadratic in the number of
instrumented accesses.

Both are behind the same hooks (§5), so the choice can be revisited.

## 5. Instrumentation in the front-end

As gc does for `-race` (calls of `runtime.raceread`/`racewrite`), the
converter inserts hooks `rt.RaceRead(p, n)` / `rt.RaceWrite(p, n)`
(intrinsics, §4) around accesses through addresses:

- loads and stores of package variables, of heap variables (escaping
  locals and captured variables: `state.heap_objects`), and through
  pointers, slices (elements), maps (the map as a whole, as gc's
  "concurrent map read and map write" fatal error), struct fields and
  array elements of those; not locals on the stack or temporaries;
- built-ins as ranges: `copy` (reads of `src[:n]`, writes of `dst[:n]`),
  `append` (writes of the new elements; reads of the copied ones),
  `clear`, `delete`, map assignment and lookup, `len` and `cap` of maps
  and channels;
- the source models of the standard library (plain Go, instrumented as
  gc instruments the standard library under `-race`), but not the code
  inside atomic sections, nor `cprover/rt`, `sync`, `sync/atomic` and
  the channel code, which synchronise (their accesses to user memory,
  e.g. `atomic.StoreInt32(&x, 1)`, only check the flags);
- not reads of objects that are never written after initialisation
  (const descriptors, string bytes, constant tables).

When no goroutine can be started (no reachable `go` statement, including
the timer goroutines of `time`), nothing is instrumented, so sequential
programs pay nothing. `--go-no-race-check` turns the check off, as
`--go-no-deadlock-check` does for deadlocks.

Happens-before edges that the models do not reproduce precisely today
must be fixed with them, since a missing edge is a false race and an
extra edge a missed one: `TryLock` "may be considered to be able to
return false even when the mutex l is unlocked" (the model never fails
spuriously: fine, an extra behaviour is not needed for races); `Once`'s
completion before every return of `Do` (the model's mutex gives it);
`WaitGroup.Done` before the `Wait` it unblocks (the model's
`AtomicBeginWhen(n == 0)` gives it).

## 6. Validation

- `src/runtime/race/testdata` has 372 tests named `TestRace…` and
  `TestNoRace…` (channels, mutexes, `sync`, maps, slices, `select`,
  closures, `atomic`, `rangefunc`), a labelled oracle: each becomes a
  harness; `TestRace…` must fail a `data-race` property and `TestNoRace…`
  must not, within a stated bound. Tests that need unmodelled packages
  (`os`, `runtime` internals, cgo) are excluded and counted.
- Regression tests per edge of §1, in both directions (the race without
  the synchronisation, and none with it), and the C probes for the
  shadow-memory fix in goto-symex.
- Profiling (plan §7.2): the concurrency benchmarks of
  `scripts/profile_cbmc.py --auto-concurrency` with the check on and off.

## 7. Steps

1. goto-symex: thread-aware shadow memory (Option A), with C tests and
   profiling; or decide for Option B if that proves too invasive.
2. Front-end hooks and their implementation; instrumentation of user
   code; the switch and the no-goroutine shortcut.
3. Built-ins and maps as ranges; source models instrumented; atomic
   operations as checking-only.
4. The runtime/race corpus as an oracle; fix model edges where it
   disagrees.

Open question for review: whether a race should also stop the path (as
gc does), which keeps later properties from failing because of torn
reads of multi-word values (interfaces, slices, strings), at the price
of not checking anything after the first race on that path.

## 8. Spike results

The spike is a goto-level pass (`src/go/go_race_check.cpp`, option
`--go-race-check`) rather than front-end hooks: it instruments the goto
program after conversion. Accesses are flagged at the first byte of each
scalar part, which avoids shadow memory's replication over bytes of
pointer type.

**Oracle.** 341 harnesses, one per `TestRace…`/`TestNoRace…` function of
`runtime/race/testdata`, with a stub `testing` package
(`~/go-scratch/race/oracle`: `gen.py`, `run2.sh`). As ground truth,
every harness was also built with `go build -race` and run five times:
gc agrees with the names on 337, and the other 4 fail under the stub
(`t.Skip`, `t.Fatal`). The check uses `--unwind 4`, 8 GiB and 600 s per
harness.

| | found / clean | missed / reported | solver out of memory | timeout |
|---|---|---|---|---|
| 224 `TestRace…` | 171 | 32 | 15 | 6 |
| 117 `TestNoRace…` | 108 | **0** | 0 | 9 |

Before the fixes below: 110 found, 92 missed, 17 crashes, 1 false
report.

**The 32 misses, by cause:**

- 19: range accesses of built-ins (`copy`, `append`, string conversions;
  also in source models such as `bytes.Buffer`). These are not
  instrumented yet (§5).
- 4: races "ordered" only by non-synchronising operations: polling
  `len(c)`, a failed `select` send, `time.Sleep`. These are inherent to
  DRF-SC adjacency. Under SC the accesses are never adjacent, while gc's
  happens-before relation does not order them.
- 3: large arrays (`[1000]*int` keys) are flagged at their first byte
  only, beyond 32 elements.
- 1: `delete` of an absent key is no write (gc's `mapdelete` writes the
  map unconditionally).
- 1: operations of the `sync` model are not accesses (`mu = Mutex{}`
  racing with `mu.Lock()`).
- 3: harnesses that are not valid under the stub (see above), and 1 that
  has not been analysed.

**Bugs the spike found outside the check itself:**

- goto-symex (`b49b62d906`): renaming produced conditionals and byte
  updates of inconsistent types after a phi node of an array size symbol
  (invariant failure).
- Shadow memory (`7f1a574da9`): objects of pointer type were not
  accessible through `char *`, so the flags of every captured pointer,
  channel and map were silently dropped.
- Shadow memory is not thread-aware (§4). Making the shadow symbols
  static-lifetime and not thread-local suffices for the oracle.

**Semantics the oracle settled:**

- `_ = x` reads `x`.
- `close` is a write of the channel and a send a read; the fields of the
  channel's header are not accesses.
- Map operations are accesses of the map's header.
- Atomic operations announce, but do not check: they race with plain
  accesses only.
- Setting or resetting a flag must be atomic. It is a read-modify-write
  of the shadow object, and a lost update caused false races.
- Checks must take the place of the instruction, so that jumps to it are
  checked.

**Flag storage, measured:**

| program | no check | option A (shadow memory) | option B (flag arrays) |
|---|---|---|---|
| `go_pipeline` (profiling benchmark): steps | 58,289 | 65,440 | 203,641 |
| `go_pipeline`: decision procedure | 34 s | 55–62 s | 551 s |
| map read/write in two goroutines: decision procedure | 10 s | out of memory (also at 24 GiB) | 13 s |
| `r1` probe | | 0.6 s | 359 s |

Option A is about 10× faster than option B on the probes and the
benchmark. It fails on programs that grow maps, however: the 15
solver-memory errors are map and `append` harnesses. The memory goes
into array-theory constraints (`arrayst::add_array_constraints_comprehension`,
64-bit `mod` dividers in byte-operator lowering), and 12,000 of the
16,000 read-from constraints are on the shadow object of the map header.
I have not isolated the cause further.

**Recommendation.** Keep option A, with three pieces of further work:

1. Instrument built-ins as ranges (19 misses). Shadow memory needs a
   range form for this (set/get over `n` bytes of a variable-size
   object), or the check needs bounded loops.
2. Investigate the shadow-memory blow-up on growing maps before
   upstreaming the thread-aware shadow memory.
3. Treat `sync` operations as accesses of the lock (gc does).

The 4 inherent misses are a documented limitation of the adjacency
approach. Detecting them would need a happens-before relation that
excludes non-synchronising communication, which this approach was
chosen to avoid (§3).

Open questions for review, unchanged: option A or B, and whether a race
ends the path.

## 9. No silent misses

Review of the spike (section 8): the check must find every potential
race within the bounds, or fail a property that says it cannot. Like
CBMC's unwinding assertions, it must not quietly under-approximate. Each
way the spike could miss a race is now closed, or turned into a failing
property.

| Gap | Now |
|---|---|
| Shadow memory cannot resolve an object (unknown value set, no shadow memory) and drops the flag with a warning | `__CPROVER_shadow_memory_incomplete` is set (goto-symex, `4e8ce89d1a`), and every instrumented access asserts it is false: "data race check: shadow memory does not resolve the accessed object" |
| An object allocated by a thread that symex runs later had no shadow memory in earlier threads | registrations of all threads and paths, and of the previous symex run, are consulted (`71bcf8a092`) |
| Bytes of pointer-typed objects not accessible through `char *` or `char[N] *` | fixed in shadow memory (`7f1a574da9`, `c058d1f1da`) |
| A goroutine started in the last unwound iteration read unconstrained arguments (spurious failures) | symex saves and restores a thread's names at its start (`aca770bf24`) |
| Only the first byte of an access was flagged | all bytes are flagged (`unsigned char (*)[N]`), so overlapping accesses conflict wherever they start, also through `unsafe.Pointer` |
| Arrays over 32 elements, and parts beyond the budget, were flagged at their first byte | parts over 64 bytes, and bulk operations (`array_copy`, `array_replace`, `array_set`, `havoc_object`: `copy`, `append`), are accesses of the whole object (RW/RR flags), which conflict with any access of the object (OW/OR) |
| `cprover/rt` helpers and generated `go::$` functions were not instrumented | they are; `sync` and `sync/atomic` are models: their atomic sections are announced without checks, and outside them only `rt.RaceRead`/`RaceWrite` count (gc's annotations, such as `WaitGroup`'s `sema`) |
| Other accesses in atomic sections (model state) were not announced | announced, without checks |
| Locals whose address is taken | shared; shadow memory has no local fields, so these fail the incompleteness check |
| `delete` of an absent key was no write | a write of the map, as gc's `mapdelete` |
| Observations that do not synchronise (`len(c)`, a `select`'s default case, a failing `TryLock`) order accesses in every SC interleaving without a happens-before edge, so the races they order were missed (`TestRaceChanSendLen`, `RecvLen`, `SendSend`) | "data race check incomplete: an observation that does not synchronise ... may be concurrent with the change it observes": a check that no change of the observed state (announced after each channel section, and by the sync models' sections) is concurrent with it |
| Unwinding bounds, unsupported constructs, solver limits | loud as before: unwinding assertions, `unsupported` properties, and errors or timeouts |

**Remaining assumptions, which I believe are sound:**

- Synchronisation lives only in the models' atomic sections (channels,
  `sync`, `sync/atomic`).
- An observation that only shows another operation has not happened yet
  (an atomic load of an initial value, a `select` that finds a case
  ready) creates no false ordering under adjacency. Only observations
  that a change has happened do, and these are the ones marked.
- The model of `time` lets the clock jump forward arbitrarily, so reading
  it never forces an order between goroutines.
- Accesses in a model's atomic section are announced at the section's
  start, with addresses evaluated there; the models do not assign the
  pointers they access within a section.
- Accesses of whole objects are coarse: `copy(a[:5], b)` is reported as
  racing with `a[7] = 1` (`TestNoRaceSliceWriteCopy`).
- The observation check also fails where gc reports nothing
  (`TestNoRaceChanCloseLen`, `TestNoRaceCloseHappensBeforeRead`). These
  are inconclusive results, not race reports.

## 10. Solver out-of-memory failures

Run I (section 9's fixes) had 26 harnesses that failed for lack of solver
memory or crashed, and 28 timeouts. Most of the causes are not specific to
the race check; they also affect concurrent Go programs that grow slices or
maps.

| Cause | Fix |
|---|---|
| Byte operators between arrays of the same element type, of symbolic size, lowered through bytes: a comprehension with divisions by the element size, instantiated for every index (a two-goroutine `append` beyond capacity: out of memory at 24 GiB) | lowered element by element (`00965f5aa8`); also when only one size is symbolic (`477838724c`: ten `struct{x, y int}` copied between goroutines went from 10 million variables and 168 s to 73,000 and 0.4 s). Both also fix spurious failures (`array_copy_symbolic_size`, `array_replace_constant_from_symbolic`) |
| `simplify_byte_update` built one `with` per element of the value, 8,000 deep for a `[1000]*int` map key into an empty map's array, which overflowed the stack | empty arrays are not updated, and chains of more than 256 elements are left to lowering (`f687b9f608`) |
| Shadow memory of a dynamic array typed with its size symbol, mismatched when reused from the previous symex run | unbounded shadow arrays (`cd9d252f73`) |
| The race checks read the flags of every byte of an access (82,113 instead of 36,441 steps) | the first byte suffices for the check (`9e625344e9`): of two overlapping accesses, the check of the one starting later can be scheduled to see the other's flags |

**Run J on the whole oracle, `--unwind 4`:**

| | found / clean | inconclusive (incomplete, unwind) | error | timeout | silent / false |
|---|---|---|---|---|---|
| 224 racy tests | 203 (run I: 177) | 7 | 3 (run I: 24) | 8 (run I: 14) | 3* |
| 117 race-free tests | 79 | 26 | 1 | 10 | 1** |

\* `TestRaceIssue51618`, `TestRaceIssue5567` and `TestRaceRangeFuncIterator`
are not valid under the stub `testing` package (gc fails them too).

\*\* `TestNoRaceSliceWriteCopy`, from the coarse whole-object accesses.

The oracle took 37,535 s in total (run I: 50,125 s).

**Remaining errors:**

- Very large values: `[1000]*int` keys and values copied into maps
  (`TestRaceMapBigKeyInsert`, `BigValInsert`; the array theory compares
  64,000-bit elements). `TestRaceNestedArrayCopy` copies a 16 MB array
  and fails without the race check too.
- 2,047 goroutines (`TestNoRaceDeferAtomicStore`): the memory model's
  constraints.

## 11. After a race

The Go specification says nothing about races; the memory model (GoMem)
does. An implementation may report a race and halt. If it does not, a read
of a word-sized or smaller location observes some write that precedes it
or is concurrent with it. A read of a larger value may observe a torn
value, which can lead to arbitrary memory corruption. Our encoding never
tears values. A property proven after a race would then only hold if
nothing was corrupted, which is a quiet under-approximation.

The data-race assertions are therefore *fatal* properties, as CBMC uses
for undefined behaviour in C (`62f6fcbeb3`). Symex continues past them,
and after the solver has run, proven properties that may be checked after
a refuted fatal property are reported as UNKNOWN. Ending the path at a
race (an assumption after each check) was the alternative. It would
prune the state space, but properties after the race would still say
SUCCESS, proven on race-free paths only.

The computation of what follows a refuted fatal property
(`goto-checker/fatal_assertions.cpp`) missed code in two cases, and both
are fixed in general, also for C (`7f13c73974`):

- the code after the call sites of the function holding the property,
  once it returns; and
- the code of other threads, which does not follow the property in the
  control-flow graph: the code of the main goroutine after a `go`
  statement, or a goroutine started earlier. When a fatal property is
  refuted, the computation now also starts from every `START_THREAD`
  instruction. When code runs concurrently with or after the race, at
  least two threads exist, and all such code is reachable from some
  `START_THREAD`. Only code that runs before the first goroutine starts
  keeps its status.

The properties that say the check is incomplete ("data race check
incomplete: ...", "shadow memory does not resolve the accessed object")
are not fatal, as they do not say a race happened. A racy harness now
reports the race and UNKNOWN for nearly every other property;
`regression/go/race-fatal1` shows this.

## 12. Unwinding, precision, and run K4

**Inconclusive results from unwinding.** Run J had 26 harnesses that
failed an unwinding assertion. Grouped by the loop that failed:

| Loop | Harnesses | Now |
|---|---|---|
| Spin-waits, such as `for atomic.LoadInt32(&s) != 1 { runtime.Gosched() }` | 9 | an await: at most one iteration that continues the loop, then an assumption that the condition fails (`1c1f873a3a`). An iteration that continues writes nothing other goroutines can observe (the condition is read-only, or a failing compare-and-swap; the body calls only `runtime.Gosched` and `time.Sleep`), so removing such iterations keeps adjacent accesses adjacent; the one kept iteration covers the checks of any of them |
| `for range s {}` | 3 | no loop (`fe61650b6a`) |
| `copy` and `append` of elements with pointers, one by one | 5 | by `__CPROVER_array_copy` (`386e385b85`), which keeps pointers since the element-wise lowering of section 10 |
| comparisons with `"sync: negative WaitGroup counter"` (`rt.StringEqual`) | 2 | comparisons with constants of at most 64 bytes, also through interfaces, compare the length and each byte (`7deb1e8c85`). Comparing arbitrary strings as arrays of a common symbolic length (`__CPROVER_array_equal`, with a witness of a difference) needs no loop either, but made encoding/json from source 40 times slower |
| loops of fixed counts above the bound (4 to 1,000,000 iterations, 32 goroutines) | 7 | unchanged: they need a larger bound |

**Precision.**

- `copy` accesses the elements it copies, not the whole objects
  (`1141d7505b`): range markers `go::$race_read_range` and
  `go::$race_write_range`, flagged as an array of unsigned chars of
  symbolic size. Copies of map entries keep no markers (`e1e7153822`),
  as their accesses are of the map's header. This needed two fixes in
  CBMC itself: a byte update of symbolic size into an array of elements
  wider than a byte left its last element unchanged (`9ed1698060`, also
  in the 6.x releases), and symex failed on a set_field of symbolic size
  whose value depends on the path (`1b2c77393c`).
- A failed symbol in a value set makes shadow memory incomplete only if
  the pointer points to it (`05bd0f67ed`): value sets merge paths, so a
  pointer that is assigned wherever it is used still has one.
- Objects that a model's atomic section allocates (the value of a
  run-time error, with `recover`) are not shared before the section ends,
  and are not announced (`7d36963797`): their pointers are not assigned
  where the section's accesses are announced.

**Run K4 on the whole oracle, `--unwind 4`** (build `592e2a12a2`, the
map harnesses rerun with `e1e7153822`):

| | found / clean | incomplete | unwind | error | timeout | silent / false |
|---|---|---|---|---|---|---|
| 224 racy tests | 208 (run J: 203) | 3 | 1 | 3 | 6 | 3* |
| 117 race-free tests | 99 (run J: 79) | 2 | 5 | 1 | 10 | 0 (run J: 1) |

\* As in run J, invalid under the stub `testing` package.

The oracle took 37,580 s in total (run J: 37,535 s).

**Remaining:**

- Observations that do not synchronise (`TestRaceChanSendLen`,
  `RecvLen`, `SendSend`, `TestNoRaceChanCloseLen`): the check reports
  them as incomplete. Letting such an observation (len of a channel, a
  select's default case, a failing TryLock) return any value it could
  return in some interleaving would remove the order it imposes, and so
  find these races, but also admits behaviours the program does not have
  for its other properties.
- `TestNoRaceProducerConsumerUnbuffered`: values that cross an
  unbuffered channel have pointers whose value sets are unknown (it timed
  out in run J).
- Timeouts: symex itself is slow on goroutines that loop over `select`
  (`TestNoRaceSelect4`: 187 s of symex without the check, more than 600 s
  with it).
- The errors of section 10 (very large values, 2,047 goroutines).


## 13. Symex time and very large values

**Symex time.** Five changes to goto-symex and util (`irept::compare`
of shared data, guards at the end of atomic sections, guard merging when
the equation shares expressions, symbol-table suffixes; for the first and
the last, `go-frontend` now has `py`'s equivalent commits, see
`go-upstreaming.md`) bring the symex time of `TestNoRaceSelect4` at
`--unwind 3` from 199 s to 6.6 s without the race check, and from 479 s
to 25 s with it (build `fe61650b6a` against `a077adf29b`); at
`--unwind 4`, with the check, from 778 s to 552 s. Rerun
with a timeout of 1,800 s, the 16 harnesses that timed out in K4 or ran
out of their bound gave:

| | Now | Build before the changes |
|---|---|---|
| `rwmutex.TestNoRaceRWMutexMultipleReaders` | clean, 1,318 s | timeout |
| `rwmutex.TestRaceRWMutexMultipleReaders` | race, 1,703 s | timeout |
| `sync.TestRaceAfterFunc3` | race, 1,488 s | race, 1,185 s |
| `mutex.TestNoRaceMutexPureHappensBefore` | unwind | unwind |
| 12 others | timeout | not run |

**Very large values.** Three changes, none specific to Go or to the race
check, remove the exponential cost of nested small arrays such as the
16 MB `[2][2]...[2]Point` (20 levels) of `TestRaceNestedArrayCopy`:

| Change | 2^20-element copy in C, without threads |
|---|---|
| The zero initializer flattens an array only if the elements that flattening copies, those of nested arrays included, are at most 1,000 (`0bd7255060`) | 106 s to 2.5 s with `--no-array-field-sensitivity` |
| Field sensitivity divides an array only if its elements have at most 64² fields together (`34ce0a3bf3`) | out of memory (8 GB) to 18 s |
| Value sets skip array elements that equal the previous one (`a077adf29b`) | 18 s to 5.6 s |

The profiling suite is unchanged by them (7.20 s of symex before, 7.23 s
after).

With the race check, the harnesses with large values still fail:

| Harness | K4 | Now |
|---|---|---|
| `TestRaceNestedArrayCopy` | out of memory after 93 s | out of memory after 1,389 s |
| `TestRaceMapBigKeyInsert` | error | out of memory (12 GB) in the SAT solver's preprocessing; race found in 514 s with `--no-sat-preprocessor` (36.7 million variables, 104 million clauses) |
| `TestRaceMapBigValInsert` | error | timeout (1,800 s) |
| `BigKeyAccess1`, `2`, `Delete`, `BigValAccess1`, `2` | race | race (same formulas) |

The cause is the encoding of shared objects under the memory model, not
the size of any one expression: each shared read of an object is a fresh
SSA symbol that equals one of the writes it may read from, and each such
equality covers the whole object. Without the race check,
`TestRaceMapBigKeyInsert` has 2,442 steps and 3 million variables. With
it, the flags of each access are read and written inside atomic sections,
so the 64,000-bit `[1000]*int` key and its shadow memory (typed as the
object, one byte of flag per byte) take part in many more such
equalities: 38,929 steps and 36.7 million variables. Making the
object-level flags (`OW`, `OR`, `RW`, `RR`) one byte per object removed
only 2.5% of the variables, and shadow memory as a flat array of bytes
did not change them; neither is committed.

## 14. Options for large values

Section 13 left three harnesses failing. Measuring where their variables
and time go, rather than the size of their expressions, found four
independent causes. Each was tried behind an environment switch (local
tag `exp/go-race-large-values`, commit `3ee4f040c2`). The fixes for
causes 1, 2 and 4 are now committed; see the status at the end of this
section.

**Cause 1: writes that nothing reads are memory-model events.** Every
shared write gets a clock, a program-order constraint, and write-
serialization constraints against the other threads' writes to the same
address, even if no event reads that address. With field sensitivity, a
whole-object write is one event per field: in a 16 KB `[2]...[2]Point`
copy under the race check, 10,233 of 10,733 shared writes are to fields
that no event reads. Such a write cannot change what any read observes:
given an order of the other events, it can be placed right after its
predecessor in its thread (or in its atomic section), and nothing orders
it otherwise. Leaving these writes out of the memory model (`MM_PRUNE`):

| | Without | With |
|---|---|---|
| 16 KB nested copy, race check | 947,631 variables, no result in 1,500 s | 408,566 variables, 1 s of solving |
| Whole oracle, 310 harnesses whose verdict both runs agree on | 23,086 s | 6,916 s (all three switches; `MM_PRUNE` alone gives nearly all of it) |
| 16 harnesses (8 with the largest gains, 8 at random) | 2,541 s | 740 s (`MM_PRUNE` only) |
| `cbmc-concurrency`, Go and shadow-memory regression suites | pass | pass |
| Profiling suite, concurrency benchmarks | | unchanged (up to 3% fewer steps) |

No verdict of the oracle changes (runs K9 and K8, same build). This is
not specific to Go or to the race check.

**Cause 2: shadow memory repeats symbolic execution.** Shadow memory is
typed as the object it shadows, so a map header's shadow has a pointer
field `keys`; set_field writes flag bytes into it, its value set grows,
and the shared-value summary repeats symbolic execution. In the repeated
run, the goroutine starts with the summary's values, which include the
keys array it allocates later itself. Its search loop then reads that
array at indices 0 to 3, and the array theory instantiates 64,000-bit
elements for five indices instead of one. Leaving shadow memory out of
the summary (`SV_NOSM`; shadow values are never dereferenced) removes
the repetition. The repeated run's assumption that a thread may read its
own later writes is a separate imprecision, not addressed.

**Cause 3: shadow memory of dynamic arrays has the elements' width.** The
shadow of `keys` (an array of symbolic size) is an array of
`[1000]*int`, so each index of it costs 64,000 bits in the array theory.
An array of bytes instead (`SM_A`) has 8-bit elements. Together with
`SV_NOSM`, a standalone `map[[1000]*int]int` race goes from 36.7 million
to 4.5 million variables. Bytes do not help objects of constant size:
there, field sensitivity divides the typed shadow, and a byte array of
16 KB was slower (`SM_B`). Object-level flags (`OW`, `OR`, `RW`, `RR`)
of one byte per object (`SM_OBJ`) changed little once `MM_PRUNE` drops
the unread fields.

**Cause 4: arrays of constant size are always bit vectors.** `cbmc`
defaults to `--arrays-uf auto`, but the solver factory maps only `never`
and `always`, so `auto` behaves as `never` (also on `develop`): every
array of constant size, 16 MB included, becomes a bit vector, and every
equality between two versions of it (each shared read has some) costs
its full width. Using the array theory for arrays wider than 1,000 bits
(`ARRAYS_AUTO`, which also stops allocating literals for such arrays):

| | Before (run K9: 8 GB, 600 s) | With `ARRAYS_AUTO` and the other switches (14 GB, 1,800 s) |
|---|---|---|
| `[1<<20]Point` (16 MB, one dimension) copied while a goroutine writes it | out of memory (8 GB) | race in 0.5 s of solving, 97,000 variables |
| `BigKeyAccess1`, `2`, `Delete` | 380 to 451 s | 1 to 2 s |
| `BigKeyInsert` | out of memory | race in 6 s |
| `BigValAccess1`, `2`, `BigValInsert` | 122 s, 123 s, out of memory | invariant failure: a struct with a large array member |
| `TestRaceNestedArrayCopy` | timeout | error after 1,748 s |
| `regression/cbmc` | pass | 3 of 1,191 fail on invariants (a member of a member as an array, and the width of the array's literals) |

The array theory represents nested arrays as arrays of bit vectors, so
`[2][2]...[2]Point` still costs the width of each sub-array per index.
Linearizing nested arrays of constant size (an index `a[i][j]` as
`a'[i*n + j]`) is what `TestRaceNestedArrayCopy` additionally needs.

**Also tried:**

- SMT back ends on the `map[[1000]*int]int` race: Z3 ran out of memory
  at 23 GB, Bitwuzla answered unknown (it does not fully support
  equalities over constant arrays), cvc5 rejected the input.
- CaDiCaL instead of MiniSat: faster on the 16 KB nested copy (546 s
  against more than 1,500 s for the first call), slower on smaller ones
  (7 s against 2 s), and no better on the map race.
- MiniSat's preprocessing runs out of memory on formulas of about 100
  million clauses; `--no-sat-preprocessor` let `BigValInsert` finish in
  430 s and `BigKeyInsert` in 514 s. Causes 2 and 3 shrink these
  formulas instead.

**Status.**

- Cause 1 is fixed by `f486378358`: writes to addresses that no event
  reads are no events of the memory model, and traces keep them in their
  place (`regression/cbmc-concurrency/unread-shared-writes1`).
- Cause 2 is fixed by `bce725921a`: `is_shared_object` excludes shadow
  memory (`regression/go/race-map-insert1`).
- Cause 3 is not fixed. Bytes help the race check, which flags at most 64
  bytes per byte and larger accesses at the object, but hurt other users
  of shadow memory: a C program that sets the field of a whole 1,024-byte
  element of a malloc'd array, at a symbolic index, needs 1,024 updates
  of a byte array instead of one of an element. With `long` elements it
  ran out of memory (8 GB) instead of taking 137 s; with pointer elements
  it took 96 s and 17.9 million variables instead of 0.4 s. After the two
  fixes, bytes changed only the two insertion harnesses
  (`BigKeyInsert`: timeout at 1,200 s to a race in 1,092 s;
  `BigValInsert`: error to timeout).
- Cause 4 is fixed by `05551c420c` and `5182a8a177`: `--arrays-uf auto`
  (the default) puts arrays of constant size wider than 16,384 bits in
  the array theory. The invariant failures of `ARRAYS_AUTO` came from
  such arrays inside bit vectors (members of structs, byte extracts);
  these now keep their bits, and the theory reads their elements from
  them. Every test of `regression/cbmc`, `cbmc-cpp`, `cbmc-library`,
  `cbmc-concurrency` and `cbmc-shadow-memory` gives the same result on
  every property with and without `--arrays-uf-never`
  (`regression/cbmc/arrays-uf-auto1`). A threshold of 1,000 bits made
  `address_space_size_limit3` (a 1,024-bit array accessed through many
  pointers) 2.7 times slower.

Run AUTO4, the whole oracle with `5182a8a177` (8 GB, 600 s, `--unwind
4`), against run K14 (the build before): the same verdicts, except
`BigKeyDelete` (timeout to a race in 37 s) and `BigKeyInsert` (timeout to
out of memory, also with 24 GB); `BigKeyAccess1` and `2` take 35 s
instead of 542 s, `BigValAccess1` and `2` 2 to 3 s instead of 170 s; the
309 harnesses with the same conclusive verdict took 4,138 s instead of
5,564 s; all 341 took 15,259 s instead of 17,772 s.

Before cause 4 was fixed, `BigKeyDelete` (14,041 steps, 1.84 million
variables) spent 510 s in MiniSat; the memory model's constraints were
6.0 of the 6.4 million characters of the formula, 5.5 million of them on
shadow memory, and the race check's atomic sections around the map
header's flags gave 625 to 900 read-from choices each. CaDiCaL instead
of MiniSat (24 oracle harnesses) was no better: `BigKeyAccess1` and `2`
timed out instead of taking 542 s, and `TestNoRaceHeapReallocation` and
`TestRaceWaitGroupReuse` ran out of memory.

Run K10, the whole oracle with `bce725921a` (8 GB, 600 s), against run
K9 (the build before these fixes, same limits): no verdict changed apart
from `BigKeyInsert` (error to timeout) and
`TestNoRaceMutexPureHappensBefore` (timeout to unwind, after 306 s); the
310 harnesses with the same conclusive verdict took 7,245 s instead of
23,086 s; all 341 took 18,905 s instead of 35,832 s.

## 15. Observations that do not synchronise

`len(c)` of a channel, a `select`'s default case and a failing `TryLock`
observe another goroutine's state without a happens-before edge, so
what a goroutine does after them races with what the other goroutine
did before the change it observed. The adjacency check cannot see such
races: the observation returns the current state, which orders the
goroutine's later accesses after the change. Section 9 turns this into a
failing "data race check incomplete" property.

Experiment (tag `exp/go-race-observe-any`, switch `GO_RACE_OBSERVE`
under `--go-race-check`): observations whose results do not depend on
the state they observe. `len(c)` is any value in [0, `cap(c)`], the
default case may be chosen although a case can proceed, and the
`TryLock`s may fail although the lock is free; the incomplete property
is not needed then. Results:

| | Without (run K15) | With (run K15B) |
|---|---|---|
| `TestNoRaceChanCloseLen` | incomplete | no race |
| `TestRaceChanRecvLen`, `TestRaceChanSendLen` | incomplete | race |
| `TestRaceChanSendSend` | incomplete, 29 s | race, 17 s |
| the other 337 harnesses | | same verdicts |
| 308 harnesses conclusive in both | 4,920 s | 4,871 s |

(`TestNoRaceProducerConsumerUnbuffered` stays incomplete: its cause is
the unknown value sets of pointers crossing an unbuffered channel.)

The oracle has no program whose own operations determine what it
observes, but such programs get wrong results with the switch:

- `c <- 1` followed by `len(c) == 1` in the same goroutine, a `select`
  on an empty buffered channel whose send case must be taken, and
  `TryLock` of a mutex that no other goroutine uses: each such assertion
  fails with the switch, and holds without it (and in every real run).
- A false race: `c <- 1; if len(c) == 0 { x = 2 }` in main while
  another goroutine writes `x` reports a race on `x`; `go run -race` and
  the check without the switch report none.

So the switch over-approximates for every property, race properties
included: a race it reports may be spurious, while one it does not
report is not one.

Decision: the switch is now the option `--go-race-observations` (which
implies `--go-race-check`), documented as possibly reporting spurious
failures and races; `--go-race-check` alone keeps the incomplete
property. Tests: `regression/go/race-observations1` (the race that only
the option finds) and `race-observations2` (assertions that hold in every
run and fail with the option).

Run K16 (build `06c265d3c2`: the one-shot timer fix `93eb57dde2`, the
models of `os/exec`, `unicode`, `net/http`'s requests and `GODEBUG`, and
the phi-assignment fix `ba052d6d5b`), against K15: the same verdicts,
except `sync.TestRaceAfterFunc3`, which finds its race in 78 s instead of
timing out; `TestNoRaceAfterFunc3` and `TestNoRaceAfterFunc2` take 4 s and
3 s instead of 42 s and 25 s; the 308 harnesses with the same conclusive
verdict take 4,775 s instead of 4,920 s.

Run K17 (the deadlock check of the final state, `6c2cac9fc4` and the
goto-symex changes before it), against K16: the same verdicts, except
five harnesses that timed out: `mop.TestNoRaceHeapReallocation`,
`rwmutex.TestNoRaceRWMutexMultipleReaders`, `sync.TestNoRaceAfterFunc1`
and `waitgroup.TestNoRaceWaitGroupMultipleWait3` find no race in 330 to
370 s, and `chan.TestNoRaceCloseHappensBeforeRead` is incomplete (227 s).
The 309 harnesses with the same conclusive verdict take 3,938 s instead
of 4,853 s (`sync.TestRaceCond` 208 s to 78 s, `select.TestRaceSelect1`
118 s to 47 s, `sync.TestRaceAfterFunc3` 78 s to 24 s); none is more than
20 s slower. Totals: race 209, norace 104, TIMEOUT 12, UNWIND 7,
INCOMPLETE 6, ERROR 3.

## 16. The check in the memory model (`--data-race-check`)

Status: committed (`46ad19bdbe`, `388f8c6a32`, `dd9a25c2d6`,
`e51cdae5c9`, then `80f9d48e30`, `ce9e639b74`, `92b1a92479`,
`2511dcd19c`, `d1af672391`, `9d64406da7` for the gaps below, and
`004eb4fb75`, `30acb7dead`, `215a1d4a18`, `2436e981e0` for those after
MM7, `c964569fec` for arrays of structs, `825428f5fb` and `e04a555ac8`
for atomic accesses); `--go-race-check` uses it since `9d64406da7`, and
the instrumentation of sections 1 to 15 was removed after MM10.

**Encoding.** The memory model orders all events of the equation by
clocks. For each event, a fresh symbol holds the clock of the last
synchronising event of its thread before it (the thread's spawn for its
first events) and of the first one after it; synchronising events are the
accesses in atomic sections (not the ones symex adds around assignments
of several fields), atomic accesses (below; `_Atomic`, Go's channel
headers) and spawns. Two conflicting accesses of distinct threads,
at least one plain, race if each one's interval begins before the other's
ends: then no chain of program order and synchronising events orders
them, which is GoMem's (and C11's) happens-before, given that every
synchronisation of the models is an order of synchronising events. A
property per pair of sites fails if the two accesses may race, and names
the other access ("data race on x with the write in f line 7"). Nothing is instrumented, there are no flags and no shadow memory:
the formula gains the bounds (linear in the events) and a few clock
comparisons per pair of conflicting accesses, and keeps the writes that no
read observes as events.

**Accesses that happen.** Symex records with each shared read and write
an access condition: the conditions of enclosing conditional expressions
(a dereference with several objects), of the evaluated operands of `&&`
and `||`, and the equality of a symbolic index with an element's index;
the value that an update keeps (`a WITH [i:=e]`, a guarded assignment,
the fields an assignment does not change) is no access. Reads whose values
are not used (`_ = x`) are recorded. Without these, about 60 harnesses had
false or missed races.

**Atomic accesses** (2026-12-02). C11 decides per access whether it is
atomic (5.1.2.4: a race needs two conflicting actions, at least one not
atomic): an access is atomic if its lvalue, as the program writes it, is
of an atomic type (6.2.6.1p9, 6.3.2.1p2), or is a member or element of an
atomic object (accessing a member of an atomic struct is undefined,
6.5.2.3p5; the check takes it for atomic, as Go's channel headers need).
The check took every access of an object of atomic type for an atomic one,
and so missed the race of a plain write through a pointer that is not to
an atomic type (`*(int *)&flag = 2` of `_Atomic int flag`;
`regression/cbmc-concurrency/data_race19`), of a struct with an atomic
member read or written as a whole (`data_race21`, `22`), of the bytes of
an atomic object (`memset`, `memcpy`: `data_race23`, `25`), and of a member
of an atomic struct through a pointer to its type without the qualifier
(`data_race24`).

Symex knows the program's lvalue of each access; the equation only has the
objects, and the types of its expressions may lack the qualifier: it is a
comment, which equality ignores, and the equation shares equal types
(`symex_target_equationt::merge_ireps`), so that the type of `stats.hits`
(`_Atomic unsigned hits`) became that of a plain `unsigned` variable, and
the check reported a false race (`norace_atomic_field1`; also for objects
that threads reach through pointers, `norace_atomic_field2`, `data_race27`).
So symex decides whether each shared read and write is atomic
(`SSA_stept::atomic_access`, `goto_symex_statet::race_atomic_access`), and
the memory model uses that. Symex first notes, per instruction, the
accesses that are atomic, or not, other than the declared types of their
objects say (`goto_symex_statet::race_views`, `race_access.h`): for an
lvalue whose root is a symbol, an aggregate with an atomic part, or a
member of a union (an access of a member accesses the whole union: in the
equation, the union and all its members; the C front-end makes a member
of a union a byte extract of the union; `data_race26`,
`norace_atomic_union1`); through a pointer, when symex resolves the
dereference (`goto_symext::note_race_dereference` compares the type of the
lvalue, which `note_race_accesses` annotates on the dereference first,
with the declared types of each object that the pointer may point to); and
the pointers of the array builtins of CPROVER's C library (`memset`,
`memcpy`), which `process_array_expr` dereferences. The other accesses are
atomic if the symbol table declares the part of the object atomic, or one
that contains it (following the path of members and elements from the
symbol's type), or, for an object that field sensitivity does not divide (a
large array), all its parts (else the view of an atomic element tells).

A view makes all accesses of its part in the instruction atomic, also those
that no view notes because the declared types tell. So symex notes an
atomic access only where the declared types make the accessed part atomic
(the view extends this to the other members of a union, or to the array
that is not divided, whose plain accesses are all noted, too): an access
through an atomic lvalue of an object that is not declared atomic
(`*(_Atomic int *)&x` of `int x`) stays plain, which is the answer for
every conforming implementation (C11 6.2.5p27; `data_race_atomic_cast1`;
`--thread-modular` answers so too since `thread-modular-race-atomic-cast1`). Noting it as atomic would hide the race of a plain read of `x`
in the same instruction (`data_race29`; likewise for a plain member of an
array of structs that is not divided, `data_race30`).

All this is outside the program's atomic sections: their accesses
synchronise whatever the types of their lvalues (`norace_atomic_section1`),
as do CPROVER's C11 and GCC atomic builtins, which are such sections
(`norace_atomic_builtins1`). An instruction that accesses an object through
both kinds of lvalues makes all its accesses of the object (of the kind)
plain, which over-approximates (`norace_atomic_mixed1`, KNOWNBUG). Without
the race check, or without atomic types in the symbol table, nothing is
noted, and all accesses outside atomic sections are plain (also through a
cast to a pointer to an atomic type in a program that declares no atomic
type: `data_race_atomic_cast2`).

*Why in symex, not before it.* The alternative was a pass over the GOTO
program that adds `__CPROVER_race_read/_write(&lvalue)` before each access
through a pointer to a type that is not atomic. That adds an access beside
the real one, which stays an atomic event: it bounds the intervals of the
thread's other events, and a race with an access that must read the value
it writes (the other thread's read follows it) falls outside the added
access's interval (the interval ends at the real access). Adding accesses
before and after the real one would cover its interval but double the
events (and constraints) of such accesses, and the pass would need to know
statically which instructions are in atomic sections (also in functions
that atomic sections call). In symex, the events of the accesses are
marked themselves, at no cost for accesses whose objects' types tell.

**Go.** Channel headers are atomic; the instructions of the models of
`sync` and `sync/atomic` are no accesses outside their atomic sections
(as for `--go-race-check`); `rt.RaceRead`/`RaceWrite` become
`__CPROVER_race_read`/`_write`, plain accesses also of atomic objects;
close writes and send reads a location of the channel's own, as gc's
race detector (`runtime/chan.go`). The C library's `pthread_join`, thread
exit and unlocks are atomic sections.

**Results** (run MM5 against K17, `--unwind 4`, 8 GB, 600 s, 6 jobs): the
313 harnesses with the same conclusive verdict take 829 s instead of
5,312 s (6.4 times faster); the whole oracle 4,283 s instead of 13,972 s.
Verdicts: race 213 (K17: 209), norace 110 (104), TIMEOUT 3 (12),
INCOMPLETE 0 (6), UNWIND 13 (7), ERROR 2 (3). No false race. Missed:
`TestRaceChanSendSend` (K17: incomplete, an observation) and
`TestRaceRangeFuncIterator` (also K17). Seven harnesses that timed out
finish (four races, three without); six that K17 found incomplete or
timed out on fail an unwinding assertion instead (`--unwind 4` is too
small for them). Per harness (`--unwind 4`): `TestRaceCond` 72 s to 2 s,
`TestNoRaceCond` 31 s to 1 s, `TestNoRaceSelectMutex` 49 s to 7 s, and
`TestRaceWaitGroupAsMutex` 22 s to 3 s; with `--go-race-check`, 80 to 85%
of the shared events of these were the flags in shadow memory.

**Gaps of the spike, and how they were closed.**

* Observations that do not synchronise (`len` of a channel, a select's
  default case, a failing `TryLock`; section 15). The builtin
  `__CPROVER_atomic_observe(cond)` marks the enclosing atomic section as
  observing when `cond` holds: its events then synchronise under `¬cond`
  only. They race with plain accesses, but never count as the plain side
  of a pair (else the lock word of a failing `TryLock` would race with
  the holder's unlock). `len(ch)` reads the channel in an
  atomic section of its own that always observes; the default case of a
  select observes when chosen; the `sync` models call
  `rt.AtomicObserve(!ok)` in `TryLock`, `TryRLock` and `RWMutex.TryLock`.
* Maps as a whole (gc's "concurrent map read and map write"): the map
  header has a ghost byte that lookups, range and `len(m)` read, and
  inserts, deletes and clear write, as for channels.
* The partner of a race: one property per pair of sites names it. One
  property per site with a step per partner does not work: a step whose
  condition is constant true makes the property PASS, and ignored steps
  break the selection of the trace.
* Accesses without a location (of the models) are reported at the last
  located instruction of their thread.
* Races are fatal (section 11): `fatal_assertions` treats a refuted
  data-race property of the memory model as a fatal location, and the
  memory model's properties that PASS at instructions reached from one
  become UNKNOWN.
* A `byte_extract` from an array (Go's `copy` and sub-slices) accessed all
  elements; field sensitivity and renaming now add to element i's access
  context that its bytes overlap the extracted ones
  (`regression/go/race-copy-range1`).

**Results after closing the gaps** (run MM6, otherwise as MM5): no false
race. Against MM5, three verdicts change, all to the expected race:
`TestRaceChanSendSend`, `TestRaceChanRecvLen` and `TestRaceChanSendLen`
(the last two failed an unwinding assertion before); the 338 others take
4,336 s instead of 4,279 s. Against K17 (the instrumentation), the same
verdict on 323 harnesses; of the other 18, MM6 decides 12 correctly that
K17 did not (timeout or incomplete), and neither decides 6. The 321
harnesses with the same verdict and no timeout take 990 s instead of
6,142 s; the whole oracle 4,341 s instead of 13,972 s. Verdicts: race 216
(K17: 209), norace 109 (104), TIMEOUT 3 (12), INCOMPLETE 0 (6), UNWIND 11
(7), ERROR 2 (3). Run MM7, after `2511dcd19c`, gives the same verdicts on
all 341 harnesses (968 s for the 321).

**Remaining gaps after MM7, and what became of them.**

* `TestRaceRangeFuncIterator` was no miss. Like `TestNoRaceRangeFuncIterator`,
  it calls `t.Skip` first (Go issue #72925), so nothing runs and no race
  is the right verdict; the oracle takes its expectation from the name.
  Without the `t.Skip`, CBMC reports races in both, and so does
  `go test -race` (go1.27.3): the loop body of a range-over-func loop is
  called from two goroutines at once, which Go's maintainers consider
  racy by design.
* `TestRaceMapBigKeyInsert` ran out of memory (8 GB) in the conversion,
  with or without a race check. The array theory joined an element b[i]
  of a nested array to the class of b, so the map's length, an index of
  the keys array, became an index of every `[1000]*int` key, with
  constraints at it for each literal of 1,000 pointers among the keys. An
  element is now a read of b at i in a class of its own (`004eb4fb75`).
  This also fixes a false failure of upstream's array theory: the
  Ackermann constraints of a nested array are equalities between
  elements, added last, which never got constraints of their own
  (`regression/cbmc/Array_UF24`); the constraints are now added again
  until converting them adds nothing. With `30acb7dead` (an element of
  an array literal at a constant index is its operand), the harness finds
  its race in 31 s.
* `TestRaceNestedArrayCopy` ran out of memory as nested arrays of up to
  16,384 bits were bit vectors, whose equalities cost all their bits for
  every element read of an enclosing array. With nested arrays of more
  than 1,024 bits in the theory (`215a1d4a18`), it finds its race in 19 s
  (a 2 MB copy in C: `regression/cbmc-concurrency/data_race11`).
* `--mm sc` only: no gap. Data races are defined by the language's
  memory model, and without relaxed atomics a program has a race if and
  only if one of its sequentially consistent executions has one (Boehm
  and Adve, PLDI 2008, which the Go memory model follows). CBMC now says
  so when `--data-race-check` comes with `--mm tso` or `pso`
  (`2436e981e0`).

Run MM9 (the build of `de2113f42c`, otherwise as MM5): no false race;
against MM7, `TestRaceMapBigKeyInsert` and `TestRaceNestedArrayCopy`
change from error to race, and the 336 others with the same verdict take
2,437 s instead of 2,380 s (2%: `TestNoRaceWaitGroupReuse2` 432 s to
456 s). Verdicts: race 218, norace 109, TIMEOUT 3, UNWIND 11, ERROR 0.
Against K17 (the instrumentation), the 320 harnesses with the same
verdict and no timeout take 940 s instead of 6,113 s.

**Arrays of structs.** `TestRaceMapBigValInsert` (a map of structs with a
`[1000]*int` member) timed out after MM9: its formula had 16 million
variables and 49 million clauses. The map's values are an array of
structs of symbolic size, which field sensitivity left whole, so the
array theory's elements were whole structs, as bit vectors: each element
that an equality or update relates cost its 64,064 bits (about 250 such
elements). Field sensitivity now divides such an array by member
(`c964569fec`): each member has an array of its own (`array..m`, element
i being member m of element i), `array[i].m` is `array..m[i]`, and an
assignment to the array assigns each member's array, including the byte
updates of whole elements that `copy` and `append` make. The
`[1000]*int` members are then a nested array that the theory represents,
and the harness has 224,000 variables and finds its race in 1 s. As Go's
memory locations are struct fields, accesses of different members are of
different objects (`regression/go/race-struct-members1`, `2`).

Run MM10 (`b0b679ac25`'s build, otherwise as MM5): no false race; against
MM9, `TestRaceMapBigValInsert` changes from timeout to race (2 s), and the
338 others with the same verdict take 2,579 s instead of 2,487 s (the
largest differences, up to 24 s on `TestNoRaceSelect5`, are noise: the
formulas are the same, and a rerun took 247 s on both builds). Verdicts:
race 219, norace 109, TIMEOUT 2, UNWIND 11, ERROR 0.

Run MM11, after the removal of the instrumentation with shadow memory
(`237396a4f1`), gives the same verdict on all 341 harnesses as MM10.

**The 13 undecided harnesses of MM10** (11 fail an unwinding assertion at
`--unwind 4`, 2 time out), with the build of `df1824e3aa` (8 GB):

| Harness | What needs unwinding | With more |
|---|---|---|
| `TestNoRaceForInit` | 10 sends | `--unwind 11`: no race, 217 s |
| `TestRaceSliceRuneToString` | `string(s)` of 10 runes | `--unwind 11`: race, 5 s |
| `TestNoRaceWaitGroupConcurrentAdd` | 4 goroutines | `--unwind 5`: timeout (900 s, also with CaDiCaL or `--refine-concurrency`); 362 s without the deadlock check; with `--isolate-properties`, no race in 133 s |
| `TestNoRaceChanWaitGroup` | 10 goroutines | `--unwind 11`: timeout (1,200 s, also isolated); 200 s without either check |
| `TestRaceIssue5567`, `TestRaceIssue51618` | `hash/crc32`'s table, 256 x 8 iterations at package initialisation | with these bounds (`--unwindset`): the SAT solver runs out of memory |
| `TestNoRaceCloseHappensBeforeRead`, `TestNoRaceIssue60934`, `TestNoRaceTinyAlloc`, `TestNoRaceDeferAtomicStore` | 100 iterations of a goroutine and a select; 32 goroutines; 10^6 iterations; 2^11 goroutines by recursion | out of reach of bounded model checking |
| `TestNoRaceMutexPureHappensBefore` | a spin-wait on a flag under a mutex (`Lock`, then `for !written { Unlock; Sleep; Lock }`), which the spin-wait conversion does not recognise | unbounded |
| `TestRaceCrawl` | recursive goroutines | symex takes 177 s at `--unwind 3` (204 s before `df1824e3aa`, whose hash sets of pointed-to objects removed the largest cost); timeout |
| `TestNoRaceSelect4` | a goroutine serving a select loop | `--unwind 2`: no race, 53 s; `--unwind 3`: timeout |

The deadlock and race checks together are what makes the two
synchronisation harnesses hard; each alone, or isolated properties, is
much cheaper.

**Effect on C programs** of `004eb4fb75`, `30acb7dead`, `215a1d4a18` and
`c964569fec` (arrays): 802 SV-COMP tasks (unreach-call, no-overflow and
valid-memsafety of array-*, heap-manipulation, list-properties, memsafety,
forester-heap, pthread, pthread-ext and ldv-sets; `--unwind 6`, 120 s,
6 GB), the build of MM7 against that of MM11. The 785 tasks with the same
outcome took 792 s and 791 s; 6 changed, all in `array-patterns`
(`array13` to `array16`, `array21`, `array24`, a two-dimensional VLA): out
of memory after 24 s before, timeout after 120 s now. Without limits,
`array13` has 8.9 million variables instead of 18.9 million and is proved
in 361 s, where the build of MM7 had not finished after 900 s. The
profiling suite (`scripts/profile_cbmc.py --auto --auto-large
--auto-concurrency --runs 3`) shows symex times 0 to 3% higher than
before on 15 of its 16 benchmarks (0.4% lower on the other).

**Elements of arrays that field sensitivity does not divide**
(2026-12-01). An array of more than `--max-field-sensitivity-array-size`
elements (64), or of symbolic size, is one object of the equation: its
accesses were events of the whole array, so that writes of different
elements by two threads raced (SV-COMP's `26_stack_cas`, whose threads
write the cells they allocated in a `memory` array of 65 elements,
expected to be race-free: a false race at `--unwind 2`;
`regression/cbmc-concurrency/data_race12`). With the race check, each
access of an element (`a[i]`, and the update `a WITH [i:=e]` of an
assignment to it) records its index (`SSA_stept::access_index`, nil for an
access of the whole object), and two accesses that both have one race only
if the indices are equal. An atomic section, whose events are per object,
keeps an index only if all its accesses of the object have it (symex makes
each assignment to an element such a section). Not divided further: a
section that accesses several elements (`data_race17`), and the inner
indices of multi-dimensional arrays (`data_race18`, the row only), both
KNOWNBUG; byte extracts and updates are accesses of the whole object.
Without the race check nothing changes (the indices are not recorded, and
the equations are the same).

**Still open.** Objects are named as symex names them
(`symex_dynamic::dynamic_object$1..len`), and the trace of a race is the
trace of the execution, without marking the two accesses. A `memcpy` of a
whole array of such structs in C goes through a byte array, which costs
all its bytes (before as after).

**diffblue/cbmc#7483** ("Partial-order concurrency: permit data races",
unmerged, 2023) also puts the check in the memory model, differently: it
drops the write-serialisation constraints between writes of which one is
not atomic (a data race has no semantics), and a race would be two
conflicting events with equal clocks; its assertions were disabled. Equal
clocks can be assigned to two events only if no chain of constraints
orders them, including those of plain accesses (an execution that reads a
plain flag orders what follows), so it is adjacency in an SC execution
rather than happens-before. It contributed the atomic sections of
`pthread_join` and thread exit. The check here keeps CBMC's semantics of
racy programs, and needs the access conditions above, which #7483 does
not address.
