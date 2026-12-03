# Go front-end branch: changes outside the front-end, and their upstreaming

`go-frontend` is the only branch of the Go work. It is based on
`tautschnig/py` (branch `py` of tautschnig/cbmc, `fd50ddb53f`), the
Python front-end's branch, which contains upstream `develop` up to
`f71fdad8e4` (July 2026). The Go work was first developed on the older
base of `py` (the local branch named `develop`, `afd934b212`) and
transplanted onto `py`; tag `archive/go-frontend-on-develop` keeps the
branch before the transplant. `7fbb0f349e` (2026-11-25) merges upstream
`develop` up to `553097ad9d`; tag
`archive/go-frontend-before-develop-merge-2026-11-25` keeps the branch
before that merge.

This file lists the commits of `tautschnig/py..go-frontend` that change
code outside `src/go`, `regression/go` and the Go documents, so that
upstreaming starts here rather than from branch names. Keep it up to date
when such a commit is added, or a PR is opened or merged.

"Alone" says whether the commit applies on its own to upstream `develop`
(`826c1c7390`, checked with `git cherry-pick`, unless the entry names
another commit); "no" means it textually depends on earlier commits of
this branch or of `py`. Applying is not building or passing the tests.

PR branches are prepared in a separate clone (`~/cbmc-upstream`, remotes
`origin` = diffblue/cbmc and `fork` = tautschnig/cbmc).

## In upstream PRs

| Commit | Subject | PR |
|---|---|---|
| `7f13c73974` | Fatal assertions: also propagate to callers and other threads | #9400 |
| `7f1a574da9` | Shadow memory: character pointers may access objects of pointer type | #9401 |
| `c058d1f1da` | Shadow memory: arrays of characters may access objects of pointer type | #9401 (adapted to `develop`) |
| `9ed1698060` | lower_byte_update: the last element of an update of symbolic size | not ours: #9380 fixes the same bug |
| `1ac56d4446` | Contracts: --no-assertions keeps the checks of contracts | #9576 |
| `e8d4bfb67e` | DFCC: unwind the inclusion check of a loop's assigns clause to its size | #9577 (for the assigns clauses of contracts too; frees clauses not yet) |

## Cherry-picked from open upstream PRs (drop when merged)

| Commit | Subject | PR |
|---|---|---|
| `42a8adff07` | Symex: support assignments to union members | #9544 (`ffd59b1c125`) |
| `6fab9e38c0` | Field sensitivity: a write to a union member updates the whole union | #9544 (`d24a66be7fd`; fixes the wrong proof of `~/bench/defects/union-copy-stale`, test `6bc276974a`, which could go to #9544) |
| `0578063849` | Symex: havocking a string literal has no effect | #9496 (`931a93b653f`; DFCC's havocs of write sets in race mode aborted on 15 SV-COMP tasks) |
| `902ba83a65` | Fix C11 call_once and thrd_create library models | #9255 (`4d6b7ae55b7`) |

Replaced by upstream: `8e5d75e059` (DFCC: the write set of functions with
a variable number of arguments), reverted in `7c0a65c002` for #9452,
which passes the write set as the first argument.

## Prepared, not pushed

Branch `kiro/symex-guard-perf` in `~/cbmc-upstream` (on upstream
`develop`; builds, and the unit tests, `regression/cbmc` and
`regression/cbmc-concurrency` pass) has three commits of this branch:

| Commit | Subject | Alone |
|---|---|---|
| `8bff753b77` | symex_atomic_end: simplify the guards of shared accesses only if merged | yes |
| `ec6244af41` | merge_ireps: reuse the merged guard of the previous step | yes |
| `6253e4c919` | symex: merge the state's guard into the equation's shared expressions | yes |

and two of `py`, which replaced the Go work's own versions of the same
changes: `4002749dca` (`irept::compare` of shared data) and `aa6bad94e5`
(the symbol table's suffix cache in `symbol_table_baset`, with unit
tests). Tag `archive/symex-guard-perf-v1` in that clone keeps the branch
with the Go work's versions.

## Candidates, independent of Go

DFCC and contracts (applying to `develop` at `4265f46ec1`):

