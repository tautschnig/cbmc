# A static data-race analysis as a pre-pass of the data-race check

Status: implemented (`--static-race-check`, opt-in). Origin: spike B of
`thread-modular-race-check.md` (section 12; local tag
`exp/static-race-spike`). Code: `src/goto-instrument/static_race_*`,
`src/cbmc/cbmc_parse_options.cpp`, the C front end's records of dropped
constructs (`src/ansi-c/ansi_c_parse_tree.h`). Tests:
`regression/cbmc-concurrency/static-race-*`,
`regression/cbmc/dropped_construct1`.

## 1. Purpose

CBMC's bounded data-race check (`--data-race-check`, the memory model's)
proves race freedom only where the unwinding is complete, which programs
that create threads in loops never are. Race mode (`--data-race-check`
with `--thread-modular-infer`) proves it for any number of threads, at the
cost of thread-modular verification (seconds to minutes per program). A
static analysis in the style of Goblint (locksets, thread ids, thread
creation and joins) decides many such programs in a fraction of a second;
it answers "race-free" or "unknown", never "racy". As a pre-pass, its
proof replaces the data-race check; without a proof nothing changes.

## 2. Interface and semantics

`--static-race-check`, valid only with `--data-race-check` (a usage error
otherwise). One principle: a static proof discharges exactly the
data-race properties.

- The analysis runs first in `cbmc_parse_optionst::process_goto_program`,
  on the program as the front end made it (before `remove_asm`, the
  thread-modular pass and `link_to_library`).
- On a proof: the property `[static-race.1] no data race (static
  analysis)` is added (an assertion of `true` at the start of the entry
  point, property class `data-race`) and reported as SUCCESS; the
  data-race instrumentation is skipped: the memory model's check
  (`data-race-check` off), or, with `--thread-modular(-infer)`, race mode
  (`thread-modular-race-check` off), which falls back to the normal
  modular mode. Every other property is verified as without
  `--data-race-check`.
- If no other property remains, verification ends after the analysis
  with one property and VERIFICATION SUCCESSFUL (exit 0); the
  instrumentation that only serves other properties (the thread-modular
  mode, the candidate invariants of `--loop-invariant-candidates` and
  `--function-contract-candidates`) does not run.
- Other properties (`static_race_other_properties`, decided on the
  program before any instrumentation, conservatively): the program's
  assertions that the options keep (`--no-assertions`,
  `--no-built-in-assertions`; error labels always), the checks that any
  option `*-check` enables (other than the data-race options),
  `--error-label`, the program's `#pragma CPROVER check enable`, the
  property of each call through a function pointer (added by
  function-pointer removal), contracts that the user gave (`--dfcc`,
  `--apply-loop-contracts`, enforced or replaced contracts, the program's
  own loop contracts), lock invariants, `--malloc-fail-assert`,
  `--string-abstraction`, coverage goals, any property of programs whose
  functions are not all C, `--deadlock-check` and `--malloc-fail-assert`
  (recorded in the configuration), a selection of properties
  (`--property`, `--claim`), and the outputs of verification
  (`--graphml-witness`, `--symex-coverage-report`,
  `--write-solver-stats-to`). Also the properties that are not in the
  model yet when the analysis runs: the assertions of CBMC's library
  models (for example `pthread_mutex_unlock`'s "must hold lock upon
  unlock"), unless `--no-built-in-assertions`, and the unwinding
  assertions, unless they are off (`--no-unwinding-assertions`, or
  `--no-standard-checks` without `--unwinding-assertions`). No property
  that cbmc would check is skipped: the user decided (2026-12-03) that
  soundness rules out skipping properties, also those of the library
  models; before, these two kinds were not counted, so a proof ended
  verification without checking them (tests `static-race-proof2`,
  `static-race-modular4`).
- The analysis does not run (a warning) with `--no-assumptions` or
  `--nondet-static`, which change the program after it (the assumptions
  of the C library's models of locks and joins; the initial values), or
  with a rounding mode other than to nearest (`--round-to-zero` and the
  like: the analysis folds floating-point constants rounded to nearest).
- Without a proof, everything proceeds exactly as without the option. The
  reasons (unresolved constructs, unprotected pairs) are printed as status
  messages (the first 20; all at `--verbosity 10`), not as properties: an
  unknown is no race.
- The default stays off; whether it becomes the default is the user's
  decision, from data.
- `--no-built-in-assertions` removes every assertion that is not the
  user's, also the checks of race mode and of the normal modular mode
  (and of the candidates' contracts): with them gone, race mode proved a
  racy program. cbmc rejects the option with `--thread-modular(-infer)`,
  `--loop-invariant-candidates` and `--function-contract-candidates`
  (`01015dc0cf`) after the analysis, which turns these options off when
  it proves race freedom and nothing else is to be verified: the early end
  with `--no-built-in-assertions` still works, but where the analysis does
  not prove race freedom, the run stops with a usage error rather than
  running race mode without its checks.

## 3. The analysis

All in `static_race_analysis.cpp`. Phases:

1. **Points-to** (flow- and context-insensitive, Andersen style, over the
   program's functions). A target is an object and a byte offset, or an
   unknown offset (the whole object). Objects: symbols, allocation sites
   (`ALLOCATE` summaries, `__CPROVER_allocate`), the string literals (one
   object), functions, per-function pseudo objects for return values and
   variadic arguments, the thread result, each thread's `errno`, and an
   unknown object. The contents of an object are not divided by fields:
   a pointer stored anywhere in an object may be loaded from anywhere in
   it. Offsets follow members of structs (not bit-fields), constant
   indices and arithmetic by constants on pointers to types larger than a
   byte (which stays in an array of that type); members of unions, bytes
   of an object (`byte_extract`), arithmetic on `char` or `void`
   pointers, other arithmetic, an offset outside the object, or more than
   8 offsets of one object in one points-to set give an unknown offset
   (the whole object). So offsets only tell apart members of structs and
   elements of arrays, which are disjoint in any layout: the analysis
   does not depend on CBMC's struct layout, which differs from the ABI's
   in places (`_Complex`, vectors, bare `aligned`, `_Alignas(type)`).
   Unknown targets: integers made pointers (other than 0), pointer
   constants, nondeterministic pointers, results of functions the table
   does not describe, pointers read from a union with other members or
   extracted from bytes, pointers loaded from objects that hold none,
   stores of data (any non-pointer type, also constants other than 0)
   through a dereference, into a member of a union or into bytes of an
   object that may hold pointers, byte copies from objects that hold other
   data, and objects CBMC never assigns (`envp'`'s strings, extern objects
   without definition). Flow-insensitivity makes it sound under
   concurrency: all threads' assignments are applied to a fixpoint.
2. **Escape**: locals, thread-local and heap objects are shared only if
   reachable through points-to edges from globals, start-routine
   arguments or thread results. CBMC's own objects are shared except its
   bookkeeping.
3. **Threads**: abstract threads are creation histories of
   `pthread_create` sites with their start routines, collapsed when a site
   repeats. A thread is unique if its creator is unique, its site runs at
   most once per run of the creator (not on a CFG cycle, in a function
   that the creator's call graph, including function pointers' targets,
   calls at most once, no recursion), and its history did not collapse.
   main is unique.
4. **Dataflow** per thread, forward, context-sensitive by the full entry
   state (memoised; recursion is unresolved): must-held locks (and those
   held exclusively), may- and must-executed creation sites, must-joined
   threads. Joins count only for a handle variable that exactly one
   creation site writes and nothing else, whose creation must have run, of
   a unique child, and not if the program may detach threads. `assume
   (false)` and functions that do not return end paths. Every access of a
   shared object is recorded with its thread, its byte range, whether it
   is atomic (inside an atomic section, an `_Atomic` lvalue, or a
   synchronisation operation's access of its object) and its state.
5. **Locks**: pthread mutexes, spin locks, read-write locks (read mode
   shared), the atomic sections (one lock), and SV-COMP's emulated locks
   (`__VERIFIER_atomic_*` functions that are exactly `[assume(x == a);]
   x = k` on an integer or `_Bool` global or `*p`, `a == 0 != k` acquires,
   `k == 0 != a` or no check releases; constants converted to `x`'s type;
   the kind includes the width). A lock is named by its address (object
   and known offset) and kind, and is unique only if the address is one
   offset of an object that exists once (a static object, or the object
   of an allocation site that runs at most once in a unique thread); a
   lock that is not unique protects nothing. A release through a pointer
   releases every lock at its address (any kind), or, if the pointer is
   not unique, every lock in the objects it may point into. A lock is
   unreliable (protects nothing) if any thread releases it without
   must-holding it, or if anything other than its own operations writes
   bytes of it (initialisation and destruction included), except an
   initialisation (static, or `pthread_mutex_init` and the like) by main
   before it creates any thread and without holding it. Trylocks acquire
   nothing; `pthread_cond_wait` returns holding the mutex.
6. **Pairs**: two accesses of overlapping bytes of one object, at least
   one a write, not both atomic, race unless both are in one unique
   thread, one thread descends from the other's creation at a site that
   the other has not yet executed, one thread is must-joined by the other
   (closed over the joined threads' own joins at their ends), or both hold
   a reliable lock, one of them exclusively.

Unresolved (the answer is unknown): accesses through the unknown object or
dereferences of pointers without targets (other than null constants),
pointer arguments without targets, calls through pointers with unknown
targets, calls of functions that the program does not define and the
table does not list, bodies from library files, recursion, `START_THREAD`
and exceptions, unsupported `OTHER` statements, inline assembly,
start routines that are not the program's functions, `printf`-family
formats that are not string literals whose conversions all read
(`%[n$][flags][width][.precision][length]` and one of
`diouxXeEfFgGaAcsp%`), variadic pointer arguments without targets,
accesses of objects that the program declares but does not define (they
may be other objects, as linker symbols are; except `stdin`, `stdout`,
`stderr`), `exit`, or `pthread_exit` of main, when the program has
destructor functions, constructors and destructors with parameters,
functions of other languages, a program that defines CBMC's hooks of
memory-mapped I/O (`__CPROVER_mm_io_r`, `__CPROVER_mm_io_w`, which a later
pass calls at every access through a pointer), and constructs that the C
front end dropped (section 5). Every assertion reads the variable
`stderr` (a failing `assert()` calls `__assert_fail`, which writes to
it).

## 4. The library table (`static_race_library.{h,cpp}`)

A call of a function without a program body uses the table's summary, or
makes the answer unknown. The analysis never reads CBMC's library models:
it runs before they are linked, and a body from a `<builtin-library-...>`
file (a goto binary linked with the library, or a `#line` directive) is
not trusted (a call is unknown). A function that the program defines is
analysed as code, whatever its name.

A summary gives, per pointer argument: read and/or write of the pointee,
how many bytes (the parameter's pointee type, the value of a size
argument, possibly times another, or the rest of the object), whether
atomic (a synchronisation operation's own object), and what a write
stores as far as pointers are concerned (nothing, data, a fill, a copy, a
pointer into another argument, a fresh object, a thread's result); the
variadic arguments (read: everything reachable; written: as data); the
format argument; the result (no pointer, into an argument, fresh, errno,
unknown); synchronisation (acquire, shared acquire, release, try, wait,
lock init/destroy with the lock kind; create, join, exit thread, detach,
allocate, no return, exit); the C library's global variables that it
reads (`printf`, `puts`, `putchar` read `stdout`, `perror` `stderr`,
`getchar` and `scanf` `stdin`); and whether it may set `errno`.

Policy: a function is listed only if its effects are those of its
arguments (and the thread-local `errno`), as POSIX requires of
thread-safe functions. Not listed (unknown): the functions that POSIX
allows to be not thread-safe (XSH 2.9.1: `rand`, `strtok`, `localtime`,
`getenv`, `strerror`, ...), those that write global variables of the
library (`localtime_r`, `gmtime_r`, `mktime` set `tzname`, `timezone`,
`daylight`), those that call the program (`qsort`,
`pthread_once`, `atexit`), that change the control flow (`setjmp`,
`longjmp`, `signal`), C11 threads, thread-specific data, cancellation,
robust and priority mutexes, program-provided stacks, the `*_unlocked`
stdio functions, and everything else not reviewed. Streams are not
accessed: POSIX requires the stdio functions to lock them.

Coverage (274 names): threads (create, join, exit, detach, self,
equal, yield); mutexes, spin locks and read-write locks (init, destroy,
lock, unlock, try and timed variants); condition variables, barriers and
semaphores (as atomic accesses, no ordering); the attribute objects'
initialisation and scalar setters and getters; `malloc`, `calloc`,
`realloc`, `free`, `aligned_alloc`, `posix_memalign`, `strdup`,
`strndup`; the `mem*` and `str*` functions of `string.h` without hidden
state; `printf`, `fprintf`, `dprintf`, `sprintf`, `snprintf`, `puts`,
`fputs`, `perror`, character I/O, `fgets`, the `scanf` family (also
glibc's `__isoc99_` names); `abort`, `_Exit`, `_exit`, `exit`,
`__assert_fail`, `abs`, `ato*`, `strto*`, `rand_r`; `time`,
`nanosleep`, `sleep`, `usleep`, `clock`,
`read`, `write`, `close`, `getpid`; the common `math.h` functions;
`__VERIFIER_nondet_*`, `__VERIFIER_assume`, `__VERIFIER_error`,
`__errno_location`, fences, `__builtin_unreachable`, `__builtin_trap`.
The 137 local SV-COMP no-data-race tasks declare 25 of them.

## 5. Constructs that the C front end drops

The C parser ignores some constructs whose effect is code or concurrency.
It now records each once per translation unit as a type symbol
`__CPROVER_dropped_construct::<id>` (with the first place), which
survives goto-cc and linking; the analysis answers unknown if there is
one. Recorded: every attribute that the scanner ignores (GCC's
`__attribute__` and C23's `[[...]]`, which the front end ignores
entirely) unless it is on an allow-list of harmless ones (optimisation
hints, diagnostics, calling conventions, visibility: `nothrow`, `leaf`,
`nonnull`, `format`, `deprecated`, ...), so `cleanup`, `ifunc`,
`target_clones`, `interrupt`, C23 `[[gnu::packed]]`, `[[gnu::alias]]`,
`[[gnu::constructor]]` are recorded; the `constructor` and `destructor`
attributes wherever they appear (the front end loses them after a
declarator of a declaration); sections whose contents the loader runs
(`.init_array`, `.fini_array`, `.preinit_array`, `.ctors`, `.dtors`);
file-scope assembly; the pragmas `omp`, `acc`, `weak`,
`redefine_extname`, and C23's `#pragma STDC FENV_ROUND`; `_Alignas
(type-name)` (whose alignment the parser does not apply); the program's
own `may_alias` attribute (which makes the aliasing that the analysis
assumes away defined; CBMC's declarations of the compiler's builtins use
it too and are not recorded). The type checker also records a struct or
union with a `_Complex` or vector member, packing or an alignment
attribute, whose layout CBMC may compute differently from the ABI
(`~/bench/e40-prepass/defects/layout-x86_64.c`): constants that the front
end folds from `offsetof` and `sizeof` of such a type follow CBMC's
layout and could make the analysis miss bytes. Other front ends do not
record what they drop, so the analysis answers unknown for any function
that is not C.

The front end's generic atomic builtins (`__atomic_load`,
`__atomic_store`, `__atomic_exchange`, `__atomic_compare_exchange`) access
only `*ptr` in their atomic section; the other operands are ordinary
accesses before or after it, as GCC compiles them (fixed: they were all
in the atomic section, which hid races from the bounded check too).

## 6. Soundness argument

The claim: if the analysis answers race-free, no execution of the program
(under the assumptions of section 7) has two concurrent conflicting
accesses of one byte, not both atomic.

- Every access is seen. The dataflow visits every instruction reachable
  from the entry point in every thread (main and each abstract thread
  from its start routine, with all callees, including function-pointer
  targets from the points-to analysis); a call that the analysis cannot
  follow is unresolved. An access's objects come from the points-to
  analysis, which over-approximates every pointer's targets (flow
  insensitivity covers all interleavings); a target that it cannot name
  is the unknown object, whose access is unresolved; an empty set at a
  dereference is unresolved. Library calls access what the table says,
  which over-approximates POSIX's specification; functions outside the
  table are unresolved. Constructs that the front end drops are
  unresolved.
- Byte ranges over-approximate: an unknown offset or size is the whole
  object (from the offset), so two accesses of one byte overlap.
- Two accesses in one unique thread are ordered by program order. A
  thread not yet created when an access runs (its site is not in the
  may-executed set of the creator, which is unique) cannot run in
  parallel with it: it descends from a creation that comes later in the
  creator. A join orders a joined thread's accesses (and those of the
  threads it joined before it ended) before the joiner's later accesses;
  joins count only where the handle identifies one unique thread.
- Locks: must-locksets are intersections over paths (and over callers by
  context sensitivity). A unique lock is one location, so two threads
  holding it at the same time contradicts mutual exclusion, which the
  pthread library guarantees for locks that are not broken: a lock is
  unreliable (ignored) if a release may happen without holding it or if
  its bytes are written other than by its operations while threads may
  run. Emulated locks are mutual exclusive by their recognised shape
  (atomic test and set). Read locks exclude only exclusive holders.
- Atomic accesses do not race with each other (the property's
  definition); an atomic and a plain access do.

The proof shape is that of rccjava's type system (Abadi, Flanagan,
Freund, TOPLAS 2006) and Goblint's digests (Schwarz, Erhard, arXiv
2511.11055).

## 7. Assumptions of a proof

- No undefined behaviour that the analysis relies on: strict aliasing (C11
  6.5p7) for pointers (a pointer is not rebuilt through stores of
  non-character types other than those the rules above catch), in-bounds
  pointer arithmetic (a pointer stays in its object), no use of
  uninitialised or dangling pointers, no unlock by a thread that does not
  hold the mutex (a release without must-holding makes the lock
  unreliable anyway), no joins of detached threads (joins are ignored if
  the program may detach), no locking of a lock object as two kinds.
- pthread calls succeed (creation, join, lock; failures such as EAGAIN,
  EINVAL or EDEADLK are not modelled; the attributes that make locks
  fail are not in the table).
- The front end follows GCC's headers: C11's `atomic_init` is an atomic
  store there (C11 says it is not atomic).
- The table's summaries describe the C library (POSIX.1-2017, C11; glibc
  on x86_64 for the struct layouts the headers give).
- The program does not run code that the analysis does not see: signal
  handlers (`signal`, `sigaction` are not in the table), interrupt
  handlers (recorded), asynchronous cancellation (not in the table).
- `__VERIFIER_nondet_*` functions have no side effects (SV-COMP's
  convention).
- The configuration: the data model of `--32`/`--64` (and the other
  architecture options) gives the sizes and offsets; the front end's
  preprocessing (the host's headers); `--function` sets the entry point.
  `--no-assertions` does not hide accesses from the analysis (it runs
  before assertions are removed), unlike the bounded check.

## 8. Review rounds

Each round: two reviewer sub-agents with fresh context, given this
document, the code at a commit, a frozen binary and the probe
conventions (one racy C file per probe, the race confirmed by the bounded
check, ThreadSanitizer or the C/POSIX text). Probes and reports:
`~/bench/e40-prepass/review<N>{a,b}/` (a: memory side, b: synchronisation
and interface). The spike's three earlier rounds (58 holes) are in
`~/bench/e35-static/`.

- Round 1 (at `51664e95c3`): 21 wrong proofs (20 memory side, 1
  synchronisation) and 3 classes of lost properties. Causes: the time
  functions write the time zone's globals; stdio functions read
  `stdout`/`stdin`/`stderr`; glibc's `%In`/`%Zn`/`%w32n`; `*&u.p` bypassed
  the union rule; linker symbols (`__start_SEC`) alias objects; the
  atomic builtins' non-atomic operands were inside the atomic section;
  CBMC's struct layout differs from the ABI's (5 probes); C23 attributes
  dropped (3); the constructor attribute after a declarator lost;
  `.init_array`; main ending with `pthread_exit` before destructors run;
  `--no-assumptions`; the early end dropping a function-pointer property,
  a selected property and the witness. Not fixed (assumptions):
  `atomic_init` as GCC compiles it, a write lock failing with EDEADLK, a
  destroyed or garbage mutex (fixed anyway: only initialisations by main
  before the threads are exempt). By design: the library models'
  assertions.
- Round 2 (at `85dcb15fb7`): 1 wrong proof (a program defining the
  memory-mapped I/O hooks), 2 lost properties (`--deadlock-check`,
  `--malloc-fail-assert`), 1 lost output (`--symex-coverage-report`), and
  `assert()` reading `stderr` (suspected, fixed). The memory side found no
  wrong proof among about 50 probes. Not fixed (assumptions): a pointer
  read from an `int` member through `*(int **)&s.i` (strict aliasing), a
  plain object accessed through an `_Atomic` lvalue, a global with a
  reserved name (`__CPROVER_next_thread_key`). Not a property: nested
  atomic sections, which symex rejects, do not stop the early end.
  The SV-COMP run of round 1's fixes found a crash of the early end with
  `--loop-invariant-candidates` (DFCC still ran), fixed with round 2.
- Round 3 (at `9d74aa80a4`): 9 wrong proofs in 4 classes: floating-point
  constants folded rounded to nearest under `--round-to-zero` (3; the
  analysis no longer runs with another rounding mode); constants that
  the front end folds from `offsetof` and `sizeof` of structs whose
  layout CBMC computes unlike the ABI (5; recorded by the front end now,
  section 5); `__assert_fail` called through a function pointer reads
  `stderr` (1). Excluded by the strict-aliasing assumption but fixed
  anyway: a pointer rebuilt through a `may_alias` type (recorded now).
  The thread and lock reasoning had no hole. The fixes of round 3 have
  not been reviewed again (the rounds stop after three), so the list of
  holes is not known to be complete.

In all six rounds (the spike's three and these three), 89 racy programs
that a version proved race-free were found (58 + 21 + 1 + 9); each is
fixed or excluded by a stated assumption (the excluded ones are listed as
`excluded` in `~/bench/tools/static-race/expected.txt`). The probes stay:
`~/bench/tools/static-race-soundness.sh CBMC` runs the analysis on every
known racy program (all probe directories, the `data_race*`/`norace_*`
regression tests and the 61 racy SV-COMP tasks) and flags any race-free
answer (about a minute).

## 9. Results

SV-COMP no-data-race, the 137 local `pthread` and `pthread-ext` tasks (76
race-free, 61 racy), run_sv.py (`SV_PROPS=no-data-race.prp`: `--unwind 10
--no-standard-checks --function main --data-race-check --no-assertions
--malloc-may-fail --malloc-fail-null`, `--32`/`--64` per task, 120 s,
6 GiB, 3 at a time), binary of `95088cf51a` (the series on go-frontend
`ca4eed6b7a`), host Linux x86_64 (shared, other jobs running). Results and
wrappers in `~/bench/e40-prepass/` (README).

| Configuration | race-free proved (of 76) | wrong proofs (of 61) | time summed |
|---|---|---|---|
| pre-pass alone (`--static-race-check --show-properties`) | 59 | 0 | 21 s |
| race mode alone (`--thread-modular-infer --loop-invariant-candidates --unwinding-assertions`) | 74 | 0 | 784 s |
| pre-pass and race mode (the same plus `--static-race-check`) | 75 | 0 | 419 s |

The pre-pass proves 58 tasks that race mode proves too, and
`queue_ok_longer`, on which race mode times out; race mode proves 16 that
the pre-pass does not (phases behind flags, value-dependent protection,
ticket locks, counter-handed array parts, mutexes from an allocation
wrapper called twice); neither proves `11_fmaxsymopt-zero`. On the 59
tasks that the pre-pass proves, the time falls from 391 s (race mode) to
11 s; on the other 78 it rises from 393 s to 408 s (the analysis's 0.1 to
0.4 s per task, and the host's load). Wrong proofs are counted from the
result files (expected verdict False, result SUCCESSFUL). The spike's
numbers on the same tasks were 59 proofs, 0 wrong, 21 s (`e35-static`):
the production version, with the table, offsets and the fixes of three
review rounds, proves the same tasks.

Soundness watch at `95088cf51a`: 315 racy programs (probes of six review
rounds and the earlier race-mode work, the racy `data_race*` regression
tests, the 61 racy SV-COMP tasks), none answered race-free; 130 race-free
programs, 101 proved; the races that only an assumption excludes are
answered race-free by design (listed as notes).

## 10. Duplicate infrastructure

The thread-modular pass and the analysis now share the recognition of
lock operations (`lock_operations.h`; the analysis's stricter
emulated-lock matcher became the shared one, which removed two wrong
proofs of race mode, `lock-operations-emulated1/2`). Other pieces exist
twice; assessment (an inference from reading both, not measured):

- Points-to. The pass has a flow- and field-insensitive points-to of its
  own (`compute_points_to`: globals, heap, the thread's locals, unknown);
  the analysis's (Andersen, byte offsets) carries the fail-closed rules
  that six review rounds hardened (pointers rebuilt from data through
  unions, byte stores, casts, copies; objects never assigned; undefined
  externs). Sharing it would give the pass those rules and offsets; it is
  the largest of these refactorings, and the pass's runtime check of
  untracked pointers already catches some gaps loudly. Recommended as the
  next step, with the analysis's points-to as the shared one.
- C library effects. The pass takes a call of a library function (whose
  body is linked after it) as writing what its pointer arguments point
  to; the analysis has the table (which arguments are read or written,
  how much, what is stored, which functions keep hidden state and are
  therefore not listed). The pass could use the table's effects, and fail
  closed on the functions it does not list, as the analysis does.
  Moderate effort, clear benefit.
- Thread structure. Start routines (also through function pointers),
  creation sites in loops or in functions that run more than once, joins
  of handles: the pass (`find_thread_functions`, `find_before_threads`,
  `sequentialise_create_join`) and the analysis (creation histories,
  `multiplicity`, `find_handles`) compute overlapping facts for different
  purposes. A shared module for start routines and site multiplicities is
  feasible; the abstract thread ids and join digests are the analysis's
  own. Moderate benefit.
- Atomic lvalues. The pass takes an access as atomic if the lvalue's type
  is `_Atomic`; the analysis also follows members and indices of
  `_Atomic` structs and unions. A small shared helper would make them
  agree; low effort.
- Reachability. The pass's `find_dead_functions` and the analysis's
  traversal from the entry point decide similar things; little to gain.

## 11. Open questions

- Default: the option stays opt-in; whether the pre-pass becomes the
  default of `--data-race-check` is the user's decision, from data such
  as section 9 (and wider task sets: SV-COMP's other ConcurrencySafety
  directories).
- The library models' assertions and the unwinding assertions now count
  as other properties (section 2), so a run that wants the early end asks
  for the data-race property alone: SV-COMP's no-data-race needs no other
  property, so its harness first runs the analysis alone
  (`--data-race-check --static-race-check --no-assertions
  --no-built-in-assertions --no-standard-checks --show-properties`, which
  stops before symex), takes a proof for TRUE, and runs the checks
  otherwise (`~/bench/run_sv.py`, `SV_STATIC_FIRST`). Measured on the 1,227
  no-data-race tasks of Concurrency.set (`thread-modular-race-check.md`
  section 14): the analysis alone proves 660 (0 wrong) in 204 s, race mode
  with the pre-pass in one run (with built-in assertions) only 294, as the
  normal modular mode, which then checks the other properties, fails its
  own runtime's limits on 391 of the analysis' proofs; the two-step
  harness gets 697, of which 6 were wrong proofs of race mode (688 and
  none wrong with its fixes, `b05bd3b0c6`).
- A single run could get the same if `--no-built-in-assertions` removed
  only the assertions of CBMC's library models, not the checks that an
  analysis relies on (race mode's and the modular mode's checks, the
  limits of their runtime, the contracts' checks): these would need a mark
  of their own that transform_assertions_assumptions keeps. Then
  `--data-race-check --static-race-check --no-built-in-assertions` would
  end after a proof, and run race mode with its checks otherwise.
- The front end's layout defects (`~/bench/e40-prepass/defects/`): with
  them fixed, the layout records of section 5 could go, and the analysis
  could answer for programs with `_Complex` or vector members.