| Commit | Subject | Alone |
|---|---|---|
| `2c17c8665c` | DFCC: match write set arguments to parameters when inferring loop assigns | #9578 (fixes an abort that #9452 brought) |
| `d92aa08f05` | DFCC: inferred loop write sets include globals that only callees write | not checked (upstream reports a false failure of the callee's write without it) |
| `32f647ff17` | DFCC: whole-object ranges cover at most __CPROVER_max_malloc_size bytes | yes (its tests fail on develop; branch `kiro/dfcc-object-whole-max-size` in `~/cbmc-dfcc-up4`, suites pass) |
| `fff808d2fc` | DFCC: summarise the functions of CPROVER's runtimes when inferring loop assigns | no (the thread-modular runtime is this branch's) |
| `8f4a4b35a8` | Loop assigns: an assigned member makes an address non-constant | likely (its test fails on develop, with and without DFCC; not yet applied to develop) |
| `db10e1ac43` | DFCC loop assigns inference: writes through inlined callees' parameters | likely (its test fails on develop; not yet applied) |
| `78a15e8fa3` | DFCC loop assigns inference: writes through pointers of unknown aliases | no (`db10e1ac43`; its test fails on develop) |
| `e4fdb2d537` | DFCC loop assigns inference: summaries write whole objects | no (`db10e1ac43`, the summaries of `d92aa08f05`) |
| `c297a5bbff` | DFCC loop assigns inference: an index into an array widens to the array | no (`db10e1ac43`; its test fails on develop) |
| `a0c7afd4fc` | Houdini: the solver's decisions try to fail each property first | no (Houdini's checker is this branch's; the hint `propt::set_polarity` and the sign of MiniSat's and Glucose's `set_polarity` would apply alone) |
| `11f4ec4b0b` | Symbol table validation: check the module map for every module | yes (cherry-picks onto `da924fd0d3`; its unit test fails on develop) |
| `d9ab7a4886` | DFCC: insert new symbols with their module | yes (cherry-picks onto `da924fd0d3`) |
| `e7d001db5e` | DFCC: map only the instrumented functions that the model still has | yes (cherry-picks onto `da924fd0d3`) |
| `9360a03209` | DFCC: the havoc target has the type of the hook that returns it | yes (cherry-picks onto `da924fd0d3`) |
| `104c28a3ac` | DFCC: give the functions it changes their new types at their uses | yes (cherry-picks onto `da924fd0d3`) |
| `d8741a381a` | Contracts are no functions: no goto functions for them | yes (cherry-picks onto `da924fd0d3`) |
| `523f26f509` | contracts-dfcc tests: validate the models that DFCC instrumented | yes textually; needs the five before (develop's other DFCC models not checked) |
| `5c0fcfeeb8` | DFCC: no stale incoming edges after simplify_gotos | yes (3-way merge onto `cce28f5df7` without conflicts; there it builds, and its tests `loop_contracts_nested_never_left(_fail)` fail with exit 6 without it and pass with it). Its Houdini test is `80c35f2246`, which is this branch's |
| `38e59a24b3` | cbmc: reject the options Houdini's candidates do not support | no (Houdini is this branch's) |
| `b5a1d7b2a3` | DFCC: a jump that never runs is no loop's latch | no (needs `5c0fcfeeb8`, whose comment in `utils.h` it extends); the bug is upstream's: goto-instrument --dfcc main --apply-loop-contracts fails on the test's program with `cce28f5df7` |
| `6bead3e8fa` | Houdini: count only the candidates that the program asserts | no (Houdini is this branch's) |
| `01015dc0cf` | cbmc: reject --no-built-in-assertions where it removes an analysis' checks | no (the options are this branch's; upstream's contracts lose their checks under --no-built-in-assertions too, see `1ac56d4446`) |
| `b05bd3b0c6`, `290f29ad98` | --thread-modular: no pointer that the points-to analysis leaves out; race mode: stdio functions lock their streams | no (the thread-modular pass is this branch's) |
| `c1cde79fb5` | Field sensitivity: follow a union's tag in a member of a divided array | no (fixes this branch's `c964569fec`) |
| `a4ea138314` | --thread-modular: ticket locks as ghost emulated locks (the builtin `__CPROVER_ticket_lock` in `cprover_builtin_headers.h`, help text in `cbmc_parse_options.cpp`) | no (the thread-modular pass is this branch's) |
| `9eedd8a1c0` | --thread-modular race mode (`--data-race-check` selects it in `cbmc_parse_options.cpp`, help text in `bmc_util.h`, `doc/man/cbmc.1`) | no (the thread-modular pass is this branch's; `--data-race-check` is `388f8c6a32`) |

Checks (applying to `develop` at `4265f46ec1`):

| Commit | Subject | Alone |
|---|---|---|
| `3c68ada99b` | Bounds check: the sizes of variable-length arrays are not negative | yes (its test fails on develop; branch `kiro/vla-size-check` in `~/cbmc-vla-up`, suites pass) |
| `3703b90d0b` | --memory-leak-check: memory that globals still point to is no leak | yes (cherry-picks onto `da924fd0d3`) |

C front end (from the static race pre-pass series, applying to `develop`
not yet checked):

| Commit | Subject | Alone |
|---|---|---|
| `b62d30e730` | C front end: record the constructs that it drops | likely (new type symbols `__CPROVER_dropped_construct::<id>`, no other change; its tests `dropped_construct1..3` are this branch's) |
| `cfb99b77bc` | C front end: record unknown attributes and sections that run code | no (`b62d30e730`) |
| `e1f266c12a` | C front end: record layouts it may compute unlike the ABI | no (`b62d30e730`) |
| `d8c6216a86` | C front end: atomic builtins' other operands are no atomic accesses | likely (the generic `__atomic_load/store/exchange/compare_exchange` read and wrote their non-atomic operands inside the atomic section; not yet tried on develop) |

The pre-pass itself (`c748da2374`, `--static-race-check` in
`cbmc_parse_options.cpp`, `bmc_util.h`, `cbmc.1`) and the analysis are
this branch's.

C entry point:

| Commit | Subject | Alone |
|---|---|---|
| `3976c6e4f4` | C entry point: argv's members point to strings | yes (cherry-picks onto `da924fd0d3`) |

SMT2 back end:

| Commit | Subject | Alone |
|---|---|---|
| `7418c5e2e4` | SMT2 back end: separate the literals of check-sat-assuming | yes for `smt2_conv.cpp` and its unit test (onto `da924fd0d3`); the test changes are Houdini's |

Memory model:

| Commit | Subject | Alone |
|---|---|---|
| `f486378358` | Memory model: no events for shared writes that nothing reads | yes |
| `b6b33587c0` | Memory model: visit only the read-from choices of the writes considered | yes |
| `4c9e24a2ad` | Memory model: add from-read constraints without simplifying them | yes |
| `35f9c48588` | Add --refine-concurrency: from-read constraints added lazily | no |

Deadlock check of the final state (with C regression tests in
`regression/cbmc-concurrency/deadlock_final_state*`; the Go front-end's
use is `6c2cac9fc4`):

| Commit | Subject | Alone |
|---|---|---|
| `ee9dbc5e15` | Check for global deadlocks in the final state | no (the thread state of `aca770bf24`, the event lists of `f486378358`) |
| `982349e89e` | Deadlock check: keep its constraint when slicing | no (`ee9dbc5e15`) |
| `b286ffcc91` | Deadlock check: final atomic sections, and stopping a single thread | no (`ee9dbc5e15`; the repeated symex of `1e52ed0256`) |
| `9724be4db4` | Add --deadlock-check: global deadlocks in the C library's pthread models | no (`ee9dbc5e15`, `dd2d56e4da`) |

Data-race check in the memory model (`--data-race-check`, C regression
tests `regression/cbmc-concurrency/data_race*`; the Go front-end's use is
`dd9a25c2d6`; see `go-data-races.md`, section 16):

| Commit | Subject | Alone |
|---|---|---|
| `46ad19bdbe` | C library: pthread_join and thread exit synchronise, unlocks are atomic | no (the `--deadlock-check` hunks of `9724be4db4` in pthread_join) |
| `388f8c6a32` | Add --data-race-check: data races in the memory model | no (`ee9dbc5e15`, and the event lists of `f486378358`) |
| `e51cdae5c9` | Data-race check: fields that an assignment does not change are no writes | no (`388f8c6a32`) |
| `80f9d48e30` | Symex: access only the array elements that a byte extract overlaps | no (the access contexts of `388f8c6a32`) |
| `ce9e639b74` | Data-race check: observations, one property per pair, located sites | no (`388f8c6a32`) |
| `92b1a92479` | Make data races found by the memory model fatal | no (`7f13c73974`; the tests of `ce9e639b74`) |
| `2511dcd19c` | Data-race check: an observing access still races with a plain one | no (`ce9e639b74`) |
| `2436e981e0` | Data-race check: say why it needs no weaker memory model | no (`388f8c6a32`) |
| `2f1fa54512` | --data-race-check: tests of arrays that field sensitivity does not expand | no (tests of `388f8c6a32`; goes with `b9ed5d6b60`) |
| `b9ed5d6b60` | Data-race check: accesses of distinct elements of undivided arrays | no (the access contexts of `388f8c6a32`, the atomic sections' accesses of `ce9e639b74`) |
| `825428f5fb` | --data-race-check: an access through a non-atomic lvalue is plain | no (`388f8c6a32`; the `shared_read`/`shared_write` parameters of `b9ed5d6b60`; new file `src/goto-symex/race_access.h`) |
| `e04a555ac8` | --data-race-check: decide atomic accesses in symex, by declared types | no (`825428f5fb`; the member arrays of `c964569fec`) |

The Go front-end's use of these is `d1af672391`, and `9d64406da7` makes
`--go-race-check` use the memory model's check.

Nested arrays and byte operators:

| Commit | Subject | Alone |
|---|---|---|
| `0bd7255060` | expr_initializer: bound flattening by the elements of nested arrays | yes |
| `34ce0a3bf3` | field_sensitivity: bound the number of fields that an array divides into | no (earlier field-sensitivity changes of this branch) |
| `a077adf29b` | value_sett::assign: skip array elements that equal their predecessor | yes |
| `00965f5aa8` | Lower byte operators between arrays of the same element type by element | yes (goes with `45841eaa75`) |
| `45841eaa75` | lower_byte_update: compare with the size of the update in its own type | no (`00965f5aa8`) |
| `175e56d528` | Array theory: do not hold a reference into the arrays while collecting | not checked (the dangling reference is upstream's; only nested arrays in the theory, `004eb4fb75`, are known to reach it) |
| `c65bcd78dd` | Simplify casts through integer types of the other signedness | not checked |
| `477838724c` | Lower byte operators by element also for one array of constant size | no (`00965f5aa8`) |
| `f687b9f608` | simplify_byte_update: no update of empty arrays, no long with chains | no |
| `9b83a2ce0e` | Array theory: add Ackermann constraints only where they are not implied | yes |
| `05551c420c` | SAT back end: arrays of constant size in the theory next to bit vectors | no (`9b83a2ce0e`) |
| `5182a8a177` | SAT back end: --arrays-uf auto uses the array theory for wide arrays | no (`05551c420c`); decided: `auto` stays CBMC's default, which changes upstream's behaviour (arrays of constant size wider than 16,384 bits go to the array theory); open: its test `arrays-uf-auto1` does not finish in `regression/cbmc`'s z3 profile (`make test-z3`, which CI runs): the SMT2 conversion of the program runs for more than 20 minutes and 4 to 25 GB, also with upstream's `smt2_conv` (`2c585e2e9dd`); 64 s with `--cprover-smt2` |
| `fb8f21463b` | SMT2 back end: run z3 with rewriter.blast_select_store=true | yes |
| `004eb4fb75` | Array theory: nested arrays get constraints of their own | yes (fixes a false failure of upstream, `regression/cbmc/Array_UF24`) |
| `30acb7dead` | Array theory: an element of an array literal at a constant index is its operand | yes |
| `215a1d4a18` | --arrays-uf auto: nested arrays of more than 1,024 bits use the array theory | no (`5182a8a177`) |
| `c964569fec` | goto-symex: divide arrays of structs by member | no (the field-sensitivity changes of this branch: `34ce0a3bf3`, `388f8c6a32`, `80f9d48e30`) |
| `df1824e3aa` | Symex: compare pointed-to objects with hash sets | yes |

Symex, sequential:

| Commit | Subject | Alone |
|---|---|---|
| `b2d7c8bb5d` | goto-symex: propagate values merged from constants | yes (goes with `ce4d3dc799` and `bc5a986a98`) |
| `ce4d3dc799` | goto-symex: do not apply conditions about earlier generations | no (`b2d7c8bb5d`) |
| `bc5a986a98` | goto-symex: do not use propagated values with outdated pointers | no (`b2d7c8bb5d`; test `4f69b2d740`) |
| `f53a9159ef` | goto-symex: assignments of values of size zero have no effect | yes |
| `d78f0368f3` | goto-symex: check for zero-size assignments only of aggregates | no (`f53a9159ef`) |
| `3cf1097930` | goto-symex: do not divide arrays of const-qualified elements | yes |
| `ba052d6d5b` | goto-symex: keep the rhs's type when simplifying an assignment's lhs | yes (test is Go; needs a C one) |
| `1145274d0a` | symex: keep static const structs whole, decided by the symbol table | no (`3cf1097930`) |
| `fccebfd96b` | symex: propagate constant updates of constant arrays | no |
| `1eabfac88a` | goto-symex: typed dereferences for front-ends | no |
| `a5c20206d3` | Linking: skip renaming passes when there is nothing to rename | yes |
| `dd2d56e4da` | Library linking: an entry for each bodyless function that is called | yes (fixes `regression/cbmc-library/mmap` with `--validate-goto-model`) |

Symex, threads (a series: the shared-value summary of `1e52ed0256` and
what builds on it):

| Commit | Subject | Alone |
|---|---|---|
| `e553d20872` | Symex: reads within an atomic section see the value at its start | yes |
| `1e52ed0256` | Symex: sound value sets for pointers shared between threads | yes |
| `f409d34f99` | Symex: copy only the current instance of locals to a new thread | yes |
| `51fcd13b6a` | Symex: unreachable states need not agree on the atomic section | yes |
| `8a12bff82b` | Symex: more precise value sets of shared objects | no |
| `faace908f0` | Symex: repeat for shared value sets only when a lookup lacked values | no |
| `f2544eadb0` | Symex: byte updates assign only the fields they overlap | yes |
| `3b7f5ac2d2` | goto-symex: a new thread starts outside any atomic section | yes |
| `c04ca72263` | goto-symex: objects of a previous run keep names of other types | no |
| `aca770bf24` | Symex: a thread starts with the state of its locals at the spawn | no |
| `bce725921a` | symex: shadow memory is not shared for the shared-value summary | no (`1e52ed0256`) |

Shadow memory (`05bd0f67ed` and `1b2c77393c` need the incompleteness
marker of `4e8ce89d1a`):

| Commit | Subject | Alone |
|---|---|---|
| `b49b62d906` | Symex: keep types of renamed byte updates and conditionals consistent | yes |
| `4e8ce89d1a` | Shadow memory: record unresolved objects in __CPROVER_shadow_memory_incomplete | yes |
| `71bcf8a092` | Shadow memory: resolve objects that other threads registered | no |
| `cd9d252f73` | Shadow memory: unbounded shadow arrays for arrays of symbolic size | no |
| `05bd0f67ed` | Shadow memory: a failed symbol is incomplete only if accessed | no |
| `1b2c77393c` | symex_assign: an array of copies takes the size of the left-hand side | no |
| `8c9f91dd95` | Shadow memory: a declared field before any object has shadow memory | no (`addresses_of` of `71bcf8a092`; upstream `develop` fails the same invariant, and needs the change in its form: `address_fields.find` rather than `.at` in get_field and set_field; the test in `regression/cbmc-shadow-memory` applies alone) |

Profiling scripts:

| Commit | Subject | Alone |
|---|---|---|
| `e64196e6d2` | Profiling: benchmarks of concurrent programs | yes |
| `2f36f85137` | Profiling: count the post-processing of the equation as pre-solver time | no |
| `b8140c04dd` | profiling: stop the profiled CBMC when a benchmark times out | no |

## Part of the Go front-end

These change shared files only to add the Go front-end, and go upstream
with it: `7d58c83c1b`, `1fb3b1d36a`, `1aca41bbb2`, `c2616bc1b6`,
`99a8082de5`, `bdb6dd350d`, `69b029a8b0`, `783700e78d`, `81298f03d0`,
`68df298a6e`, `e1b7c80541`, `592e2a12a2`.

## Not for merging

Tag `exp/go-race-large-values` (`3ee4f040c2`, on the branch before the
transplant): the environment switches of the large-values investigation
(`go-data-races.md`, section 14).

## Changes of `py` outside its front-end

`py` itself has 268 commits (not counting upstream's) that change code
outside the Python front-end: mostly the string solver and the SMT2
back end (native SMT-LIB strings, a regular-expression encoder that
JBMC also uses), `src/cbmc` options, `src/util` and `src/goto-symex`.
Their upstreaming belongs to the Python work; where the Go work depends
on one of them (as for the two duplicates above), note it here.

Fixes on this branch of `py`'s general commits, to go upstream with
them:

| Commit | Subject | Fixes |
|---|---|---|
| `4d9f403df1` | --isolate-properties: traces of failing properties, and refinement | `06d3062fd8` (`--trace` failed an invariant; `--refine-concurrency`'s constraints were skipped, or held only for one goal) |
| `611fb6cde2` | goto conversion: right-to-left arguments only for C and C++ | `26c74148a0` (on x86, Go and Python calls evaluated their arguments right to left) |
| `745d90ebd9` | SMT2 regex bridge: no truncation of long subjects, honour the offset | `d5e5b1ba7f` (subjects over 64 characters matched on a prefix; offset of `&array[k]` ignored) |
