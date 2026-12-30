# CBMC Python frontend — plans & future work

# Python frontend plan (everything except strings)

This is **the** forward-looking backlog for the Python frontend
(`src/python/`), covering everything **except** `str`/`bytes`/`re`, which
has its own dedicated
[strings & regex plan](python-frontend-strings-plan.md). It is the
companion to
[python-frontend-architecture.md](python-frontend-architecture.md): every
gap or PLR deviation noted there links to a section here (or in the
strings plan). Each section is either a **concrete plan** (with a fix
shape and scope) or an explicit **no plan yet**.

For how to *use* the frontend see
[python-verification-guide.md](python-verification-guide.md). For the
record of what already landed, use `git log` — this doc deliberately does
**not** carry the wave-by-wave changelog that earlier roadmap drafts did.

## Status legend

- **PLANNED** — concrete fix shape and scope below; ready to pick up.
- **PARTIAL** — substantially landed; specific residuals listed.
- **NO PLAN YET** — known gap, no committed approach (open question recorded).
- **BLOCKED** — needs a CBMC-core change or another section to land first.

## Working principles (apply to every item)

- **Correctness per the Python Language Reference (PLR)** is the hard
  constraint. Prefer a sound over-approximation or a documented residual
  over a precision win that risks a false proof.
- **Architectural fixes over point fixes** — when several failing tests
  share a root cause, fix the root.
- Keep all three suites green (`regression/python`,
  `regression/python-strata-tests`, `regression/python-strata-tests-pending`)
  and the ESBMC sweep at or above its baseline PASS count.
- `ulimit -v 8388608` before every CBMC invocation; commits pass
  `git-clang-format --binary clang-format-15 HEAD^`; attribute with
  `Co-authored-by: Kiro <kiro-agent@users.noreply.github.com>`; each fix
  lands with a focused regression test.

---

## Prioritized worklist (2026-06-12)  {#worklist}

Cross-cutting list consolidating the native SMT-String work and its unblocked
follow-ons. **Both back-ends are first-class.** The refined (string-refinement /
default, no-external-solver) back-end is to *reach parity* with the SMT-String
path — the refined-precision items below are goals to pursue, **not** "use
`--python-smt-strings` instead". Items are sequenced by soundness-first, then
robustness, then capability; difficulty is noted where high.

> **Refreshed priorities (2026-06-18) — supersedes the ordering below.**
> Since the 2026-06-16 block, **closures (§2) are largely closed**: the cell
> substrate (read-only escaping capture; `nonlocal`-mutating per-invocation
> heap cells, multi-call sound; per-closure-variable binding), higher-order
> dispatch through container subscripts (`fns[i]()`, `d[k]()`), comprehension
> late-binding, and the **fat-closure** for capture-through-param + n-ary
> (multi-call sound) all landed. Remaining closure channels (container/
> attribute-stored, compose) are ~0 corpus value, sound-nondet, documented in
> [doc/python-frontend-fat-closure-plan.md](python-frontend-fat-closure-plan.md).
> A **P0 soundness audit (2026-06-18, `120fd5f4a2`)** of the nested-aliasing
> guard found and fixed two more false-proof channels (self-append,
> new-container literal); one residual (extraction from an untainted literal /
> matrix-row pattern) is documented as byref-blocked + over-report-risky.
>
> **Updated order (perf-only work deferred per direction):**
> 1. **P0 soundness** — nested-aliasing audit ✅ DONE. (P0 otherwise empty.)
> 2. **Instance-`__dict__` substrate phase 2+** ([§10](#descriptors)) — method
>    shadowing, stateful descriptors, `setattr` (phase 1 / dynamic-attr
>    discovery landed `9f52de49ee`). Contained precision substrate.
> 3. **Native SMT-LIB String backend** ([§3](python-frontend-strings-plan.md#strings)) — the strategic
>    precision target; the refined-string frontier is measured as largely
>    tapped, so this is the comprehensive answer (also unblocks the
>    `github_3090` per-execution-content spike + JBMC native `smt_string`).
>    Sustained, phased effort; refined parity is the constraint.
> 4. **Breadth / capability** — module breadth ([§6](#modules), by corpus
>    import frequency); async result-binding ([§13](#async), small live bug);
>    icontract multi-level Liskov + C3 MRO ([§11](#icontract)).
> 5. **Deferred** — `python_value` field-by-field SSA (perf-only, [§8](#performance));
>    closure Phases 4–6 (~0 corpus); regex finishers ([§4](python-frontend-strings-plan.md#regex), fold into
>    the native backend); `--python-check-annotations` default-on (BLOCKED on
>    core); point precision (`complex` C/D, `math` domains, `nondet_list4/5`).

> **Sweep soundness audit (2026-06-18).** Scanned the ESBMC sweep for the
> false-proof direction (we report `SUCCESSFUL` where the expected is
> `FAILED`): **21 DIFFs**, triaged against **CPython** semantics (the PLR
> soundness bar) — not ESBMC's stricter expected verdicts:
> - **10 are NOT soundness bugs** — we correctly match CPython; ESBMC is
>   stricter: annotation enforcement (`github_3020_5`, `github_3093_1/2`
>   [`mod.foo` *is* defined, called with the wrong arg type],
>   `infer-func-no-return_fail`), a list-equality depth limit
>   (`list-depth-exceed`), missing-return→`None` (`missing-return13_fail`,
>   needs `--python-missing-return-check`), unsupported-but-unused
>   `s.encode()` (`github_2993_2_fail`), and an *uncalled* function
>   (`ethereum_bug-fail`).
> - **1 BMC-bound** (`github_2224-fail`: the bug is 11 loop iterations deep,
>   beyond `--unwind 10`; chained `0<=x<=100` is correct in isolation).
> - **1 vacuously-sound** (`string-nondet-in-embedded-null`, already documented).
> - **The genuine false proofs** share a single root: ops the frontend
>   cannot decide (operations that may raise; unresolved/non-imported
>   references) were modeled as **silently succeeding nondet** — a
>   deliberate precision-favoring choice (`python_language.cpp` "uncaught
>   exception check removed — too many false positives"). Fixes landed:
>   - **Root A — `--python-raising-ops-check` (opt-in, default OFF;
>     `6cf50c9faf`, `8c5a702eaf`).** Unified `emit_may_raise` mechanism + a
>     declarative `@may_raise('Exc')` library decorator. Under the flag:
>     `int(<non-const str>)`→`ValueError` (`input1_fail`, `input5`), `os.*`
>     file ops→`OSError` (`import-os2_fail`), `re` non-str pattern→`TypeError`
>     (`re7_fail`) are modeled as may-raise. Default-off so the sweep is
>     unaffected (neutral by construction); soundness is *available* opt-in.
>   - **Root B — per-module import scoping (default-on; `e30dd51b44`).** A
>     bare reference to a name that exists only because a module was imported
>     but was not itself imported now raises `NameError`
>     (`import-from-function-fail`, `import-from-multiple-fail`). Gated to
>     main-module code (`current_function`) so imported-module bodies'
>     internal calls aren't flagged. Sweep PASS 2945→2947 (+2), 0 regressions.
> - **Re-triage of the "remaining" residuals (2026-06-18, deeper root-cause).**
>   At the sweep's `--unwind 10` three of these reported `SUCCESSFUL`, but at
>   `--unwind 25` they correctly `FAILED` — so they are **BMC-unwind-bound
>   artifacts, not frontend false proofs** (like `github_2224-fail`): the bug
>   lies beyond the configured bound (`github_2892_fail` iterates a 28-char
>   string; `global2_fail` has `range(15)`; `github_3836_fail` recurses).
>   List-OOB *is* bounds-checked in isolation. These need no frontend change.
>   - The **two genuine frontend false proofs** that remain at any unwind:
>     - **`re10_fail` — FIXED (`a3976b72df`).** The real root was narrower than
>       "type inference": `convert_unary_op` unwrapped *every* `not` operand to
>       `int` via `unwrap_value(_, python_int_type())`, so a tagged-union
>       (`python_value`) holding a CLASS/STR/LIST/DICT instance was tested on
>       its `__int_val` slot — making any present object (e.g. a successful
>       `re.match`'s `Match | None`) falsy. Fix: `not x` now converts via the
>       same `safe_typecast -> bool` path `assert`/`if` use, which
>       tag-dispatches correctly. This removes the whole `Optional[instance]`-
>       in-`not` false-proof class. **Soundness-first tradeoff (landed):** it
>       regresses `re4`/`re11` to TIMEOUT — correctly evaluating
>       `not re.match/fullmatch(...)` makes the solver prove the regex does
>       *not* match (the documented slow negated-membership refinement that the
>       old unsound int-unwrap sidestepped). These are decidability
>       regressions, not false proofs. **Follow-up:** a presence-based `Match`
>       truthiness (or null-guarding `python_truthiness`'s speculative
>       `__class_ptr` derefs) to recover `re4`/`re11` without the membership
>       refinement. Sweep 2947→2946 (+`re10_fail`, −`re4`/`re11` timeout).
>     - **`neural-net_fail` — NOT a false proof (CPython-divergence; corrected
       2026-06-18).** `f = relu(2*0.749 − 3*0.498) + relu(0.749 + 4*0.498)`
       then `assert f >= 2.745`. CPython computes `f == 2.745` exactly, so
       `f >= 2.745` is **`True`** — our `SUCCESSFUL` is correct; the test's
       expected `FAILED` is an ESBMC divergence. (Earlier notes wrongly
       assumed `f < 2.745`.) Confirmed: the GOTO already emits *symbolic*
       `floatbv` ops (`floatbv_minus(floatbv_mult(...))`) — the frontend does
       **not** bake folded float constants into the GOTO; symex does the
       arithmetic and matches CPython.
> - **Category-4 float-folding excision — attempted, reverted (2026-06-18).**
>   Hypothesis: the frontend redundantly host-folds float arithmetic that
>   symex should own. **Empirically false for floats:** the GOTO already
>   carries symbolic `floatbv` (symex owns the arithmetic). The
>   `try_eval_double`/`float_constants` machinery is a conversion-time
>   **category-2** side-channel that supplies *constant* float values to
>   Python-semantic ops symex cannot do — `str(complex)`/`repr` formatting,
>   `cmath.log`/`pow`, `math` intrinsics, `**`. Skipping float folding in
>   `try_eval_double` regressed **17 tests** (`complex_*`, `math4/13/23`,
>   `power16/20`) with zero soundness benefit (no float false proof exists).
>   Reverted. **Lesson:** machine-arithmetic-→-symex already holds for floats;
>   the residual float-value tracking is necessary category-2, not removable
>   category-4.
> - **Integer-path audit (a, 2026-06-18).** Large-int arithmetic and
>   comparisons are *correct* — symex evaluates them symbolically/exactly (the
>   GOTO is not baked). The one real leak: `str()` of a CONSTANT integer ran
>   `try_eval_double` first, whose `< 1e15` guard routed larger ints to the
>   lossy `double`→`ostringstream` path, so `str(9007199515875289)` became
>   `"9.0072e+15"`. **Fixed (`a2f63956a8`):** gate that block to non-integer
>   args; integers use the exact paths (`to_integer` / `cprover_string_of_int`)
>   that already existed below. (Reinforces the rule: integers must never be
>   folded through `double`.)
> - **Global scalar constant-tracking across calls (b) — FIXED (`5cfb036d82`).**
>   A global **string** (or float) written inside a called function was not
>   reflected at a later module-level read: scalar value tracking
>   (`string_constants`/`float_constants`) kept the pre-call value (a false
>   *positive*). Fix (mirrors `invalidate_loop_writes`): a user-function call
>   invalidates the global-keyed scalar value-tracking; symex recovers the real
>   post-call value from the symbol (sound — only drops a now-unsound fold).
>   Locals are kept. (Scalar invalidation only; container-literal maps are
>   read structurally by argument unpacking `f(*c)` and are not touched here.)
> - **global-dict mutation in a function — FIXED (2026-06-18,
>   `170fbe452d` + `849fe1dcda`).** Was a genuine **false proof**: a function
>   mutating a module-global **dict** via subscript-assign (`def f():
>   d["b"]=2`) had the **entire statement dropped** (empty GOTO body), so
>   `assert "b" not in d` / `assert d["a"]==1` *verified* after `f()` set them.
>   (Module-level, local, and by-reference dict **arg** mutation all worked;
>   lists were sound throughout — `g.append(x)` propagates. Not a
>   constant-folding issue.) **Two-layer root + fix:**
>   1. *Type resolution:* function bodies convert in sub-pass 1c *before* the
>      module-level `d={...}` types the global, and Pass 0's global
>      pre-registration lumped Dict literals into the Call-shape branch (typed
>      only calls), so the global was never dict-typed → the
>      `is_python_dict_type` subscript-assign branch was skipped → statement
>      dropped. Fixed by a dedicated Dict-literal case in Pass 0
>      (`python_dict_type(k,v)` from the first constant entry).
>   2. *Stale literal:* with the global dict-typed, `len(d)` reflected the
>      mutation but membership/lookup still folded the stale module-level
>      `dict_literals[d]`. Fixed by invalidating global-keyed `dict_literals`
>      at the POST-argument call site (`convert_call`), so `f(**d)` of the
>      current call still reads it; only `dict_literals` is touched
>      (`f(*c)`/list reads and `**d` unpack all preserved — `pep-448-call-unpack`
>      green). symex recovers the real post-call contents.
>   A naive single-step attempt (pre-argument all-container invalidation) was
>   reverted first — it broke `c`'s repeated `*c` unpacks in `pep-448`. Both
>   commits sweep-neutral (PASS 2946, 0 regressions); regression
>   `global-dict-mutation-via-call`.
> - **Generalised to method + transitive call forms — FIXED (`770a47c15a`).**
>   The per-callee invalidation sites missed `c.m()` (method dispatch is a
>   different path) — a method mutating a global dict/string was still a false
>   proof. Moved invalidation to the **single chokepoint every Call node
>   passes through** (`convert_expression`'s Call dispatch, post-arguments), so
>   free functions, methods, and transitive chains are covered uniformly. A
>   naive "invalidate all globals at every call" there over-invalidated
>   non-mutating calls (`str.upper()`, `len()`) and regressed read-only-global
>   tests; fixed by a pre-pass (`collect_function_global_mutations`) recording
>   names mutated inside *any* function/method (dict subscript-assign,
>   `global X` rebind, dict-mutating method), so only those globals are
>   invalidated — never-mutated globals keep their folding, transitivity is
>   covered by construction. **Architectural note:** conversion-time tracking
>   must be invalidated wherever tracked state can change behind the converter
>   — loops, by-ref args, and now *any call form* via one chokepoint, scoped by
>   a cheap "is this global ever mutated in a function" summary.
> - **Residuals (investigated 2026-06-18).**
>   - *Mutation-collector whole-program coverage* — `collect_function_global_
>     mutations` now also scans **imported-module** function bodies (called
>     from `process_imported_module`), not just main, so the mutated-globals
>     summary covers the whole program. Sound, sweep-neutral.
>   - *R1 — cross-module global-dict mutation (deeper, NOT fixed; documented
>     false proof).* `from modx import state, mutate; mutate(); assert "b" not
>     in state` still verifies wrongly. Root is NOT the collector (now fixed)
>     but two deeper cross-module layers: (a) the imported module's global dict
>     isn't pre-typed for *its own* functions (the same Pass-0 dict-pre-typing
>     gap, but Pass 0 scans only main), so `mutate`'s `state["b"]=2` is dropped
>     (empty body); (b) cross-module global *binding* is broken — main shows
>     "Unknown variable: state" for the imported global. A focused cross-module
>     effort (imported-module global pre-typing + import-binding) — separate
>     from the (now-sound) intra-module global-mutation machinery.
>   - *R2 — `**d` unpack of a mutated global dict (pre-existing precision gap,
>     false positive).* `f(**d)` reads the conversion-time `dict_literals`
>     literal; after a real mutation the literal is correctly invalidated, so a
>     later `f(**d)` can't fold the unpack (it failed before this work too — the
>     unpack never reflected runtime mutations). Sound (spurious failure, not a
>     false proof), rare. The real fix is `**d` unpacking from the *runtime*
>     dict (bounded key scan) rather than the conversion-time literal.
> - **P0/P1 pass (2026-06-19).**
>   - *R1 cross-module global-dict mutation — FIXED (`process_imported_module`
>     now registers Dict/List-literal module globals, not just Constants), so
>     `from m import state, mutate; mutate()` then a read of `state` is sound.*
>   - *Sweep re-scan: no new false proofs* (the `SUCCESSFUL`-where-`FAILED`
>     DIFFs are a subset of the original 21, all triaged).
>   - *Call-signature false-proof whole-group — FIXED.* Signature validation
>     was fragmented (constructors/methods used `validate_call_signature`
>     [too-many + unknown-kwarg only]; free functions had a partial inline
>     check) and missed missing-required-positional, multiple-values, and
>     missing-required-keyword-only — a cluster of false proofs
>     (`github_3010_*`, `github_3015_*`: CPython raises `TypeError`/`SyntaxError`,
>     we verified). Unified: `function_required_positional` +
>     `function_required_kwonly` (free fns + methods); the missing/multiple/
>     kwonly checks added to `validate_call_signature`; free-function calls
>     routed through it (bound-method `m=obj.f; m()` excused via leading-`self`
>     detection). ~9 false proofs eliminated; 0 regressions. **Note:** these
>     `_fail` tests expect ESBMC's *exact* `TypeError:`/`SyntaxError:` message,
>     so the sweep verdict stays DIFF (our generic uncaught-`TypeError` FAILED
>     doesn't match the string) — the soundness win is not reflected in PASS.
>     Residual: `*args`+required-kwonly combos (vararg guard skips kwonly);
>     `github_3560_1`-style `split` precision (list-valued, hard) unchanged.

> **Refreshed status (2026-06-16).** **P0 (soundness) is empty.** The
> **regex/string precision track is now largely complete on the native
> backend**: precise `re.findall`/`re.split` (incl. `maxsplit`), the
> match-position intrinsics, and `Match.group(n)` capture-group extraction
> (§4 Phase 3, `fcd2001deb`) have all landed, along with the imported-module
> default-population fix (`dda00127e2`, which also benefits `re.sub` and any
> defaulted stub), empty-list annotation typing + the `smt_string`↔scalar
> typecast defensive net (`1c62587a8e`, so §9(b) is resolved), and method
> defaults on optional/union receivers. **One new robustness finding** (while
> wiring `group(n)`): `bounded_nondet_string` always returned an `smt_string`,
> which crashed the refined string solver — `re.sub` on the *default* backend
> cored. **Fixed (2026-06-16, `4e55f1d3a5`); Tier 0 is done.**
>
> **Tiered priority (supersedes the earlier P0–P6 ordering; the detailed
> sections below remain the reference):**
> - **Tier 0 — default-backend robustness. ✅ DONE (`4e55f1d3a5`).**
>   `bounded_nondet_string` is now back-end-aware (refined → `{length,data}`
>   struct, not `smt_string`) and `re.sub`'s precise lowering is gated on
>   native. Closed the `re.sub`-on-refined core and every nondet-string
>   fallback that reached the refined solver.
>   (The then-latent native `smt_string`-members-in-byte-operated-structs
>   family was later closed wholesale by the string-id handle
>   representation + strtab-aware recovery, 2026-07-20/22 — the native
>   backend is corpus-ready at full parity; see the strings plan.)
> - **Tier 1 — symex-bound timeout cluster. PARTIAL: default list capacity
>   lowered 64->16 (2026-06-17, `0bea6f8e75`).** The cluster (`dict65`,
>   `github_3684`, `list31`, `github_3626`, `github_3667_2`) is dominated by
>   **array field-sensitivity** expanding the fixed list `data` array on every
>   assignment/copy (cost linear in `PYTHON_MAX_LIST_LENGTH`) -- a probe showed
>   the `python_value` tagged-union SSA is only a *secondary* contributor.
>   Lowering the default is sound (the bound is now a *reported* model bound,
>   not silent -- see the capacity note above) and build-tunable
>   (`-DPYTHON_MAX_LIST_LENGTH=N`); it cleared the cluster (sweep 2930->2933,
>   +3, 0 regressions). **Open (principled, keep 64):** lazy/accessed-only
>   array field-sensitivity (the "only expand what we need" answer; a deep
>   goto-symex change -- `field_sensitive_ssa_exprt` needs its fields to cover
>   the whole object) or logical-length array sizing (frontend; array size is
>   part of the list type). Separately, **`python_value` field-by-field SSA**
>   ([§8](#performance)) remains a real cost for *symex-bound* benchmarks that
>   run to completion (e.g. aws_untagged), distinct from this timeout cluster.
> - **Tier 2 — precision substrates (each unblocks a whole group).** Instance
>   **`__dict__` substrate** ([§10](#descriptors): dynamic attrs / shadowing /
>   stateful descriptors / `setattr`; local-variable dynamic-attr discovery
>   landed `9f52de49ee`); **cell substrate** for escaping closures
>   ([§2](#closures)); **nested-container aliasing**
>   ([§9](#nested-aliasing)). **NB the nested-container item is UNSOUND
>   (false proofs), not a precision miss** — anonymous nested mutable literals
>   are stored by value, so repetition/concat/slice/copy/append-element lose
>   CPython aliasing. **The by-reference-at-construction fix was prototyped and
>   found EMPIRICALLY UNTENABLE** (structural `==` of wrapped elements is
>   O(width^depth)×string-solver → 60 s timeout on a 3-element list; see
>   [§9](#nested-aliasing)). Use the proportionate SOUND alternative instead: a
>   taint + element-mutation `python-model-bound` guard that keeps by-value
>   (cheap structural ops) and fires only on the actual unsound pattern (so it
>   is sweep-neutral — the false proof is corpus-invisible today). Do NOT
>   pursue the byref substrate.
> - **Tier 3 — regex/string finish.** On the DEFAULT backend (no `--cvc5`), a
>   constant pattern+subject now decides precisely via a conversion-time matcher
>   folded in the refined solver: **Match()/None** (`aa71a43868`),
>   **inline-flag `(?i)`/`(?s)` patterns + `flags=` IGNORECASE/DOTALL routing**
>   (`31f4cabfa2`), and **Match.start/end/span/group(0) positions + re.sub
>   replace-all** (`c7733c5739`). All +0-regression sweeps (the corpus regex
>   wins came from Match()/None, +12). Remaining: literal-symbolic patterns
>   ([§4](python-frontend-strings-plan.md#regex)); **re.findall / re.split stay a sound over-approximation on
>   the default backend** — they chain positions through a loop whose `from` is
>   the previous (solver-symbolic) `end`, which cannot constant-fold at solve
>   time (a single list-returning intrinsic would be needed); the deep
>   refined-solver gap (SYMBOLIC subjects stay sound nondet; precise on native).
>   `flags=` ARGUMENT precision for non-inline use is sound nondet (concat
>   wall; zero corpus value). **Deferred/research-grade:** regex Phase 4
>   (greedy/variable-length group framing), refined-backend regex axioms
>   (Wave 3), symbolic `count`/`rfind` bounded loops (perf-gated).
> - **Tier 4 — capability & breadth.** Async result-binding ([§13](#async),
>   small live bug); module breadth ([§6](#modules), ranked by corpus import
>   frequency); higher-order residual ([§12](#higher-order): named-container
>   callables); icontract multi-level Liskov + C3 MRO ([§11](#icontract)).
> - **Tier 5 — blocked / point precision / maintenance.**
>   `--python-check-annotations` default-on ([§7](#check-annotations), BLOCKED
>   on core); JBMC native `smt_string` (P4); point precision (`complex` C/D,
>   `math` domains, `nondet_list4/5`); P5 re-checks.
>
> **Recommended sequence:** (1) Tier 0 `bounded_nondet_string`; (2) Tier 1
> `python_value` SSA; (3) Tier 2 instance-`__dict__`; (4) the Tier 3 regex
> finishers + Tier 4 async binding (contained, high-visibility); (5) the
> remaining Tier 2 substrates, then breadth.
>
> **Container capacity is now a CHECKED BMC bound (soundness; landed
> 2026-06-17, prerequisite to Tier 1).** `PYTHON_MAX_LIST_LENGTH` (64) was an
> *unchecked* truncation point: append/insert/comprehension reported it
> (`python-model-bound` assert + path cut), but list repetition `l*n`,
> concatenation `a+b`, `extend`, augmented `+=`/`*=`, and `list(iterable)` set
> `length` past capacity and silently filled only 64 data slots, so a valid
> in-length read past slot 63 returned unmodelled nondet (a potential false
> proof). Closed in two layers: producer-side guards (`emit_count_capacity_guard`
> at repetition/concat/extend, `971fc5d860`) report+cut at the growth point;
> and an **access-level catch-all** (`emit_index_capacity_guard` at the
> list-subscript read chokepoint, `26efa370d9`) reports+cuts whenever a valid
> index (`idx < length`) reads past the modelled array, covering EVERY producer
> incl. `+=`/`*=`/`list()` and the read side — and since every *observation* of
> over-capacity data is a read, this is the soundness backstop. A normal
> out-of-range access (`idx >= length`) stays a plain IndexError (not
> misreported); a grown literal array uses its actual size. So lowering/tuning
> the capacity (or logical-length sizing / lazy array field-sensitivity — the
> Tier 1 perf levers) is now sound: hitting the bound is *reported*, like an
> unwinding assertion, and raising the bound clears it. The default
> `PYTHON_MAX_LIST_LENGTH` was lowered 64->16 (Tier 1, `0bea6f8e75`); it is
> `#ifndef`-guarded, so `-DPYTHON_MAX_LIST_LENGTH=N` at build time raises it
> (the array capacity is a compile-time type size, so it cannot be a runtime
> flag — a runtime flag could only ever *lower* the effective bound).
> **Dict/set extended (2026-06-17, `2f31b89204`).** Set was a genuine FALSE
> PROOF (a 64-bit bitmap over `[offset, offset+64)`; an out-of-range element was
> silently dropped, so `100 not in {0, 100}` held): every set element-ADD
> producer (literal, `set(iterable)`, `set.add`) now guards `0 <= elem < 64`
> (`emit_set_range_guard`) — sets cannot use a read backstop since the element
> is lost at construction. Over-capacity dict *literals* are guarded at
> CONSTRUCTION (report + cut + cap), covering downstream reads and iteration in
> one check (chosen over a per-`d[k]` read catch-all, which timed out heavy
> nondet-dict tests); dict insert/comprehension were already guarded.
> **Residual (not soundness gaps):** an *eager* list write-side report (the
> subscript-WRITE paths are scattered; a silent over-cap write is only
> observable via the guarded read — verified); dict `update`-past-cap and set
> comprehension / set binary-ops (`|` of two sets) as lower-frequency producers
> on the same `emit_count_capacity_guard` / `emit_set_range_guard` mechanisms.


**P0 — Soundness (always first).**
- ~~**Return-type inference erases `None` from `X`-or-`None` returns**~~
  ([§0](#false-proofs)): **RESOLVED (2026-06-14)** — imported-module,
  two-statement, and conditional-expression (`IfExp`) forms all preserve `None`
  now; sweep fallout-neutral.
- ~~**`github_3647_9_fail`**: dict-mutation-during-iteration~~
  ([§0](#false-proofs)): **RESOLVED (2026-06-14)** — CPython-faithful size
  check at each `__next__`; sweep PASS 2929→2930, 0 regressions. **P0 is now
  empty.**

**P1 — Native robustness (crash on valid code).**
- ~~**`bounded_nondet_string` returns `smt_string` on every back-end → refined
  string-solver crash**~~ — **RESOLVED (2026-06-16, `4e55f1d3a5`).** The helper
  is now back-end-aware: native → `smt_string` (unchanged); refined → a
  `python_string` `{length,data}` struct nondet with its length pinned to the
  solver-visible length and bound to `[0, PYTHON_MAX_STRING_LENGTH]` (mirrors
  `nondet_str`'s refined path). One fix covers every nondet-string fallback
  site (`re.sub`, the `str`-builtin / `call_method` / `call_user` fallbacks).
  `re.sub`'s precise lowering is also gated on native (it builds an `smt_string`
  intrinsic, the wrong representation on refined). `re.sub` on the default
  backend was coring in `add_axioms_for_length`; it now verifies soundly. Test
  `regex-sub-refined-no-crash` (default backend).
- ~~**`re.*` + `len(str)` model-parse crash**~~ — **RESOLVED (2026-06-15,
  `abbea1ae6d`).** Root cause was an **unbounded** `input()` smt_string: the
  solver could pick a length-2^63 string, wrapping `len()` negative (signed
  64-bit) and forcing a `(witness …)` model CVC5/the parser couldn't read.
  Fixed by bounding `input()` to `[0, PYTHON_MAX_STRING_LENGTH]` under the
  native backend (refined unchanged) + a defensive `parse_struct` empty-string
  fill for `smt_string` components. `re.search(p,s); assert len(s)>=0` now
  verifies SUCCESSFUL and `len(input())>=0` is sound. Test
  `regex-len-native-no-crash`.
- ~~**`smt_string` members in byte-operated structs**~~
  ([#native-byte-ops](python-frontend-strings-plan.md#native-byte-ops)): the dict by-reference *mutation* crash
  is **RESOLVED** (the Any-container promote+write-back routes the dict through
  a clean typed view, no byte op); only a latent general `smt_string`-in-byte-op
  gap remains with no corpus instance.

**P2 — Back-end capability parity (two tracks, both first-class).**
- *Refined track — default back-end toward SMT parity (kept, not downgraded):*
  - constant-pattern **regex precision under refinement strings** — the proper
    fix for the `re*` benchmarks now nondet under the default back-end
    (string-refinement regex axioms; [§4](python-frontend-strings-plan.md#regex) "Wave 3", research-grade);
  - **membership convergence** (`not_contains` existential-witness
    instantiation) and **lexicographic ordering**;
  - **producing-op precision** (slice / `replace` / `repeat`) under refinement.
- *SMT track — native reach ([§3](python-frontend-strings-plan.md#strings)):*
  - **LANDED (2026-06-14):** case mapping `upper`/`lower`/`casefold`/`swapcase`
    (per-char `str.to_code`/ASCII-arithmetic/`str.from_code` + concat);
    `count`/`rfind`/`rindex` (constant subjects fold; symbolic forward
    find/index already lower to `str.indexof`); string `repeat` `s*n` for a
    constant `n` (n native concats). **Structural fix:** native `smt_string` is
    not a struct, so string methods were missing the struct-gated dispatch and
    *all* fell through to nondet (even constants); the fix routes them via the
    `native_supported` set into `try_string_method`. **Perf caveat:** the
    per-char / concat shapes are precise but a *fully-symbolic* subject combined
    with a `len()` query inherits the CVC5 str perf cost (constant /
    assume-pinned subjects are fine; native corpus 0 crashes).
  - still nondet (sound) under native — **fix shapes (2026-06-15 desk plan):**
    - `title` / `capitalize` — **LANDED (2026-06-15, `9b5d3cc174`)** as
      position/word-boundary case maps (title upper-cases the first letter of
      each word, i.e. an index whose predecessor is not an ASCII letter).
    - `strip(chars)` — **LANDED (2026-06-15, `b477ced78d`)**: symbolic
      strip/lstrip/rstrip with a constant char-set, via the whitespace-strip
      maximal decomposition parameterised by a `[chars]` regex class (reusing
      the match/fullmatch intrinsics). `str(float)` — **already sound** (no
      work): literal floats fold; symbolic floats are a sound nondet string.
    - symbolic `count` / backward `rfind`/`rindex` — bounded `str.indexof`
      loops; same shape as the list-valued split loop ([§4](python-frontend-strings-plan.md#regex)), but
      perf-heavy on fully-symbolic subjects, so gate/measure before enabling.
    - `split` (list-valued) and `repeat` with symbolic `n` (nonlinear) — see
      the list-valued plan ([§4](python-frontend-strings-plan.md#regex)) and keep `repeat`-symbolic nondet.

**P3 — Regex reach (SMT path; [§4](python-frontend-strings-plan.md#regex)).**
- **Soundness hardening — LANDED (2026-06-14).** The shared
  pattern→SMT-LIB-regex translator (`src/solvers/strings/python_regex_to_smt`)
  underpins *every* precise regex decision, so a mistranslation is a group-wide
  soundness hole. Fixed a cluster of over-matching bugs (anchors `^`/`$` were
  stripped then ignored; `.` matched `\n`; negation `[^…]`/`\D`/`\S`/`\W` used
  bare `re.comp`, accepting `""` and multi-char strings; control escapes used
  literal `\n` instead of `\u{a}`; `\A`/`\Z` became literals; `{m,n}` with
  `n<m`). Also fixed the **a-prime fallout**: an untranslatable/symbolic pattern
  emitted a definite `bv0` ("no match"), which the post-a-prime stub turned into
  an always-`None` false proof — now a fresh nondet (both branches reachable).
  Tests `regex-translator-soundness`, `regex-unsupported-pattern-nondet`.
- **Still to do (precision)** — plans below (CVC5-validated 2026-06-15 spike):
  - **List-valued ops — `str.split` / `re.split` / `re.findall` (PLANNED;
    `str.split` constant + sound-symbolic LANDED 2026-06-15, `2b405dfef1`).**
    `str.split` now folds precisely for constant subjects under the native
    backend (it was gated out of `native_supported`) and returns a sound
    length-bounded nondet list for symbolic subjects.

    **Sound floor for `re.findall` / `re.finditer` / `re.split` — LANDED
    (2026-06-15, `72ef692453`).** These previously returned `[]`
    unconditionally, which was *unsound* (iterating the result silently checked
    nothing → missed bugs), not merely imprecise. They now return a sound
    bounded nondet list (`nondet_list`; strings for findall/split, `Match`
    objects for finditer), closing the missed-bug class on both backends.
    Length is bounded (8) — a BMC limit like loop unwinding.

    **Match positions — Phase 1 LANDED (2026-06-15, `1e52da2ca5`).** The
    match-position intrinsic (`__cbmc_re_search_start/_end`) is implemented per
    [python-frontend-regex-position-plan.md](python-frontend-regex-position-plan.md):
    `Match.start()/end()` and `group(0)` are precise for fixed-length patterns
    on constant subjects under the native backend (bounded leftmost-start scan,
    spike-confirmed leftmost-sound), with a sound nondet floor for
    variable-length / symbolic / refined-backend (the perf cliff — symbolic
    feasible only to ~16 chars — keeps the precise path gated to constant
    subjects). **Phase 2** (precise `re.findall`/`re.split` via a `from`-driven
    bounded loop) and **Phase 3** (`group(n)` decomposition) build on it. The
    clean `bounded list-return` mechanism — a loop `i in [0, N)` using
    `str.indexof(subject, sep, pos)` for the next separator/match position and
    `str.substr` to extract each segment, accumulating a `list[smt_string]` of
    up to `N` elements (`N` = unwind bound; exact for constant subjects) — uses
    the match **start/end positions** now provided, or the current `__cbmc_re_*`
    intrinsics do not return (bool-only). `str.split` with a *literal* separator
    can use `str.indexof` directly (no regex positions) and is the tractable
    **Phase 1**; `re.findall`/`re.split` Phase 2 requires either adding a
    position-returning regex intrinsic or restricting to fixed-length patterns
    (lowered to `str.indexof` of the literal). `findall` is the dual of split
    (collect matched segments rather than the gaps).
  - **Group extraction — `m.group(n)` (LANDED, `fcd2001deb`).** Models a
    match's groups by **`str.++` decomposition**: a fresh `String` per
    non-literal fragment `gi`, asserting `matched == frag0 ++ frag1 ++ …` with
    each `gi` constrained by `str.in_re` of its sub-pattern, and `group(i)` the
    i-th group's `gi`. **Soundness:** the decomposition *over-approximates* —
    `gi` ranges over every valid split, so reading it explores all framings.
    No uniqueness *gate* is needed for soundness (an earlier plan thought one
    was): a specific-value property like `group(1) == "12"` is provable only
    when the split is uniquely pinned (e.g. `(\d+)-(\d+)` on `"12-34"` — the
    `-` forces `("12","34")`), and stays *unprovable* (sound) when ambiguous
    (`a(.*)b` on `"axxbyyb"`, or `(\d+)(\d+)`), while invariants that hold for
    all framings (`len(group(1)) >= 1` via `in_re`) still prove. The work lives
    in `smt2_conv` (the constant pattern is recoverable only post-constant-
    propagation, not in the front-end for an imported-module stub param); the
    segmenter `python_regex_segment_groups` bails to the nondet floor on
    alternation / quantified / nested / named / non-capturing groups, anchors
    and back-references. Matched text must be pinned: `fullmatch` (whole
    subject) always precise; `search`/`match` precise for fixed-length
    patterns, sound nondet otherwise. See doc/python-frontend-regex-position-
    plan.md Phase 3. PLR: `re` groups are leftmost-longest (the precise subset
    coincides).
  - **Literal-symbolic patterns** (segment list + `str.to_re` holes; anchors
    now soundly modelled, so the embedded-anchor bail is the only caveat).
- **Compilation flags — inline-flag precision LANDED (2026-06-15);
  `flags=` argument precision TODO.** Architecture (per review): flag handling
  stays out of the SMT back-end — the back-end understands the *regex*
  inline-flag syntax `(?i)`/`(?s)` (language-neutral), not a CPython flags
  bitmask. The translator parses a leading inline-flag group and applies
  IGNORECASE (ASCII case folding) / DOTALL (`.`→allchar), bailing to nondet on
  a/L/m/u/x; `extract_literal` folds `str.++` of constants so concatenation-
  built patterns are still recovered; imported-module constant attributes fold
  (re.IGNORECASE → 2). So `re.search("(?i)abc", s)` / `re.compile("(?i)abc")`
  and `(?s)` are precise. The `flags=` *argument* still routes through the
  stub's sound nondet floor (was unsound before — the flag was dropped). The
  clean precise design is: front-end folds the Python flag bits into an
  inline-flag prefix on the pattern. It is blocked by front-end constant-
  propagation: the prefix-building folds for literals but not through the stub's
  `flags` parameter (a param `flags & bit` conditional becomes a symex branch
  whose string merge is not a constant, so `extract_literal` can't recover it),
  and the C++ front-end only sees a conversion-time constant at the direct call
  site, not through the stub. Closing it needs either call-site folding of
  `re.<method>(p, s, re.X)` (where `re.X` already folds) or a constant-fold of
  the stub's prefix construction.
- **`re.sub`/`subn` — LANDED (2026-06-14).** Precise via `str.replace_re_all`
  on the sound subset only: CVC5's `str.replace_re_all` is leftmost-*shortest*
  whereas CPython `re.sub` is greedy (leftmost-longest), so they coincide iff
  the pattern is constant, anchor-free and **fixed-length ≥ 1** (forced match
  length ⇒ greedy = shortest, no empty matches), the repl is a constant literal
  (no back-references/escapes), and `count == 0`. Outside the subset → sound
  nondet string. Added `python_regex_fixed_length`/`python_regex_to_smt_body`,
  the `cprover_string_re_sub_func` intrinsic, and three general call-dispatch
  fixes (the stale `re` catch-all no longer shadows sub/subn; module and
  positional class-method dispatch now apply trailing default arguments).

**P4 — Cross-front-end (Java).**
- **JBMC native-SMT-string mode**: `java.lang.String → smt_string`, reusing the
  shared `smt_string` type + `str.*` lowerings + `expr_initializer` /
  `boolbv_width` / `pointer_logic` handling (a spike adds Java front-end wiring;
  no shared-code shift needed).

**P5 — Maintenance / re-checks.**
- CVC5 perf edge: `str.in_re` + `len()` on the same symbolic subject can time
  out. Re-check string-keyed dict workarounds ([§9](#precision), e.g. the
  `counter == -1` / `popitem()` items) under **both** back-ends.

---

## 0. Soundness-direction gaps (verified false proofs) — TOP PRIORITY  {#false-proofs}

> **Current state (2026-07-16).** The canonical, categorised list of every
> soundness item lives in the
> [architecture doc master inventory](python-frontend-architecture.md) — see its
> **CURRENT STATE (2026-07-16)** header and the dated changelog notes; this
> section is the chronological design log.
> **No known false proofs remained on ANY axis** at that date (oracle, both
> standing gates, WIDE negated AND WIDE value sweeps at 3000 seeds). **Later
> finding (2026-11-29):** problem report items 01, 03 and 07 are false
> proofs of representation choices the sweeps did not exercise; see
> [section 16](#architecture-candidates). Whole-groups closed since the 2026-06-30 note (all
> validation-gated, CORE lock-in): the **value-computation** campaign; the
> **reassignment stale-tracking whole-group** — consolidated into
> `invalidate_reassigned_symbol` (cbmc `65a47547ef`), audited across every
> reassignment construct, later extended to try-`else` (`5321a713c4`); the
> **concrete-slot-punning whole-group** — FULLY closed via targeted
> slot-widening at the creation site (list element: every store form; attribute
> field: init + external stores; see the coercion-boundary audit table); the
> **generator consumption-state cluster** — every channel now sound, incl. the
> func-consume cursor havoc (`8115f204c1`); and **def-time default-argument
> evaluation** (`ccc371931d`) — the last deferred residual. A fully PRECISE
> generator-OBJECT model remains future work (plan §1) but is a PRECISION item —
> every generator channel is sound. The 2026-07-14/16 real-world corpus
> campaign additionally closed the **UNSAT-vacuity GLOBAL false-proof class**
> (string-emitter scope invariant: six vectors, one historical sweep PASS
> proven vacuous), the **safe_address_of** symex-crash class, made
> TypeError/AttributeError obligations **handler-aware** (PLR §8.4 catch-alls
> honored), and added **PEP 649 version-dependent annotation semantics**; the
> remaining real-world **pv-provenance/iteration** residual (4 boto3 FPs) is
> the same architectural family as the generator-object model — see §1's
> per-instance-provenance note.
> The **3 intrinsic residuals** (`ORACLE-INTRINSIC`): the annotation-laundering
> pair — `004` (arg), `ty-010` (return-annotation) — caught under opt-in
> `--python-check-annotations` (the former third member `007` list-element is now
> CLOSED by the slot-pun widening); and `d1` (int→float at a
> call boundary, out of the PyHard subset).
> Closed over the arc (each whole-group, validation-gated, CORE lock-in): the
> reference-semantics-for-instances instance-identity cluster; binop eval-order
> (forward AND mirror); `@property` setters; shift/bitwise + both-union operand
> obligations; tuple-unpack arity; method mutable-default sharing;
> `dict.get`/`pop`/`setdefault` default type; fixed-tuple slicing;
> `del`+`__getattr__` retype; the **dunder-protocol-missing** group (9 sites);
> **format-spec** validation (3 sites); **comparison/ordering** (missing-dunder +
> mixed-category); **hashability** (dict key / set element); **@dataclass**
> construction (arg→field binding, also −59 false alarms); **dunder-return
> contracts** (`__len__`/`__str__` type, `__len__` negative value); the
> **builtin-edge** family (divmod/ord/round/sum/join/int(inf|nan)/encode/iterate-
> scalar); and the soundness corner-cases (`set().pop()` masking-assume).
> The dated entries below are retained for design rationale.

**Standalone PLR re-audit (2026-06-26).** A differential pass (~255 generated
probes under CPython vs cbmc) fixed one correctness false proof and pinned five
new narrow ones as KNOWNBUG regression tests:
- **FIXED — float floor division `//`** computed as true division (no floor:
  `7.0 // 2.0` proved `==3.5`); now floored (`float-floordiv-correct`, CORE).
- **FIXED (2026-06-26) — extraction-then-mutate via annotation**: `r: list =
  c[i]; r.append(x)` now records `extracted_container_alias` on the AnnAssign
  path too, so the havoc-on-mutation guard fires (`annotation-extract-mutate-guarded`, CORE).
- **FIXED (2026-06-26) — method-call argument tag obligation**: the main method
  param-binding now routes through `coerce_call_argument` (not raw
  `safe_typecast`), so the provenance-gated TypeError obligation fires at method
  calls too (`method-arg-tag-obligation`, CORE).
- **OPEN** (each a KNOWNBUG; the fix sketch in parentheses):
  - `float-bitwise-typeerror-knownbug` / `sequence-mul-float-typeerror-knownbug`
- **FIXED (2026-06-26) — non-numeric operand TypeErrors (P1.1, whole-group)**: a
  concrete float operand to `& | ^ << >> ~`, and `seq * float` repetition, now
  raise TypeError via a unified operand-type obligation in convert_bin_op /
  convert_unary_op (concrete-float-only, so set bitwise is unaffected).
  `float-bitwise-typeerror`, `sequence-mul-float-typeerror` (CORE).
- **FIXED (2026-06-26) — positional-only param passed by keyword**: recorded
  per-function (`function_posonly_params`) and flagged in the shared
  `validate_call_signature` (a `**kwargs` callee correctly absorbs the keyword,
  no FP). `positional-only-kwarg-typeerror` (CORE). **All five re-audit findings
  are now closed**; the remaining open false proof is the per-instance-identity /
  aliasing cluster (see the P2 note above).

**Narrowing-invalidation cluster sweep (2026-06-28).** Swept the cluster for
cheap sound-guard closures (like the `__setattr__`/`__getattribute__` over-approx).
Findings:
- **CLOSED — enum `.value` after a member retag** (`enum-value-after-mutation`
  now CORE): two coordinated fixes — a HETEROGENEOUS enum's value type is now
  `python_value` (union), and `.value` resolves on an enum-typed **variable**
  (`enum_member_vars`) *and* **field** (`enum_typed_fields`) to the stored member
  value. A retagged member used at the wrong type now routes through the
  operand/tag obligations. Also fixed the common precision gap (`c = C.R;
  c.value`). Tests `enum-var-value-precision`, `enum-var-retag-typeerror`.
- **NOT a cheap guard — context-manager `__enter__`/`__exit__` field mutation is
  the SAME root as composition/instance aliasing**: a class instance bound to a
  CONCRETE-class-typed param/field (`t: SomeClass`) is value-COPIED (identity
  lost), so a mutation through the holder is invisible to the original (verified:
  even a plain int mutation is lost). The Any-typed path preserves identity
  by-address. So `context-manager-enter-mutation-knownbug` unifies with
  `instance-aliasing-knownbug` / `shared-object-aliasing-knownbug` — all close
  together with a reference-semantics-for-instances effort (the high-value
  whole-group play), not a per-feature guard.

**Reference-semantics-for-instances PLAN (2026-06-28).** *(COMPLETED 2026-06-28 —
Phases 1+2+3 landed; all five cluster pins are now CORE [`instance-aliasing`,
`instance-field-aliasing`, `shared-object-aliasing`, `instance-return-aliasing`,
`context-manager-enter-mutation`]; oracle baseline dropped 22→17. See the
COMPLETE [instance ref-semantics plan](python-frontend-instance-reference-semantics-plan.md).
The "now pinned as KNOWNBUG … to flip to CORE" wording below is the design-time
state.)* The cluster above is now
designed and phased in
[python-frontend-instance-reference-semantics-plan.md](python-frontend-instance-reference-semantics-plan.md):
instances are by-value at the three remaining copy sites (local assignment,
field store, return) while params/`self` are ALREADY by-reference pointers and
the Any path is by-address. The fix extends pointer-reference representation to
those sites (phased: return → local-alias → field/composition, each
validation-gated). Pinning suite landed: CORE guards + KNOWNBUG acceptance
criteria. Perf gate per phase: single-level instance pointers are already
default+fast; deep-composition `==` is the risk to measure (the ref_mutables
cliff).

**P2 composition-aliasing investigation (2026-06-26).** Surfaced a *simpler*
sibling of the composition false proof: **direct instance aliasing** `b = a;
b.x = 99; read a.x` (cbmc value-copies the instance at a top-level `b = a`
assignment) — pinned `instance-aliasing-knownbug` (+ oracle corpus). The natural
lead — extend the list/dict `alias_targets` pointer mechanism to class instances
— was spiked and **does not work as a one-line change**: instance attribute
read/write does not route through the alias pointer the way list subscript does
(the per-instance-identity / attribute-field-reference problem the ref-semantics
spike flagged as not-viable-as-default). **The viable sound fix is a
havoc-on-mutation guard** (the same shape as the extraction-then-mutate guard:
record `b = a` instance aliases; on a mutation through either alias — attribute
assign or a mutating method call — havoc the other so a later read is nondet,
sound over-approximation). This closes the `b = a` case without true reference
semantics; the composition-via-constructor-parameter case
(`shared-object-aliasing-knownbug`) needs the same guard generalised to
aliasing through parameters/attributes. Deferred to a focused effort (the guard
must avoid over-havocing common instance-passing patterns — validation-heavy).

**Update (2026-06-26, second round).** Re-attempted the *precise* path more
thoroughly (promote `b = a` instance to a pointer in convert_assign AND deref
alias-promoted instance pointers in convert_name, gated on `alias_targets` so
`self` is untouched). It STILL did not propagate: the goto shows `b := a` is a
plain struct **copy** emitted by a symbol-creation path *upstream* of the
`alias_targets` block, so neither the promotion nor the deref fires. Conclusion:
precise instance aliasing is a genuine **reference-semantics project** (instances
must be heap/pointer objects, like the container ref-semantics that is opt-in
only), not a point fix. The havoc-guard remains the only contained *sound* option
but carries a real precision cost on the **common** `obj2 = obj1; obj2.mutate();
obj1.use()` pattern (reading shared state through the other alias). Both options
are tradeoffs, not quick fixes — so the false proof stays pinned
(`instance-aliasing-knownbug`, oracle baseline) pending a dedicated reference-
semantics-for-instances effort or an accepted havoc-guard precision tradeoff.

**P1 tractability finding (2026-06-25, evening).** Investigated the two
candidate "tractable" false proofs; neither has a clean DEFAULT-mode fix:
- **The ty Any-laundering cluster (004/005/007) shares ONE root** — a wrong-typed
  value crosses a declared-type boundary (call param, `list[int]` element via
  `append`, dict value) and is coerced to the declared type, *losing* its actual
  type, so a later use as the declared type does not fault (the concrete
  `"s" + 1` IS detected directly — the value just is not typed str at the use).
  Catching this by DEFAULT is precision-bounded: storing/passing a mismatched
  value is legal Python (the error only arises on a *use* as the wrong type), so
  a default obligation false-alarms on code that never misuses it (the
  `greet(42): pass` lesson). The correct home is opt-in
  `--python-check-annotations`. **DONE (2026-06-29):** the flag now catches the
  argument boundary (004), the `list.append`/`insert` element boundary INCLUDING
  a call arg `xs.append(src())` (007, via the callee's static return type -- no
  double-eval), and the `dict[K,V]` value-store boundary (`d[k] = v`). All
  opt-in, default UNCHANGED (0 sweep regressions), runtime-tag/concrete-type
  guarded (Any element/value types and genuinely-matching values never
  false-alarm). **Remaining:** `005` is NOT an annotation case (no annotation) --
  it is `{}.get("k", "s")` returning the dict's inferred concrete value type
  (int) instead of `value_type | type(default)`, a separate DEFAULT-mode
  `.get`-return-union precision fix. **DONE (2026-06-29):** `dict.get`/`dict.pop`
  `(k, default)` now return `value_type | type(default)` -- a provably-absent key
  (empty/constant-miss) returns the default in its OWN type, a present constant
  key returns the value, and the symbolic case returns a python_value union. 005
  resolved in DEFAULT mode (oracle 12 -> 11), 0 sweep regressions. `setdefault`
  (which also INSERTS the default) was the remaining group member: **DONE
  (2026-06-29)** -- the empty-dict-value prescan now infers the value type from a
  setdefault default in an assignment (`v = a.setdefault(k, d)`), so the dict
  value type accommodates type(default); the default is stored AND returned in
  its own type, consistently (the return and a later d[k] read agree). The whole
  get/pop/setdefault default-fallback group is now closed (the heterogeneous
  same-dict case -- int values AND a str default -- stays the pre-existing
  first-use-wins inference limitation). And making the (now-complete)
  check-annotations flag default-on
  is the deferred (B) policy decision (the benign-false-positive tradeoff).
- **Default-on MEASURED + DECLINED (2026-06-29).** Ran the full sweep with
  `--python-check-annotations` forced on: **34 regressions / 2718 (~1.25%)**,
  almost all the IRREDUCIBLE benign class (CPython does not enforce annotations
  and the value is used per its ACTUAL type, so CPython never raises -- e.g.
  `x: int = b.f()` where `f()->str` then `assert x=="Woof!"`; `div: int = 1/count`
  true-division float). A boundary obligation cannot distinguish "misused (real
  bug, sound to catch)" from "used per actual type (benign)" without use-site
  flow analysis. Default-on therefore declined; opt-in remains the home.
- **Opt-in precision improved (2026-06-29), FP 34 -> 27.** Of the 34, ~7 were
  CHECK imprecisions (not benign): (1) a `python_value` union component (the
  container ABCs Sequence/Iterable/Mapping model as Any) now satisfies the union,
  so a list arg to `Sequence[str] | None` is accepted (a list IS a Sequence;
  sequence_2/3/4); (2) the list-append + dict-value-store checks now gate on
  EXPLICIT container annotation provenance (variable_annotations), so an inferred
  empty `[]`/`{}` (e.g. `setdefault(1, [])`) is not flagged (dict_setdefault_list).
  Both PLR-safe (suppress-only). The remaining 27 are the irreducible benign class.
- **Tuple-unpack arity — FIXED (2026-06-29).** `a, b = (1,)` (and ty-015`s
  `a, b = make()` returning the fixed `(1,)`) silently skipped the missing `_i`
  field; a fixed-arity mismatch is now a definite ValueError (gated on no Starred
  target). Oracle ty-015 resolved. (Residual: starred unpack from a TUPLE literal
  rhs `first, *rest = (1,2,3,4)` is a pre-existing spurious FAILED -- the starred
  path only expands a LIST rhs; separate, not a regression.)
- **Both-union strictly-numeric binop — FIXED (2026-06-29).** `p.a - p.b` where
  BOTH operands are tagged unions retagged to str now emits the operand-type
  TypeError obligation (Sub/Div/FloorDiv/Pow only -- Add/Mod/bitwise excluded:
  concat / str %-format / set ops are valid). Oracle a12 resolved. Same
  obligation block as the b3/b5 shift fix (one coherent operand-type group).
- **`a10` mutable-default shared state in a METHOD — FIXED (2026-06-29).** A
  method`s mutable (list/dict/set) default is now frozen into a static-lifetime
  symbol with a once-only module-init (queued in convert_class_def, guarded per
  class::method::index, flushed at the start of convert_module_body) -- so it is
  evaluated once and SHARED across calls and instances (PLR §8.7). Annotated
  method defaults accumulate precisely (call1==1, call2==2, ...). Oracle a10
  resolved. (UNannotated method defaults bind through a separate Any path and do
  not yet accumulate -- pre-existing limitation, not a regression.)
- **`c2` TypedDict del through a call — DEEP, OPEN.** `del p["x"]` inside
  `rm(p)` does not propagate the deletion to the caller`s dict, so a later
  `pt["x"]` misses the KeyError. Root: dicts are shared by-reference for
  EXISTING-key value modifications (`p[k]=v` propagates) but NOT for STRUCTURAL
  mutations -- adding a new key (`p["z"]=9`) or deleting one (`del p["x"]`)
  through a call does not cross the boundary. This is the documented partial
  dict-by-reference barrier (length/keys arrays not shared across the call), the
  same representation limit as the dict-value-byref work. Deferred.
- **`ty-010` slice of `tuple[int, ...]` then a str method — DEEP, OPEN.**
  `tuple[int, ...]` is modelled as `python_value` (Any), so `t[1:]` is Any and a
  `-> str` return annotation is trusted, so `f(...).upper()` is accepted. Needs a
  real variable-length-tuple model (symbolic length + element type) so the slice
  is a tuple, not Any. Deferred. **Adjacent gap — FIXED (2026-06-29):** a str-only
  method (`upper`/`lower`/...) on a CONCRETE non-str built-in receiver
  (`(5).upper()`, `[1,2].upper()`, `(1,2,3).upper()`, `{}.strip()`) now raises
  AttributeError. Gated to avoid FPs (only str-only names -- not count/index;
  not Any/str/bytes=list[uint8]; not user-class instances). 0 sweep regressions.
  This closes the CONCRETE-receiver class; ty-010 itself (the Any-erasure variant
  via `tuple[int, ...]`) still needs the var-tuple model.
- **`a17` same-expression eval-order × union-retag** (`e.gm() + e.x`) is a niche
  union-tag sequencing subtlety (the int-typed version is already correct;
  swapped operands `e.x + e.gm()` already agree with CPython) — not a localized
  fix. Left as KNOWNBUG.

**Union-return-path precision bug — FIXED (gated widen).** A function
with a concrete return annotation (`-> int`) and a return path that yields a
union/Any value (`return x` where `x: int|str`) puns that `python_value` into
the concrete int return slot, corrupting the value read on the *other* (taken)
path too -- `def g(x:"int|str")->int: if isinstance(x,str): return len(x); return x`
mis-evaluates `g("abc")` (returns the wrong value, a SOUND spurious failure).
Root: with an annotation, `infer_return_type_from_body` is skipped and the slot
is the concrete annotated type; the no-annotation path (which widens to
python_value) is correct. **Fix shape:** widen the slot to python_value when a
return path genuinely yields one -- but the naive `is_python_value_type(inf.type)`
gate over-fires on **forward/recursive calls** (mutual recursion `-> bool`
regressed: the inferer returns python_value from *uncertainty* about an
unresolved call, not a genuine union). A safe fix must distinguish a genuine
python_value-VALUE return from inferer uncertainty (e.g. flag a `return <union
param>` specifically, excluding `return <call>`). Sound either way (precision only). **Fixed:** added
`inferred_returnt::saw_python_value_return`, set only at a genuine
`return <union/Any param>` site (NOT the call-uncertainty path), and widen the
annotated slot to python_value only when that flag is set -- so `g("abc")` is
precise and mutual recursion (`forward-declaration4`) is not regressed. Guard:
`union-return-path-precise`.

**P4 enum `.value` finding (a13).** cbmc does not track enum-member
**reassignment** for `.value`: after `j.s = S.B`, `j.s.value` does not read
`S.B.value` (`j.flip(); assert j.s.value == 2` FAILS -- a precision miss; the a13
false proof, `.value` used as int after a flip to a str-valued member, is the
soundness face of the same gap). Refined (2026-06-26): enum members are represented **as their value** (`j.s == 2`
and `j.s == S.B` both hold after `j.s = S.B`; field reassignment IS tracked, and
constant `S.B.value` works). The ONLY broken case is `.value` on a **runtime**
enum value (`j.s.value`): the `.value` handler matches only the literal
`EnumClass.MEMBER.value` AST shape. Since a member IS its value, the precise fix
is `j.s.value → j.s` -- but it must fire ONLY when the receiver is enum-typed
(`j.s` is stored as a plain int, so `.value` on a non-enum int must stay an
AttributeError), and there is no value-level enum marker nor a (class,field)→
annotation map to detect that. So the fix needs enum-type tracking
infrastructure (a value-level enum tag or a class-field-annotation map) -- a
scoped enum-modelling task, not a clean over-approximation. Left as KNOWNBUG
(a13); the soundness face is `j.s.value - 1` reading a str member value.



**Any/union tag-obligation — status + the call-boundary blocker.** The
arithmetic OPERATOR tag obligation already exists and works (a union/Any operand
with a non-numeric runtime tag raises TypeError on +,-,/,//,%,**; no false alarm
on a genuinely-numeric value or isinstance-guarded code). The SUBSCRIPT
obligation landed (scalar receiver = definite TypeError; python_value receiver
must be a container/CLASS tag). The CALL-BOUNDARY obligation (binding a union/Any
arg to a concretely-typed scalar parameter, which `coerce_call_argument` ->
`unwrap_value` does with no tag check) is now **ENABLED via annotation
provenance**. `explicitly_annotated_params` records the parameter symbol ids
whose type came from a GENUINE source annotation (vs the default Any or a
call-site-INFERRED type); `coerce_call_argument` emits the tag obligation only
for those. This sidesteps the earlier blocker -- lambdas / unannotated params
default to a scalar type yet truly accept Any, so they are excluded
(`keep([A(),B()], lambda e: True)` no longer false-alarms). int/bool and the
int->float numeric tower are accepted. Guard: `param-coercion-typeerror`
(flipped KNOWNBUG->CORE). The provenance set is reusable for return/assign
boundary obligations (future).

**Boundary-obligation scope finding (2026-06-25).** Investigated extending the
provenance-gated tag obligation to the return and assignment boundaries: both are
**already sound** -- a union/Any value flows through `return`/annotated-assign as
a `python_value` (the tag is preserved), so the operator/subscript/call use-site
obligations catch a later misuse; an unannotated return does not false-alarm.
The remaining default-mode gap is a **concrete-type mismatch** at the call
boundary (`use(d["k"])` where `d` is a str-valued dict and `use(y: int)`): the
arg is a concrete `str`, not a `python_value`, so the tag obligation does not
apply. Flagging it by default is **NOT done** because a parameter type-mismatch
is not in general a runtime error -- Python does not check annotations at the
call, only a *use* of the value as the wrong type raises, so a function that
ignores the param (`def greet(name: str): pass; greet(42)`) does NOT raise and
flagging it is a false positive (this regressed 3 corpus tests). It stays covered
by opt-in `--python-check-annotations`. The same precision caveat applies in
principle to the python_value call-boundary obligation (it could spuriously fail
a tag-mismatched union/Any arg bound to a param the function ignores), but that
shape is absent from the corpus (sweep clean); it remains a net soundness win
(removes the param-coercion false proof) with a documented precision caveat.

**Differential triage of the mypy/ty `narrowing-invalidation` cluster: DIVERSE
roots, not one fix.** cbmc does no flow-narrowing, so these manifest as distinct
feature gaps, several already documented / out-of-subset: nested-composition
aliasing (a23 -> the per-instance-identity intractable area), enum `.value`
modelling (a13), context-manager `__enter__` mutation (a8), mutable-default
shared state (a10), inheritance+union virtual dispatch (b3/b5/b6), `__setattr__` /
`__getattribute__` (CLOSED 2026-06-25: reads on instances of classes defining
these intercept-everything dunders are over-approximated to nondet python_value,
routing uses through the tag obligations -- `setattr-override`/`getattribute-override`
are CORE), numeric-tower int-as-float method call (d1,
which the subset marks OUT). Same-expression eval-order x union-retag is the a17
residual. Each is its own modelling project. The distinct roots are now pinned
as public KNOWNBUG regression tests (PLR-correct = VERIFICATION FAILED, to flip
to CORE as each gap closes): `enum-value-after-mutation-knownbug`,
`shared-object-aliasing-knownbug`, `context-manager-enter-mutation-knownbug`,
`setattr-override-knownbug`, `union-use-after-mutation-typeerror-knownbug` — so
the architecture inventory's "known open false proofs" claim is testable. (The
broader set of witnesses is also tracked via the differential harness.)

**FIXED (numeric tower):** `unwrap_value` to a float target now promotes an
INT/BOOL-tagged value's `__int_val` payload to float instead of reading the
unset `__float_val` (was a wrong-value bug for an int-tagged union/Any bound to
a float slot). Guard: `unwrap-int-to-float-promotion`.


**Subscript tag obligation — ADDED (Any/scalar receiver).** Subscripting a value
whose runtime type is not subscriptable now raises TypeError instead of silently
returning nondet/garbage: a concrete scalar receiver (`int`/`float`/`bool`, e.g.
an unannotated param inferred as int then `xs[0]`) is a DEFINITE TypeError
(assert false); a `python_value` (Any/union) receiver must carry a container tag
(STR/LIST/DICT) or CLASS (may define `__getitem__`). Guard:
`any-subscript-typeerror` (flipped KNOWNBUG->CORE). **Still open (KNOWNBUG
`union-use-after-mutation-typeerror`):** the broader tag obligation on
union/Any *extraction* used in an operator (`int|str` read as int via
`unwrap_value`, which reads `__int_val` with no tag assertion) is deferred -- a
blanket assert there is as noisy as the int-overflow blanket guard was (it would
fire on every union/Any read incl. isinstance-guarded branches, because the
frontend adds no flow-narrowing `assume(tag==INT)`). A sound non-noisy fix needs
isinstance narrowing + a definite-mismatch-first obligation; tracked as the
tag-obligation project.


**`del obj.attr` no longer leaves a stale concrete value (FIXED).** For an
instance-only attribute (no `__shadow_` presence flag), `del obj.attr` reset the
slot to the None marker (0 for int), so `c.x = 42; del c.x; assert c.x == 0`
verified even though CPython raises AttributeError. Now the slot is havocked to
nondet (over-approximation), so a post-`del` read cannot be proved equal to any
concrete value. **Properties CLOSED (2026-06-28):** `@property` getters AND
setters are now modeled as data descriptors -- `obj.p = v` dispatches the
`@p.setter` (with side effects) via `emit_property_set`, and the setter no longer
clobbers the getter symbol (each `@p.X` accessor is stored under a distinct
symbol). Closed `a32_property_setter_side_effect` + `b6_property_covariant_override`.
**Residual (open):** the `del obj.attr` + `__getattr__` step-4 fallback is still
not modeled -- after `del`, a concretely-typed field cannot hold `__getattr__`'s
differently-typed return (e.g. `del self.x` then `self.x` returning str from
`__getattr__` while `x` is declared int), so the cross-type `TypeError`
(`c4_getattr_fallback` / laurel-006) is not caught. This needs per-instance
field-presence tracking or making deletable fields `python_value` -- an invasive
fixed-struct-model change. Pinned in the oracle; tracked as the attribute-protocol
gap.


**Sound-mode + numeric/type audit (2026-06-25). One leak found+fixed; rest
clean.**
- **P1 — `--python-unbounded-ints` (the SOUND mode) bitwise leak FIXED
  (`c0b7ae0885`).** `&`/`|`/`^` truncated unbounded operands to signedbv[64]
  and wrapped (`(2**70) & (2**70)` proved == 0). Fixed: arbitrary-precision fold
  for constants; fit-select (64-bit when both fit, else sound nondet) for
  symbolic. Exhaustively re-probed ~, %, //, divmod, abs, comparisons,
  bit_length, bool, float(), int(), * -- all sound; bitwise was the only leak
  (shifts fixed earlier, `b3682b875c`). Guards: `unbounded-bitwise-soundness`,
  `unbounded-bitwise-precise`.
- **P2 — bytes / complex / Decimal: clean.** No false proofs (index/slice/len/
  concat/eq; arith/abs/eq; exact base-10 add); precise on positives. Guard:
  `numeric-model-soundness`.
- **P3 — whole-corpus `--triage-bound` sweep: no genuine false proofs.** The 7
  `CBMC=SUCCESSFUL / expected=FAILED` candidates are all explained as opt-in-
  check coverage (`import-os2`, `input1/5`, `infer-func-no-return` -- needs
  --python-raising-ops-check / --python-check-annotations), model differences
  (`neural-net` fixedbv-vs-IEEE; CBMC matches CPython), `nondet_string`
  semantics (`string-nondet-...`; vacuous assume), or unsupported `encode`
  (`github_2993_2`). The other 26 DIFFs are CBMC=FAILED (sound spurious-fails);
  4 are BOUND (bug deeper than --unwind). The harness gained `--triage-bound`
  to auto-classify these.
- **P4 — type / isinstance / dispatch / Any-erasure: clean.** No false proofs
  (isinstance incl. tuple/inheritance, type narrowing, virtual/MRO dispatch,
  hasattr, Any-erasure attribute access); precise on positives. Guard:
  `type-dispatch-soundness`.


**Default int-overflow model-bound guard — ADDED (2026-06-25).** The default
64-bit int model silently wrapped on >64-bit results (a false proof, e.g.
`10**19 < 0`, `1<<70 == 0`). Mirroring the container-capacity guards, an integer
operation whose overflow is DEFINITE (statically provable: constant/folded
operands, constant non-negative shift) now reports a `python-model-bound`
(assert false + assume false -> cut) instead of wrapping
(`emit_int_overflow_guard` + binary_overflow_exprt on Add/Sub/Mult/LShift in
convert_bin_op and convert_aug_assign; exact mp_integer for constant `**`).
A POSSIBLY-overflowing SYMBOLIC op (`def f(a,b): return a*b`, `x+1` on nondet
x) is deliberately NOT guarded -- a blanket assert was far too noisy (it broke
11 tests incl. ones documenting the no-check default, and fired on bounded
comprehension arithmetic). Those remain the documented 64-bit bound;
--python-unbounded-ints is the sound mode (now also sound for shifts). Guard:
`int-overflow-literal-reported`.


**Int shift unbounded-mode false proof — FIXED (2026-06-25).** Under
`--python-unbounded-ints` (the SOUND int mode), `<<` and `>>` still truncated
the operand to signedbv64 before shifting, so `1 << 70` false-proved `== 0` and
`(2**70) >> 5` false-proved `== 0` even in the sound mode. Fix
(python_converter_ops.cpp): in the integer domain `x << n == x * 2**n` and
`x >> n == floor(x / 2**n)` (exact for a constant shift / non-negative operand;
sound nondet for symbolic shift or negative-operand `>>`). Guards:
`unbounded-shift-soundness`, `unbounded-shift-precise`. NOTE: the DEFAULT 64-bit
int model still wraps on >64-bit values (a documented bound, like `--unwind`);
`--python-unbounded-ints` is the sound mode and is now genuinely sound for
shifts too.

**String model + control-flow — full audit clean (2026-06-25).** P1 probed the
string model (constant + symbolic; refined default + native) across
find/index/count/replace/split/slice/startswith/in/==/ordering/case/join/format/
len/concat/mult/f-string — all sound (native times out on symbolic = perf, not a
false proof). P2 probed exceptions/`with`/generators (raise-flow, except-type
match, finally-return, `__exit__` suppression, re-raise, generator values/len)
-- all sound. Guards: `string-soundness-symbolic`, `control-flow-soundness`.


**Dict string-keyed value direct-mutation false proof — FIXED (2026-06-25, `b8ad0b63a6`).**
`d={"k":[1]}; d["k"].append(2); assert len(d["k"])==1` verified SUCCESSFUL
(real len 2): a string-keyed dict value is returned by copy, so the in-place
mutation is lost and the stale value is read. The extraction guard covered only
Name receivers; the direct subscript-receiver case was unguarded. Fix: havoc the
dict on a non-int-keyed in-place value mutation (int-keyed lvalue slot stays
precise). Found by the P2 adversarial dict probe. Guards:
`dict-value-mutation-soundness`, `dict-value-intkey-precise`.

**Set model — full audit clean (2026-06-25).** P1 probed every set
operation/projection for non-int false proofs; all sound after the earlier
membership-nondet + add-havoc fixes (`da7f7fbb85`, `00d563d7c6`). Guard:
`set-ops-non-int-soundness`.


**Set non-int false proof — FIXED (2026-06-25, `da7f7fbb85`).** A set is a 64-bit
int BITMAP (element -> bit position); a non-int element (tuple/str) cast to a bit
could COLLIDE with another element's bit, FALSE-PROVING membership
(`s=set(); s.add((1,2)); assert (3,4) in s` was SUCCESSFUL). Found by an
adversarial soundness probe while auditing the "set non-int model" residual.
Fix: non-int set membership -> nondet; set.add/discard of a non-int -> no-op on
the bitmap (int sets stay precise; non-int set literals already use a precise
list-backed representation). Guard: `set-non-int-soundness`.

**Set-representation whole-group SPIKE — DEFERRED (2026-07-01).** The
differential fuzzer surfaced a cluster of low-severity residuals that all trace
to ONE root: **the frontend types sets inconsistently.** A set is modelled as
(a) a 64-bit **bitmap** when its elements are ints/bools; (b) a **list-backed**
`python_list` when its elements are str/tuple/class/mixed (so a set and a real
list share the same type); (c) a **nondet `int`** when produced by a
known-nondet builtin (`set()`/`frozenset()` returned `python_int_type()`); and
(d) an **`int`-collapsed** result out of the tagged-union bitwise path
(`value | value`). The cluster: 10 `int <bitwise> list` false proofs (`1 & [1]`
etc.), `{None, None}` set-dedup, and the `set < set` result-precision alarm.

Spike attempt (reverted): a SOUND local rule — an int-like operand bitwise-
combined with any non-int-like operand is *always* a TypeError, since the only
valid non-int bitwise (`set & set`) needs BOTH operands to be sets — closed the
10 false proofs cleanly, but **regressed `crash-typing-py-solver`**:
`frozenset({..}) | {..}` mis-types the frozenset as (c)/(d) `int`, so the union
looked like `int | list` and mis-fired. Retyping `set`/`frozenset` to
`python_value` fixed the single-union case but the CHAIN `a | b | {..}` still
broke because `value | value` bitwise collapses to `int` (d), which lives deep
in the tagged-union arithmetic machinery (interacting a12/b3/b5 exception paths).

Conclusion: any rule keyed on "int operand" is defeated by sets mis-typed as int;
a sound fix requires making set/Any typing CONSISTENT first (the set-
representation project — e.g. a distinct type tag for list-backed sets, and
set-typed nondet builtins/op-results). That whole-group refactor touches every
set-handling site (12 files) with real regression risk, and the residuals it
closes are contrived (`1 & [1]`), niche (`{None,None}`), or minor precision
(`set < set`). **Verdict: not worth it now — deferred, root cause + required
fix specified.** The disciplined outcome (do not ship point-fixes that regress a
CORE test) over a precision/contrived-soundness win.

*PLR grounding.* The soundness target is **PLR §6.10 "Binary bitwise operations"
/ §6.7**: `&`, `|`, `^`, `<<`, `>>` are defined only between two integers or
(for `&|^`) two `set`/`frozenset` operands (set intersection / union / symmetric
difference, PLR §3.2 "set types"); any other operand combination raises
`TypeError`. So `int <bitwise> list` and `int <bitwise> set` are *always*
TypeErrors — the sound rule is correct per §6.10; it is only the frontend's
INTERNAL set typing (a non-int set aliased to `python_list`; `set()`/`frozenset()`
typed nondet-int) that defeats it. The required fix is therefore a
representation change (a distinct type tag so `set` is never confused with
`list`/`int`), grounded in §3.2's statement that `set` is a distinct built-in
type, not a list.

**Phase 1 OUTCOME (2026-07-02, `1d15e1d7de`) — list-bitwise SOUNDNESS closed
without the refactor.** The re-spike confirmed the distinct-type refactor is real
(a `python_set_list` tag ripples into type identity across ~180
`is_python_list_type` sites; `frozenset(literal)` and set-union `|` both return
nondet-int). Instead of the refactor, the soundness half was closed with a
targeted rule in `compute_binop_verdict`: an int-like operand bitwise/shift-
combined with a REAL list — a `python_list` operand that is NOT
`#python_set_semantic`-tagged and NOT a bitmap `python_set` — is a TypeError
(PLR §6.10.1). A set LITERAL carries the marker and is excluded, so `set|set`
(incl. the `crash-typing-py-solver` `frozenset(..)|{..}` pattern) stays nondet; a
set in a symbol loses the marker but `int & set` is *also* a TypeError so firing
stays sound. Closed all 10 list-bitwise fuzzer labels (baseline 14→4), 0 sweep
regressions, oracle 0-NEW. **Still deferred:** the distinct-type refactor itself
— now needed only for the set-union / set-comprehension *precision* residuals
(the union result is nondet-int), not soundness (see §9 {#fuzz-precision}).

**Attribute-read AttributeError whole-group SPIKE (2026-07-02).** The fuzzer
found reading an undeclared instance attribute verifies SUCCESSFUL but raises
AttributeError. Investigated the whole group (missing-method reads are ALREADY
flagged; the class struct collects `self.x =` from every method body + class
body + annotations + inherited + module-level `obj.x =`, so the struct component
set is the complete statically-known attribute set; `__getattr__` and
`__getattribute__` are detected and route to a nondet fallback). Split by
FP-safety:

- **`__slots__` classes — DONE (`fae9d5db4f`).** A fully slots-enforced class
  (every MRO base has `__slots__`) has a CLOSED attribute set (no `__dict__`), so
  a read that is not a slot / method / class-attr / dunder is a PROVABLE
  AttributeError. Implemented the read side (mirroring the existing write-side
  `slots_forbidden_attr`) with read-only FP-safety additions (methods,
  class-level attrs incl. inherited, object dunders excluded; properties/
  descriptors resolved earlier). Closes the `slots_read` fuzzer residual.

- **plain (`__dict__`) classes — DEFERRED.** Flagging `c.missing` on a plain
  class is NOT sound in general: `setattr(obj, 'x', v)` with a constant name,
  `obj.__dict__['x'] = v`, module-level monkey-patching (`obj.x = v` on an
  external instance), class decorators, and metaclasses can all add attributes
  the struct-component scan does not capture -- each a legitimate case CPython
  accepts. The whole-program view narrows this, but the residual FP surface
  (setattr / `__dict__` / decorator / metaclass) is large relative to the value
  (a typo'd attribute), so the plain-class read stays a documented residual
  unless a strong per-class "no dynamic injection" gate is added first. Verdict:
  ship the rock-solid `__slots__` half; defer the plain-class half.

**Plain-class `missing_attr` SCOPING SPIKE (2026-07-02) — DEFERRED with a sound
design.** Measured the false-positive surface with an ungated experimental flag
(then reverted). Flagging `c.missing` on a plain class when `missing` is not a
struct component / method / class-attr / dunder and the class has no
`__getattr__`/`__getattribute__` FALSE-POSITIVES on five legitimate cases:

| assignment form | tracked as component? | flag FPs? |
|---|---|---|
| `self.x=` in `__init__` / any method | yes (defs.cpp all-method scan) | no |
| module-level `c.x=` on a known instance | yes | no |
| `def f(o: C): o.x=` (ANNOTATED param) | yes (module.cpp Pass 0.27) | no |
| `def f(o): o.x=` (UNANNOTATED param) | no | YES |
| `d = c; d.x=` (local alias) | no | YES |
| `setattr(c, 'x', v)` (constant name) | no | YES |
| `c.__dict__['x'] = v` / `vars(c)[...]` | no | YES |
| `@deco` that sets `cls.injected` | no | YES |

The per-class component set is therefore INCOMPLETE (unannotated-param, alias,
setattr, `__dict__`, decorator/metaclass injection all escape it), so a naive
`!has_component` flag is unsound.

*Sound whole-group design* (the reusable architectural frame, not a point fix): a
program-wide **`assigned_attr_names`** set = every Store-context `X.attr =`
target anywhere in the program. Flag `c.attr` as AttributeError iff ALL hold:
(1) `attr` not in C's per-class known set (component / method / class-attr /
property / dunder); (2) `attr` not in `assigned_attr_names` -- this single global
gate closes the alias / unannotated-param / decorator / any-normal-dynamic FPs,
since each of those puts the NAME in the set; (3) C and its MRO define no
`__getattr__` / `__getattribute__`; (4) the program uses no `setattr` /
`.__dict__` / `vars` (covers the STRING-named injection that gate 2 cannot see);
(5) C has no custom metaclass; (6) C has no class decorators; (7) all of C's
bases are known (not imported). `assigned_attr_names` + a `class_attr_set_closed`
predicate (gates 3/5/6/7) is a REUSABLE property that could also serve `hasattr`
precision and annotation checks -- the whole-group payoff.

*Decision (updated 2026-07-02): IMPLEMENTED (`3bc104028b`).* The sound
whole-group design was built: a module-wide pre-pass populates
`assigned_attr_names` (every Store-context `X.attr=` target) +
`attr_unsafe_classes` (decorated/metaclass classes) + `program_uses_dynamic_attr`
(`setattr`/`.__dict__`/`vars`); `class_attr_set_closed(cls)` gates on those plus
no `__getattr__`/`__getattribute__` and all-known MRO bases; and
`plain_missing_attr_read` flags `c.attr` iff `attr` is not a component / method /
class-attr / dunder AND not in `assigned_attr_names` on a closed-set class.
Validated FP-free (suite green, sweep 2719/0-reg, oracle 0-NEW, and the whole
measured FP surface — unannotated-param / alias / setattr / `__dict__` /
decorator / metaclass / inherited / `__getattr__` / dunder — all correctly NOT
flagged). CORE `plain-missing-attr-read`, `plain-missing-attr-nofp`. The earlier
"gate 4 neuters it" concern stands as a PRECISION note (the check is silent in a
program that uses `setattr`/decorators), but it is sound and closes the residual
where it applies. The original DEFER reasoning is retained below for the record.

*Original DEFER reasoning (pre-implementation).* The design is sound and
regresses nothing, but gate 4 is a
program-wide suppression (no per-instance flow analysis), so a single `setattr` /
`__dict__` / `vars` anywhere disables the check -- and those (plus class
decorators like `@dataclass`) are common in real code, so the practical hit rate
is low while the build is substantial and every gate is a potential soundness
hole. Mirrors the set-representation call: specify the sound whole-group design,
ship only the rock-solid part (`__slots__`, done), and defer the rest until the
reusable `assigned_attr_names` / `class_attr_set_closed` property is worth
building for multiple consumers (or a per-flow setattr/`__dict__` analysis makes
gate 4 precise).

*PLR grounding.* The target is **PLR §3.3.2 "Customizing attribute access" /
§6.3.1 "Attribute references"**: `object.__getattribute__` raises
`AttributeError` when an attribute is found neither on the instance `__dict__`
nor via the type's MRO (data/non-data descriptors, class attributes), and
`__getattr__` is consulted only as the missing-attribute fallback. The check is
therefore sound exactly when the frontend can prove the closed set of possible
attributes — which §3.3.2's `__getattr__`/`__getattribute__` hooks, and the
`__dict__` mutability of a non-`__slots__` class (§3.3.2.4 makes `__slots__` the
*only* way to close that set), specifically defeat. The `__slots__` half is
shipped precisely because §3.3.2.4 guarantees the closed set; the plain-class
half waits on the `assigned_attr_names` closure analysis above.

**Kwarg cross-module binding — FIXED (2026-06-25, `6f9417b754`).** Not a false
proof (sound spurious-fail) but a correctness gap: keyword arguments to imported
functions (`mod.foo(a=5)`) were dropped (callee saw nondet/default). Now bound
like local calls; also closes the kwarg annotation check (github_3093_2). Guard:
`kwarg-cross-module`.


**Default-config false-proof triage + element-store audit (2026-06-25).** Two
proactive soundness passes (P1, P2). **Result: the default config is clean — no
genuine false proofs found in either pass.**

- **P1 — the 14 default-config "CBMC=SUCCESSFUL where expected=FAILED" DIFFs are
  NOT frontend false proofs.** Re-triaged each with adequate unwinding +
  `--unwinding-assertions` (the sweep's `--unwind 10 --no-unwinding-assertions`
  silently under-approximates). Categories: (a) **bound artifacts** — fail
  correctly at higher unwind (`github_2892`, `github_3836`, `global2`,
  `ethereum_bug`); sound w.r.t. the bound. (b) **float-model difference** —
  `neural-net`: CBMC's IEEE result `f==2.745` matches CPython (verified with
  `python3`); ESBMC's `--fixedbv` is the imprecise one, so CBMC is *correct*.
  (c) **`nondet_string` semantics** — `string-nondet-...-null`:
  `nondet_string(N)` is intentionally length-*exactly*-N, so an
  `assume(s==<shorter literal>)` is unsatisfiable → a (sound) vacuous proof;
  ESBMC's `nondet_string` differs. (d) **opt-in-check coverage gaps** — the
  property is only emitted under an opt-in flag, so the default has nothing to
  violate: `--python-check-annotations` incompleteness (float→int arg, cross-
  module, return-value type: `github_3020_5`, `github_3093_1/2`,
  `infer-func-no-return`) and `--python-raising-ops-check` (`input1/5`,
  `import-os2`), plus unsupported `encode` (`github_2993_2`). The annotation-
  check gaps are one coherent *precision* improvement area (not soundness).
- **P2 — element-store coercion audit (generalising the `extend` bug): no new
  false proofs.** Audited every container-mutation site that stores a value into
  a typed slot. `append` / `insert` / subscript-assign / dict-value-store /
  `*args` packing all coerce correctly; `extend` was the one genuine gap and is
  fixed (`8a618fbdac`). Remaining cross-type imprecisions are all **sound**
  (corruption → nondet, the wrong value is never provable — verified the
  false direction FAILS): `set.add` of a non-int (the set is a 64-bit int
  *bitmap* model — a fundamental limitation, not a coercion gap), slice-assign
  `a[i:j]=…` and `list()`-from-tuple (both broken even *homogeneously* — a
  separate list-construction precision family, not element-coercion). These are
  precision residuals, catalogued for future work. Lock-in test:
  `element-store-coercion`.


**Soundness re-audit (2026-06-24).** Deliberate audit pass (the call-duplication
hole was pre-existing; chasing features surfaced it, so a proactive sweep was
warranted).
- **Operand-duplication class — CONFIRMED CLOSED.** A side-effecting
  `python_value`-returning call duplicated in a lowering false-proved only in
  `==`/ordered (`73fce93762`) and membership `in` (`d210f808b0`), both fixed.
  Audited the rest (arithmetic, `str()`, subscript, boolean-op, augmented
  assignment, f-string, ternary, chained comparison): each returns a sound
  NONDET (precision loss, not a false proof — verified the wrong value is NOT
  provable). A mutation-count detector initially mis-flagged these; the
  value-based check confirms soundness.
- **Stub concrete-defaults — 2 value-dependent false proofs FIXED
  (`11926ba06f`).** `collections.deque.count/index/__len__` (fixed 0) and
  `time.process_time`/`_ns` variants (fixed 0/0.0 while `time()`/`monotonic()`
  are intercepted-nondet) -> sound nondet. Guards `stub-deque-count-fail`,
  `stub-process-time-fail`. Audited sound: `Counter[missing]==0` /
  `defaultdict(int)[missing]==0` (correct semantics), `contextlib.__exit__->
  False` (correct "don't suppress"), `math.isnan/gcd/...` (frontend-intercepted
  dead defaults). Residual: `threading.wait_for->True` (optimistic, but
  threading is an inherent sequential-BMC approximation); third-party stubs
  (numpy/pandas/...) out of scope.


**Refreshed triage (2026-06-09, sweep PASS 2916/3091).** Of the 23
*expected-FAILED / got-SUCCESSFUL* DIFFs, **none is a genuine
high-value false proof**: 22 are flag/scope artifacts and 1 is a niche
embedded-NUL edge. Breakdown verified by hand:
- **ESBMC-only flags the cbmc frontend doesn't implement** (the test's
  bug-detection depends on them): `--strict-types` (github_3020_5,
  github_3093_1/2), `--fixedbv` (neural-net_fail), `--function`
  (ethereum_bug-fail). The sweep runs uniform `--unwind 10`, so these
  "pass" SUCCESSFUL.
- **`--incremental-bmc` tests** (15): the sweep's fixed `--unwind 10`
  can't replicate incremental bug-finding. Four of these
  (`github_2224-fail`, `github_2892_fail`, `github_3836_fail`,
  `global2_fail`) verify FAILED correctly at `--unwind 25` — pure
  under-approximation artifacts. The rest are out-of-scope by nature
  (import-error detection, `input()`, regex always-truthy `re.Match`,
  unsupported `str.encode`, missing-return opt-in, and the deferred
  `github_3647_9_fail` dict-mutation-during-iteration).
- **One genuine but niche edge:** `string-nondet-in-embedded-null-longer-fail`
  — `assume(s == "a\0b")` then `assert "a\0bc" in s` (a needle longer than
  the haystack can't be a substring). Tied to `nondet_string` length /
  embedded-`\0` substring semantics (possibly a vacuity from the length-4
  nondet vs length-3 literal). Low value; recorded with the string cluster
  in [§9](#precision).

Net: the frontend is effectively free of genuine false proofs; the
previously-deferred `github_3647_9_fail` (dict-mutation-during-iteration) is now
**RESOLVED** (below), as is the return-type `None`-erasure vector — so there are
no open deliberately-deferred soundness items at present.

### Library-stub soundness audit (2026-06-23) — concrete-default false-proof class

A systematic audit of `src/python/library/` for a single bug class: **a stub
method returns a fixed concrete value (`""` / `0` / `[]` / `{}` / `None` /
`(None,0)`) for a result that is actually VALUE-DEPENDENT**, which false-proves
assertions on that default (e.g. `json.loads(s) == {}`, `os.getcwd() == ""`,
`functools.reduce(...) is None`, `d.weekday() == 0`, `h.hexdigest() == ""`,
`struct.unpack("i",b)[0] == 0` all wrongly verified; each cross-checked against
CPython). This is the same class as the earlier **re-stub cluster**
(`re.escape`/`expand`/`groups`/`subn`/`groupdict`).

**Fixed (→ sound nondet of the right type; commits `632dfa81ff`, `ff1dfa7bd1`):**
`re` (earlier); `json` (loads/load/dumps/encode/decode/raw_decode/iterencode);
`functools.reduce`; `os` (getcwd/getenv/getpid·ppid·uid·euid·gid·egid/listdir);
`hashlib` hexdigest; `struct.unpack` (tuple VALUES; shape preserved);
`datetime` (toordinal/weekday/isoweekday/isocalendar/isoformat/strftime/tzname);
`tomllib`/`tomli` (loads/load); `configparser` (options/read/items/get-family-
no-fallback/has_option/remove_*); `csv` (has_header); `string` (Template
is_valid/get_identifiers, Formatter.parse); `argparse` (format_help/usage);
`pathlib` (exists/is_*/read_text/owner/group/glob/rglob/iterdir/suffixes/
write_bytes); `io` (readline/readlines/tell/truncate); `dataclasses`
(is_dataclass); `subprocess` (getoutput); `socket` (send/sendto/getsockopt/
fileno/getservbyname/gethostname); `logging` (Formatter.format); `traceback`
(format_*/extract_*). Validated: every batch left the ESBMC sweep byte-identical
to baseline (PASS 2706, 0 regressions); 657/657 local tests; ~18 guard tests
`stub-*-fail` + `re-*-fail`.

**Key learning — some stdlib calls are FRONTEND-INTERCEPTED** (computed
precisely), so their stub concrete-default is *never used* and is NOT a false
proof. Verified-and-left-alone: `math.factorial`/`comb`/`perm`/`gcd`/`lcm`/
`isqrt`, `time.time`/`monotonic`/`perf_counter`, `math.isnan`(concrete). **Every
suspicious default must be tested, not assumed** (cbmc-SUCCESSFUL + CPython-False
== confirmed; otherwise intercepted/legitimate).

**Left alone — LEGITIMATE fixed-value semantics (NOT bugs):** `contextlib`
`__exit__ → False` ("don't suppress"), `defaultdict.__missing__` factory-zeros,
`Counter` missing-key `0`, identity decorators (`lru_cache`/`wraps`/…),
`__init__ → None`, `bisect.insort → None` (and `bisect_left/right` return a real
computed index), `io` `readable`/`writable`/`seekable`/`isatty`. The audit
requires per-case judgment, not a blanket sweep.

**Documented residuals (sound today / out of stub scope):**
- **bytes-returning reads** (`io.read`/`readall`, `socket.recv`) — **FIXED**
  (`7d1e8f4a3c`): added a `nondet_bytes()` builtin (bytes is modelled as a list
  of u8, so it builds a bounded nondet u8 list), wired into io.read/readall +
  socket.recv. `read() == b""` now FAILs soundly.
- **`pathlib` path-DERIVED methods** (`name`/`suffix`/`stem`/`root`/`drive`/
  `anchor`/`as_posix`/`as_uri`/`__str__`/`__fspath__`/`is_absolute`/
  `is_relative_to`/`match`) still return `""`/`False`: these are *computable
  from the path string*, so the right fix is a PRECISE pathlib (compute), not
  nondet — making them nondet would regress `str(path)`/`name` usage. Precision
  follow-up, not a soundness-nondet target.
- **`inspect`** (~26 introspection methods) — same class, rarely asserted in
  verification; lower-priority, the guideline covers it.
- **`math.isnan`/`isinf` — NOT a bug (false alarm corrected 2026-06-23).** The
  earlier note claiming a symbolic-float `isnan` soundness bug was a *test
  artifact*: it used an UNCALLED function (`def f(x: float): assert not
  math.isnan(x)`) whose body is unreachable → vacuously SUCCESSFUL (no property
  checked). When the function is CALLED with `nondet_float()` (or at module
  level), `isnan` is fully SOUND — both `assert math.isnan(x)` and `assert not
  math.isnan(x)` correctly FAIL, and `x == x` FAILs (nan IS included in the
  nondet float domain; `isnan` dispatches to `isnan_exprt`). No fix needed.
  (Lesson: always verify a "false proof" is not a vacuous uncalled-function
  result before declaring a bug.)
- **Third-party integration stubs** (`numpy`/`pandas`/`flask`/`fastapi`/
  `sqlalchemy`/`requests`/`click`/`rich`/`yaml`/`attr`/`attrs`/`pytest`/
  `icontract`/`asyncio`) — vast APIs, not in the verification corpus; out of
  scope (audit on-use, applying the guideline).

**Stdlib audit status: COMPLETE** for the value-dependent concrete-default class
(the realistic verification surface); the residuals above are either a needed
builtin (`nondet_bytes`), a precision follow-up (pathlib paths), a separate
subsystem (frontend `math.isnan`), or out-of-scope third-party.

**Whole-group root + PREVENTION (stub-authoring guideline).** The root is a
recurring stub-authoring anti-pattern, not a single code site, so the
architectural fix is a guideline (there is no automatic detector — the frontend
cannot know a stub method is value-dependent):

> **A library-stub method that models a VALUE-DEPENDENT result MUST return a
> sound nondet value of the correct type** (`nondet_str()` / `nondet_int()` /
> `nondet_bool()` / `nondet_float()` / `nondet_dict(8)` / `nondet_list(8,
> sample)`), **never a fixed concrete placeholder** (`""`/`0`/`[]`/`{}`/`None`).
> A fixed concrete return is only correct when it is the genuine, input-
> independent semantics (a predicate that is truly constant, `__exit__ → False`,
> `__init__ → None`, a factory-zero). When in doubt, nondet is sound; a
> placeholder is a latent false proof. Container/`Match`-shaped returns should
> carry a return annotation (`-> dict`/`-> list`) or use the typed `nondet_*`
> so the return-type inference types the call site correctly.


### Soundness re-audit (2026-06-19, current binary, sweep PASS 2704/2832) — CONFIRMS no false proofs + sharpens the methodology

Re-ran every *expected-failure / got-SUCCESSFUL* row against the current
binary (after the L1 / async / complex / IEEE work). The 2026-06-09
conclusion holds: **no genuine algorithmic false proof** (we never prove a
buggy computation correct). Two methodology points make this precise:

- **The sweep config is unsound-by-construction for deep loops, so
  "SUCCESSFUL" is NOT a false-proof signal.** The harness runs `--unwind 10
  --no-unwinding-assertions`; when a loop needs more than 10 iterations the
  cut adds `assume(!guard)`, which *prunes* the continuing path, so
  post-loop assertions are vacuously SUCCESSFUL. Confirmed on
  `github_2892_fail` (a 28-char inner loop): SUCCESSFUL at `--unwind 10
  --no-unwinding-assertions`, but **FAILED** with unwinding assertions ON
  (default) and at `--unwind 35`. `github_3836_fail` / `global2_fail`
  likewise FAIL correctly at `--unwind 20`. A sound false-proof audit must
  use unwinding assertions ON.
- **Several "expected FAILED" tests are ESBMC-divergent and we are the
  PLR-correct side.** `neural-net_fail` asserts `f >= 2.745`; CPython
  computes `f == 2.745` (True), so the program **passes** — our SUCCESSFUL
  is correct and the test's FAILED expectation is an ESBMC float-model
  artifact. `--strict-types`-only (`github_3020_5`, `github_3093_1/2`),
  `--function` (`ethereum_bug-fail`, a `uint64` overflow — Python ints are
  unbounded), and `s.encode` "unsupported" (`github_2993_2_fail`, which
  CPython runs cleanly) are all ESBMC-mode/limitation expectations where
  SUCCESSFUL is the CPython-faithful answer.

**The one genuine soundness-direction theme (whole-group root):
incomplete `NameError` detection for definitely-undefined names.** CPython
raises `NameError` and we silently proceed: `assign-fail` (reads `q`,
never defined), `import-as-fail` (`mp`, a bad import alias), `return9-fail`
(annotation `-> UnknownType`, evaluated at def time). These share one root
— a `Name` (or annotation name) that resolves to **no** local / global /
builtin / imported binding should raise `NameError`, not fall through to
nondet. *Fix-shape (careful, whole-group):* at name resolution, when a
name is provably unbound on the executed path (not assigned anywhere in
scope, not a builtin, not imported, no `global`/`nonlocal`, no
star-import / `exec` in the module), emit an uncaught `NameError`. **Risk:
over-reporting** — dynamic definition, conditional assignment, and
star-imports make "definitely unbound" subtle, so this must be
conservative (only fire when no binding exists on *any* path) and
sweep-validated for new false positives.

**Attempt 2026-06-19 — REVERTED (over-reports); prerequisite identified.**
A first cut emitted the `NameError` directly in `get_var`'s "Unknown
variable" fallback, guarded by `!saw_import_star` + a full Python-builtins
exclusion set. It correctly flipped `assign-fail` and `import-as-fail` to
FAILED, but **regressed 4 tests** (`limit-tuple-return`,
`crash-nested-tuple-unpack`, `tuple-unpack-snapshot`, and
`snippet-undefined-var`). Root cause: **the assumption "reaching the
fallback ⇒ unbound" is false.** Names bound by tuple/list unpacking
(`x, y = f()`), `for`-targets, `with ... as`, `except ... as`, and
comprehension targets are tracked via side-tables (and their values flow),
but **no findable symbol** is created, so a later read reaches the fallback
and was wrongly flagged.

**LANDED 2026-06-19 (the safe foundation).** The fix is now gated on a
positive, authoritative oracle: the **AST server** (`python_ast_server.py`
daemon *and* the embedded fallback in `python_language.cpp`) computes
`_all_bound_names` — an over-inclusive set of every name bound anywhere in
the module across **all** binding forms (`Store`-context Names cover
assignment / tuple-or-list unpack / `for` / `with`-as / comprehension /
walrus uniformly; plus `def`/`class`/`arg`/`import`/`global`/`nonlocal`/
`except` names). `get_var` emits `NameError` **only** when a referenced
name is *absent* from this set — never on "reached the fallback".
Over-inclusion is the safe direction (can only miss a NameError, never
invent one). Further guards: restricted to main-module code (imported
modules have their own scopes), skipped under `from X import *`, and a full
builtin exclusion (functions + constants + `complex`, which `type_tags`
omits). *Validated:* `assign-fail` / `import-as-fail` now soundly FAIL,
`snippet-undefined-var` flipped to expect the NameError, new
`nameerror-bound-forms-ok` locks in that every binding form is not
misflagged; full `regression/python` + corpus sweep at **0 regressions**.
Niche cousins — **all LANDED 2026-06-19** (soundness-direction, 0 sweep
regressions). `return9-fail` (undefined name in an annotation) is now
handled by extending the `all_bound_names` oracle to **all** annotation
sites (return / parameter / variable) via `undefined_annotation_name()`:
a bare-name annotation bound nowhere raises `NameError` at def/statement
time. Guards: disabled under `from __future__ import annotations`
(PEP 563), bare-name only (Subscript / Attribute / string forward-refs
skipped), main-module only; module-level defs handled in
`convert_module_body` (they bypass `convert_statement`), nested defs +
`AnnAssign` in `convert_statement`.

**Cousins LANDED 2026-06-19** (soundness-direction, 0 sweep regressions):
* **`enumerate()` arity** — `enumerate()` with no iterable, or >2 positional
  args, now raises an uncaught `TypeError` (`enumerate3/4_fail`).
* **Compile-only SyntaxErrors** — a name used prior to its `global`/
  `nonlocal` declaration, a repeated keyword argument, and a duplicate
  parameter are genuine errors that `ast.parse` accepts but the compiler
  rejects; the AST server (daemon + embedded fallback) now runs `compile()`
  and surfaces ONLY this allow-list as a parsing error
  (`global-decl-fail`, `function-keyword-repeated-fail`), while
  deliberately tolerating top-level `await` and `break`/`return` in
  `except*`. Regressions: `enumerate-missing-iterable`,
  `syntaxerror-name-before-global`, `syntaxerror-repeated-keyword`.
* **`range()` arg-count + zero-step** — 0 or >3 positional args →
  `TypeError`; a zero step (literal or symbolic) → `ValueError`. A shared
  `emit_range_arg_checks()` is used at both range sites (the
  `for ... in range(...)` lowering and the `range()` builtin handler).
  Flips `range2/20/21/22/23-fail`. Regressions: `range-step-zero`,
  `range-bad-arg-count`.

> **Whole-group observation (builtin argument/value validation).** Four
> landed checks now share one shape — uncaught `TypeError`/`ValueError`
> when a call violates a callable's contract: unified call-signature
> validation (user functions), `complex()`, `enumerate()`, and `range()`.
> Each builtin's rules are bespoke (range step≠0, enumerate iterable
> required, …), so a single generic table is not obviously worthwhile yet;
> but if more builtins need it, a declarative per-builtin arg-spec
> (count-range + value constraints) feeding one emitter would consolidate
> them. Recorded so the pattern is recognised, not re-derived.

**Accepted-by-design (not bugs):** `float(input())` / `int(input())`
`ValueError` are covered by the opt-in `--python-raising-ops-check`
(default favours precision); annotation mismatches (`process(3.14)` into an
`int` param) are covered by opt-in `--python-check-annotations`. The
message-format FAIL rows (`github_3010*`/`3015*`, `casting*-fail`) are the
cosmetic output-format item — we detect the condition, we just don't
reproduce ESBMC's exact string.

### Return-type inference erases `None` from `X`-or-`None` returns — HIGH PRIORITY (2026-06-12)

### Return-type inference erases `None` from `X`-or-`None` returns — RESOLVED (2026-06-14)

**Was a latent unsoundness (false-proof vector).** A function/method with **no
return annotation** whose body returned a concrete type `X` on one path and
`None` on another could have its return type inferred as `X` with the `None`
branch coerced away, so the function could never return `None` — making a
caller's `None` guard dead code and missing bugs on the `None` path (e.g.
`f(x).attr` when `f` returns `None`).

**Resolution.** Closed across three forms, each an architectural (whole-group)
fix:
- **Imported-module functions** (commits `8c0c50fc62`/`3c08c41f21`):
  `process_imported_module` had its own partial inference; rerouted through the
  shared `infer_return_type_from_body`, which already widens to the tagged
  union when any return path yields `None`.
- **Two-statement `if c: return X` / `return None`**: already correct via that
  shared widening (`has_value_return && has_none_return` → `python_value`).
- **Conditional-expression `return X if c else None`** (commit *"preserve None
  in conditional-expression (IfExp) returns of class type"*, 2026-06-14): the
  remaining gap. Two layers fixed: (1) `convert_if_exp`'s branch-merge
  `category()` now classifies class-instance / tuple / set / complex structs, so
  a class-vs-`None` conditional wraps into the tagged union (preserving `None`)
  instead of `safe_typecast`ing `None` to the class type — fixing the whole
  class-vs-{`None`,int,str,…} group; (2) `infer_return_type_from_body` now
  flattens nested `IfExp` into its leaf return-values and analyses each arm, so
  `C() if c else None` infers Optional and `[1]/{…} if c else None` infer the
  right container-or-`None`.

**Scope.** Only *inferred* return types were affected; `Optional[...]` /
`X | None` annotations were always honoured. Fallout was expected (callers
relying on the erased-`None` exploring the real `None` path) but measured
**zero** on the ESBMC sweep (the only broken form, IfExp, is not exercised by
the corpus in a relied-upon way). Guarded by `return-ifexp-class-or-none`
/`-falseproof` and `import-optional-return-inference`.

### Any-typed mutable-container by-reference mutation is lost — HIGH PRIORITY (2026-06-12)

### Any-typed mutable-container by-reference mutation — FIXED for element mutation (2026-06-12)

**Status: RESOLVED for dict/list element mutation** (commit *"python: propagate
by-reference mutation of containers passed to Any params"*). A residual gap
remains for length-changing methods (e.g. `list.append`) — see below.

**The bug (was a latent false proof, both back-ends).** A mutable container
(dict/list) passed to an **unannotated / `Any` (`python_value`) parameter** and
mutated by the callee did **not** propagate the mutation back to the caller —
the caller's object kept its stale pre-call value — and a post-call read folded
against that stale value, proving a false assertion:

```python
def f(d):          # d unannotated -> python_value parameter
    d["k"] = 9
m = {"k": 1}
f(m)
assert m["k"] == 1   # was: VERIFICATION SUCCESSFUL (WRONG: CPython has 9)
assert m["k"] == 9   # was: VERIFICATION FAILED   (WRONG: should hold)
```

**Root cause.** The `Any` path wrapped the argument via `wrap_value`, which
materialises a throwaway *copy* of the container into a temp and wraps its
address with **no write-back** — so the callee's mutation (applied through
`python_value.__class_ptr`) hit the discarded copy. The caller's
constant-tracking for the argument was also not invalidated, so the post-call
read folded against the literal. (The **annotated** control `def f(d: dict): …`
was always correct: a concrete-container parameter is a by-reference pointer
that propagates, via `safe_typecast`'s struct→pointer promotion + post-call
write-back, and `convert_user_call` already invalidated its tracking.) Under
`--python-smt-strings` the same shape *crashed* in `lower_byte_operators` /
`unpack_struct` (byte-unpacking the `smt_string`-keyed dict reached via the
opaque `__class_ptr` cast — see [#native-byte-ops](python-frontend-strings-plan.md#native-byte-ops)).

**The fix (sound + precise).** Route a mutable-container *lvalue* argument bound
to an `Any` parameter through the **same** promote + post-call write-back
boundary the concrete by-reference path already uses (`safe_typecast`
struct→pointer), promoting to the **exact** canonical layout the `python_value`
subscript handlers assume (`dict[str, value]` / `list[value]` — matching
`python_dict_type(python_string_type(), python_value_type())` in
`python_converter_assign.cpp`), then wrapping the resulting pointer into the
tagged union via `make_python_value`. The caller's constant-tracking for the
argument is invalidated. Because the promoted temp is a clean, field-sensitive
typed object, this *also* eliminates the native byte-op crash (the opaque
`__class_ptr` now points at a properly-typed `dict[str, value]`, which symex
handles field-sensitively rather than byte-reinterpreting). Two lessons that
shaped the fix: (1) an invalidation-only attempt was insufficient — the loss
was at the value level, not just the constant-fold; (2) using `dict[value,
value]` for the promotion silently corrupted via type-punning — the canonical
key type must be the **string** type the handlers assume, not `value`.

Validated: dict + list element mutation propagate precisely under refined and
`--cvc5 --python-smt-strings`; the false proof is gone (asserting the stale
value now FAILS — `regression/python/any-param-dict-byref-falseproof`);
positive propagation guarded by `any-param-dict-byref` /
`any-param-list-byref`; native crash-scan 0 crashes; ESBMC sweep
fallout-neutral (PASS 2929, 0 regressions).

**Container methods on an `Any` parameter — RESOLVED for unambiguous built-in
methods (2026-06-13).** `x.append(y)` / `extend` / `insert` / `sort` /
`reverse` and `dict.setdefault` / `popitem` / `keys` / `values` / `items` on an
`Any`-typed parameter now propagate (`a=[1,2]; g(a) [g(x): x.append(99)];
assert len(a)==3` verifies; `len(a)==2` correctly FAILS). The architectural
fix is a single shared helper `unwrap_any_container_receiver(obj, method_name)`
applied at the method-receiver conversion sites
(`python_converter_call_method.cpp` dispatch + the statement-level
append/insert handlers in `python_converter_defs.cpp`): when the receiver is a
`python_value` and the method name unambiguously belongs to one built-in
container — *and no user class defines it*, so virtual dispatch is preserved —
it derefs the shared `__list_ptr` / `__class_ptr` to the concrete
by-reference container lvalue (`list[value]` / `dict[str, value]`), and the
existing container-method handlers mutate it; the caller-side promote +
write-back boundary then carries the change back. Guarded by
`any-param-list-append{,-falseproof}`, `any-param-list-extend`,
`any-param-userclass-method-collision`.

**Ambiguous method names — RESOLVED via runtime `__tag` dispatch (2026-06-13).**
Names shared across containers — `pop` / `remove` / `clear` / `copy` /
`update` — are dispatched by `dispatch_any_container_method_by_tag`: each
candidate container's handler runs on its by-reference view and its emitted
effects + result are guarded by `python_value.__tag == <container>` (via
`guard_pending_checks`), so exactly the live container is mutated at runtime.
Guarded by `any-param-list-pop{,-falseproof}`, `any-param-dict-pop-clear`,
`any-param-userclass-pop-collision`.

**`set` arguments — RESOLVED (2026-06-13).** A `SET` tag was added to
`python_type_tagt`; a set (an element-type-agnostic fixed bitmap struct) is
shared by direct address via `__class_ptr` (no promotion / write-back needed),
and the unwrap + `__tag`-dispatch paths gained a set view. `add` / `discard` /
`remove` / `clear` on an `Any`-typed set now propagate. Guarded by
`any-param-set-add-discard{,-falseproof}`, `any-param-set-clear-remove`.

**Remaining gap in this family.** **Non-string-keyed dicts** — the
`python_value` dict handler assumes string keys (`dict[str, value]`), so
int-keyed dicts via `Any` neither propagate nor crash (sound-imprecise). This
should reuse the same promote+write-back + unwrap boundary with a value-keyed
canonical layout (gated, since value keys reintroduce the string-behind-pointer
cost noted in [#dict-byref](#dict-byref)).

### Earlier triage history (2026-06-08)

From the prior per-test triage of the 26 baseline DIFFs in the
*expected-FAILED / got-SUCCESSFUL* direction: **20 were out-of-scope**

From the prior per-test triage of the 26 baseline DIFFs in the
*expected-FAILED / got-SUCCESSFUL* direction: **20 were out-of-scope**
(import-error detection, opt-in `--python-check-annotations` /
`--python-missing-return-check` not passed, the always-truthy `re.Match`
modelling choice, ESBMC-only intrinsics/flags such as `nondet_*` /
`__ESBMC_assume` / `--strict-types` / `--fixedbv`, and the known
`github_3836` recursion-under-`--unwind 10` artifact). A further two
(`github_2892_fail`, `global2_fail`) are **not** real — they verify
FAILED correctly under adequate unwinding; their sweep SUCCESSFUL was a
uniform-`--unwind 10` under-approximation artifact.

The genuine false proofs and their status (2026-06-08):

- **`github_3647_12_fail` — nested `dict.items()` value not extracted —
  FIXED (commit `97ceba8e0c`).** Root cause was *not* in `dict.items()`:
  `convert_type_annotation(dict[K,V])`'s `is_safe` allowlist omitted dict
  and set, so `dict[str, dict[str, int]]` degraded to `int`, the parameter
  carried no value, and assertions over it were vacuous. Fixed by adding
  dict/set to the allowlist (whole-group: repairs every nested-dict /
  set-valued dict annotation).
- **`github_2897_2_fail` — imported module-level constant not bound —
  FIXED (commit `4988dc5755`).** `from MODULE import name` never bound a
  module-level constant (only TypedDict was special-cased), so the name
  was undefined and `assert name == X` was vacuous. Fixed by registering
  module-level constants in `process_imported_module` and emitting an
  explicit binding ASSIGN at the import site (whole-group: every
  `from X import <constant>`; also repaired the errno/signal library test
  that had been passing vacuously).
- **`class-attributes_fail` — DEFERRED, root-caused (string-refinement
- **`class-attributes_fail` — FIXED (commit `f1ea65ad1b`;
  string-refinement temp scoping).** A genuinely-false final assert
  (`my_car.get_age(2025) == 4`, actually 3) verified SUCCESSFUL because the
  path was **vacuous**. Bisected minimal trigger: an f-string-returning
  method (`Vehicle.get_info`, `f"{self.year} {self.model}"`) invoked on two
  distinct objects in one run — directly on a base instance *and* via
  `super().get_info()` from a `Car.get_info` override.
  **Root cause:** `make_nondet_string` named the f-string's output symbols
  (`__string_len_N` / `__string_ptr_N`) globally with no function scope and
  never DECL'd them, so every dynamic invocation of the method shared one
  symbol; the refinement backend conjoined both content associations →
  UNSAT → vacuous proofs. **Fix:** inside a function, the symbols are now
  named under that function and DECL'd, so symex grants each invocation a
  fresh instance (the mechanism the `$tmp` call-return temporaries already
  use). Scope limited to the f-string emission path: scoping string
  *transforms* whose result escapes the function (`self.x = s.lower()` read
  after `__init__`, `github_2992_lower`) regresses them because a
  function-local backing dies at return; f-string results are consumed
  within evaluation or copied out by value, so scoping is safe there.
  Two earlier approaches were ruled out: unconditional havoc (regresses
  `github_2992_lower`'s object cap) and `force_havoc` (its nondet-pointer
  havoc exposes a latent `jpl`/`jpl_1` counterexample). The DECL approach
  avoids both. **Side effect:** the fix also removed the (same-mechanism)
  vacuity that had been masking `jpl`/`jpl_1`; they now surface a separate
  pre-existing precision gap — see [§9](#precision).
- **`github_3647_9_fail` — dict mutation during iteration — RESOLVED
  (2026-06-14).** `for k, v in d.items(): d["x"] = 3` raises `RuntimeError`
  ("dictionary changed size during iteration") in CPython; we previously
  verified it SUCCESSFUL (a missed bug / false proof). **Fixed** by a
  CPython-faithful size check at each `__next__`: detect the iterated dict from
  the AST (the receiver of items/keys/values, or the directly-iterated dict),
  snapshot `len(d)` at loop entry, iterate `snapshot+1` times (statically
  bounded by `PYTHON_MAX_DICT_SIZE+1`), and raise `RuntimeError` at the body
  top + a synthetic terminal probe when `len(d) != snapshot`. Sound + precise:
  a value-update `d[k]=v` keeps `len(d)` (no fire), a user `break` exits before
  the next `__next__` (no fire), add/del fires. Required two prerequisite fixes
  to precise parameter-dict iteration (the bounded loop + dereference-in-place
  aliasing). Sweep: PASS 2929→2930, `github_3647_9_fail` DIFF→PASS, 0
  regressions. Guarded by `dict-changed-size-during-iteration` and
  `dict-iter-value-update-no-runtimeerror`. **Residual (P2/§8, not soundness):**
  under the refined default a *symbolic string-keyed* value-update inherits the
  string-refinement performance cliff (correct but slow; fast under
  `--python-smt-strings`).
  <details><summary>Historical investigation (root-cause trail)</summary>

  The blocker was first mis-attributed to the dict-assign `__dict_found_` scan;
  deeper tracing showed it was parameter-dict *iteration*: an unconstrained
  symbolic `*d.length` loop bound (spurious unwinding-assertion failure) plus
  iterating a `__iter_tmp_` snapshot copy of `*d` not aliased to the
  pointer-mutated object (so `d[k]=v` spuriously appended, runaway length
  growth). Both fixed before applying the check.
  </details>

  <!-- superseded prototype notes removed; see commit history -->
  Prototype-era notes: the check was first prototyped, reverted when it
  surfaced the parameter-dict iteration imprecision (see the collapsed
  root-cause trail above), then re-applied after the two prerequisite fixes
  landed.

Net: all 4 genuine false proofs from the 2026-06-08/09 triage are now closed
(`github_3647_12_fail`, `github_2897_2_fail`, `class-attributes_fail`, and
`github_3647_9_fail`). The
`class-attributes_fail` fix also removed the same-mechanism vacuity that
had been masking the `jpl`/`jpl_1` sweep entries, which now surface a
separate pre-existing precision gap (see [§9](#precision)) — i.e. three
vacuous false proofs eliminated, at the cost of exposing one sound
precision false-positive.

---

## 1. Generators / `yield` (PLR §6.2.9)  {#generators}

> **Per-instance element provenance (design item, 2026-07-16).** Two open
> precision residuals share one architectural root: values extracted from a
> per-instance container-like OBJECT lose their provenance and become wholly
> nondet — (a) the precise generator-OBJECT model (consumption state tied to
> the object through container/attribute/param channels; every channel is
> SOUND today via cursor havoc / nondet, but imprecise), and (b) the
> real-world **pv-provenance/iteration** family (4 boto3 FPs: iterating a
> pv-CLASS stub response and subscripting the loop element false-alarms the
> subscript tag obligation — the element's tag is unconstrained). Four
> point-fix attempts at `__iter__` dispatch could not propagate element/length
> constraints across the dispatched view and were reverted (2026-07-16): the
> lesson is that dispatching the dunder is NOT enough — the ELEMENTS need a
> provenance link back to the instance that produced them (the same
> per-instance identity the generator cursor, the dict-value-byref plan, and
> the fat-closure capture record all need).
>
> **PHASE 1 LANDED (`87fb98a4e5`, 2026-07-16 pm).** The identity carrier
> already existed: every instance struct's `__class_tag` (which isinstance
> dispatches on). Phase 1 stamps it at EVERY construction
> (build_class_construction) and consults it via
> `python_value_is_class_of` in: the pv-CLASS `__getitem__`/`__iter__`
> dispatch guards, the subscript obligation's CLASS arm, and a NEW
> PLR §6.13 iterability obligation (for-loops + comprehensions, catchable
> per §8.4). Five false-proof classes closed (wrong-class dunder dispatch
> ×2, no-iterability ×2 shapes, dropped for-header checks) and the boto3
> iteration FP family resolved (ecs/ses CLEAN; athena → timeout, its
> pv-SLICE `__getitem__` dispatch is the phase-2 item). The earlier reverted
> attempts' root cause was mundane, not architectural: a side_effect call
> nested in an if_exprt arm is never lowered, and convert_for dropped
> pending_checks pushed after its pre_loop flush.
>
> **PHASE 2 LANDED (`6ca71f6636`).** Opened with a soundness find in phase
> 1's own pinning: `__iter__` returning a plain list is NOT valid Python —
> CPython raises "TypeError: iter() returned non-iterator", and a broken
> `__iter__` SHADOWS the legacy `__getitem__` protocol (CPython-verified,
> incl. `return self` without `__next__`). The model erases iter(x) to x,
> so validity is classified SYNTACTICALLY at ClassDef registration
> (`classify_iter_protocol`: VALID / INVALID / UNKNOWN-unflagged,
> MRO-aware) and enforced at the concrete for-loop path and
> `lower_pv_iterable` (for-loops + comprehensions) — two false-proof
> classes closed. ELEMENT provenance: the dispatched view's in-bounds
> slots are the WRAPPED dispatched elements (nondet before), so concrete
> element values flow through the Any iteration channel (`total == 3`
> provable; negated + vacuity probed). CORE pins:
> `iter-protocol-non-iterator`, `pv-iter-element-provenance`. REMAINING
> for phase 3+: generator-OBJECT consumption precision, pv-slice
> `__getitem__` dispatch (athena's residual is now solver-time, not a
> false alarm), dict-value-byref per-instance identity, and UNKNOWN
> `__iter__` returns (a may-raise under --python-raising-ops-check is the
> natural home).
>
> **PHASE 3 (2026-07-17, `f3031f680c`): string-keyed dict-value mutation
> landed** (see the [dict-value-byref plan](python-frontend-dict-value-byref-plan.md)
> status note) — the lvalue value-slot now covers int AND string keys with
> a statement-level fold invalidation. Probing found the other queue items
> already adequate or evidence-thin: pv-slice element flow is precise;
> UNKNOWN-`__iter__` is unflagged by design; generator func-consume is
> SOUND (nondet cursor + may-StopIteration both callee- and caller-side —
> re-verified) and its precise cursor-channel calling convention is
> deferred: the sweep shows exactly ONE generator-related entry among 103
> FAIL/DIFF residuals, so the complexity is not currently paid for.
> Extraction aliasing (`v = d[k]; v.append(...)`) was subsequently CLOSED
> for the re-addressable slots (2026-07-19/20, `caf9de4050` +
> `dbc270f39f`): int-keyed dict-value slots and constant STRING keys
> write through the extraction alias precisely (`extracted_slot_alias`,
> demotion discipline + hazard suite); the non-re-addressable remainder
> keeps the sound havoc floor (`e82ae0505c` sibling invalidation). The
> LIST-element slice LANDED 2026-07-22 (`56b9253d8a`, constant-index
> slot form) together with the mutation-CHANNEL whole-group fix
> (aug-assign / subscript-store / del through an alias now invalidate:
> they previously bypassed the method-name-keyed driver -- a false-proof
> class).

**Status: DONE for the modelled scope.** The **list-with-cursor** model is
implemented (see the architecture doc's "Generator semantics" section):
each `yield X` becomes `__gen_result.append(X)`, the function returns the
eager list, and a call site allocates an int cursor that `next()`
advances, raising `StopIteration` through the exception flags. This is
sound for the eager model (side-effect ordering between yields is not
faithful, which is acceptable for verification).

The two residuals that earlier drafts listed here — free-variable
resolution for module globals in generator `if`-conditions, and list-shape
propagation across function boundaries for `for x in g` — are **both
resolved** (verified 2026-06-08). The whole `github_3701` cluster verifies
SUCCESSFUL with its per-test flags (`_2/_4/_5/_9/_11/_if_else` and the
rest) and is PASS in the sweep baseline, with one exception:

- `github_3701_14` (TOERR): a recursive `f(k)` doing `ret.extend([1] + r)`
  whose `test.desc` uses ESBMC-only flags (`--smt-during-symex`,
  `--smt-symex-guard`) that this CBMC build rejects. It does not use
  `yield` — it is a recursion/ESBMC-flag artifact, not a generator gap.

**True state-machine resumption** (faithful side-effect ordering): **NO
PLAN YET** — the list-with-cursor model is the deliberate design choice;
a resumption encoding is only worth it if a benchmark needs faithful
inter-yield side effects.

**Generator-object state (`.send()` / priming) — RESOLVED (2026-06-30, commit
`70401b6d90`).** The eager list model has no generator-OBJECT identity, but the
priming-state false proof is closed without one: the cursor already encodes
progress (`cursor == 0` ⟺ not yet started), so `gen.send(non-None)` on a
just-started generator now raises `TypeError`. See the **Phase 1 OUTCOME** below.
A genuine generator-object identity model (aliasing `it2 = it`, container slots,
`for`-after-partial-`next`) remains future work and **IS a known false-proof
cluster** (consumption-state; pinned 2026-06-30 — see the dedicated paragraph
after Phase 2 below). Passing a generator to a function is sound.

**Spike (2026-06-30, confirmed).** `it = g()` lowers to a call returning the eager
`__gen_result_g` list, plus a per-call-site cursor `__cursor_it` that `next()`
advances. So the "generator object" today *is* the list — there is **no
generator-object struct and no priming state**, and **`.send()` has no method
handler** (it falls through to a generic nondet method dispatch → no-op → the
false proof). Confirmed by `--show-goto-functions`: `CALL it := g(); __cursor_it
:= 0; …`. Both `it.send(5)` (must raise) and the valid `next(it); it.send(5)`
verify SUCCESSFUL today.

**PEP 342 / PLR §6.2.9 semantics.** A generator object starts *suspended before
its first line*. The first interaction must be `next(it)` or `it.send(None)`;
`it.send(non-None)` on a just-started generator raises `TypeError`. Thereafter
`it.send(v)` resumes execution and `v` becomes the value of the pending `yield`
expression (`x = yield 1` binds `x` to the sent value); `.throw()` raises at the
suspension point; `.close()` injects `GeneratorExit`.

**Phased plan.**
- **Phase 1 — priming-state TypeError (closes `gen_send_before_start`) — DONE
  (2026-06-30, commit `70401b6d90`).** *Shipped differently from this sketch — no
  `__started` flag.* The eager cursor already encodes priming: it inits to 0 at
  `it = g()` and `next()` does `cursor++` before returning `data[cursor-1]`, so
  `cursor == 0` *is* the not-yet-started state (single source of truth — a
  parallel flag would only risk desync). A new `.send()` method handler (none
  existed; `.send()` fell through to a no-op) resolves the receiver's cursor and
  emits `emit_conditional_exception(cursor == 0 ∧ arg≠None, "TypeError")`, then
  resumes like `next()`. *No-FP gating:* a provably-None send is never flagged; a
  concrete arg is never None; a `python_value` arg is guarded on its NONE tag; an
  opaque/aliased generator with no resolvable cursor is not flagged.
  *Whole-group fix discovered en route:* the eager model only appended `yield`
  *statements*, dropping `yield` *expressions* (`x = yield 1`), so such
  generators under-counted their yields — surfacing as a spurious StopIteration
  once `.send()` advanced the cursor. Factored `build_gen_result_append` and
  called it from BOTH `convert_expr_stmt` and `convert_expression(Yield)` so every
  yield is counted exactly once; this also fixed pre-existing false alarms (a
  two-`next()` yield-expression generator, +1 sweep case). *Validated:* suite
  green; sweep 2719 PASS / 0-reg (+1 new pass); oracle **1 → 0** false proofs.
  CORE: `gen-send-before-start-typeerror`, `gen-send-prime-nofp`.
- **Phase 2 — faithful `.send()` value-passing / `.throw()` / `.close()` (NO
  PLAN YET).** Making the *sent value* flow into the `yield` expression requires
  real suspension/resumption — the same state-machine encoding noted above. Only
  worth it if a benchmark needs faithful inter-yield value passing; Phase 1
  closes the soundness hole without it.

**Generator consumption-state / identity — KNOWN false-proof cluster (UNSOUND,
pinned 2026-06-30 via a proactive soundness sweep).** The cursor tracks
consumption only for a *direct* `next(name)` / `name.send()` on the original
call-site Name. Any other access path reads a fresh (cursor-0 / counter-from-0)
view and re-yields already-consumed elements — a false proof. Status:
- **CLOSED (2026-07-01):** `for x in g` after a partial `next(g)` now resumes
  from `g`'s cursor and exhausts it (`gen-foriter-after-next-typeerror`, CORE).
  The most common idiom; measured 0 sweep regressions / oracle 0-NEW.
- **CLOSED (2026-07-01):** an alias `it2 = it` now shares the consumption cursor
  (`gen-alias-consume-typeerror`, CORE) — the alias-assign path propagates
  `generator_cursors[it2] = generator_cursors[it]`, and since the alias is a
  pointer whose reads auto-dereference, `next(it2)`/`for` resolve the shared
  cursor on the deref'd struct.
- **CLOSED (2026-07-02):** `list(g)`/`sum(g)` and the aggregating family after a
  partial `next()` are now cursor-aware (`gen-aggregating-after-next`, CORE).
- **CLOSED for soundness (2026-07-06, `1f6b9d3905`):** a container slot
  (`box=[g()]; next(box[0])`) has no Name to key the cursor on, so `next()` on a
  STORED channel (a Subscript/Attribute receiver) returns a sound NONDET yield
  instead of the unsound first-yield guess (`gen-in-container-consume`, CORE).
  This closes the soundness residual; a fully PRECISE per-object cursor for the
  stored channel remains future work (spike #2 below).
Passing a generator to a function is sound (the param view is over-approximated
to nondet, not re-yielded).

**Spike (2026-07-01, #2) — generator-object model for the container +
aggregating channels.** (Soundness UPDATE 2026-07-06: the aggregating channels
are cursor-aware, CORE, and the stored-channel `next()` returns sound nondet
(`1f6b9d3905`), so this spike is now PRECISION-only future work, not a soundness
gap.) Findings:
- **Representation:** a generator IS the eager `__gen_result` list *value*; the
  consumption cursor is a **Name-keyed side-table** symbol (`__cursor_<name>`),
  separate from the list. This is why the Name-resolvable channels are
  closeable (for / next / send / alias all resolve the cursor via the Name — all
  now CLOSED) and why the others are not.
- **The remaining channels split by root:**
  - *Aggregating builtins on a NAME* (`list(g)`, `sum(g)`, and the family
    `tuple`/`sorted`/`any`/`all`/`max`/`min`/`"".join` …): the cursor is
    Name-resolvable, but each builtin reads the list from index 0. Each COULD be
    made cursor-aware (consume `data[cursor:length]`, then set `cursor=length`)
    the same way the `for`-loop was — but that is **a series of per-builtin
    point-fixes**, one per consumer, not a single lever.
  - *Object-identity channels* (`box = [g()]; next(box[0])`, a generator stored
    in a field / passed-and-stored): there is **no Name** to key the cursor on,
    and the eager list is **copied by value** into the container slot, so no
    Name-keyed scheme can share consumption state. This needs the generator to be
    a **by-reference (heap) object** carrying its cursor.
- **Whole-group conclusion — do NOT build a standalone generator-object model.**
  A "cursor as a struct FIELD" alone is insufficient: a by-VALUE copy (`box[0]`,
  `it2 = it` without the pointer alias) copies the field, giving each holder its
  own cursor — the opposite of shared identity. Correct shared identity requires
  the generator to be a **by-reference object**, which is *exactly* the
  measured, perf-gated **container-element-by-reference "Phase 4"** effort in the
  [instance ref-semantics plan §3](python-frontend-instance-reference-semantics-plan.md)
  (containers holding by-reference values regressed the sweep 2719→2710; deferred
  as "not a quick fix"). A generator is just another mutable object needing
  reference identity, so the `box[0]` channel is **subsumed** by that effort and
  should ride along with it rather than a bespoke generator mechanism.
- **Recommendation:** (a) the object-identity channel is **deferred to Phase 4**
  (container-element by-reference); it lands for free when that does. (b) The
  Name-aggregating channels (`list`/`sum`/…) are **low-frequency** (partial
  `next()` then re-consume via a *different* builtin) and are per-builtin
  point-fixes; **defer** unless a benchmark needs them — if pursued, share one
  "remaining-slice from cursor" helper across the consumers rather than N ad-hoc
  edits. The common channels (for / next / send / alias) are already closed, so
  the Name-keyed cursor remains the right lightweight model for them.

**Re-assessment (2026-07-02, perf spike — ASSESS ONLY, unchanged verdict).**
Re-confirmed the split of the 3 remaining generator residuals; nothing in the
container representation changed since spike #2, so the perf characterization
still holds (the sweep is still at 2719 PASS; the by-reference-container
prototype regressed it to 2710 with depth-2 `==` TIMEOUTs — see the ref-semantics
plan). Verdict by channel:
- **`gen_container` (`box=[g()]; next(box[0])`)** — the cursor cannot be keyed on
  a Name and the eager list is copied by value into the slot, so this needs
  **by-reference containers (perf-gated Phase 4)**. DEFER (unchanged).
- **`gen_list_after_next` / `gen_sum_after_next`** — **CLOSED 2026-07-02**
  (`ba250e9338`, `gen-aggregating-after-next` CORE). The cursor is
  Name-resolvable, so one shared `generator_cursor_for_arg` helper makes the
  aggregating builtins cursor-aware: `sum` accumulates `data[cursor:length]`,
  `list` materialises the remaining slice, both mark the generator exhausted.
  Sound (no re-yield) AND precise (`next(it); list(it) == [2,3]`, `sum == 5`).
  The same helper can be extended to `tuple`/`sorted`/`any`/`all`/`max`/`min`/
  `"".join` when a benchmark needs them (PLR §6.2.9). Not perf-gated.

---

## 2. Closures & late binding (PLR §4.2.2)  {#closures}

**Status: LANDED for the closure cell substrate and container dispatch
— named escaping closures (read-only and `nonlocal`-mutating, full
multi-call PLR fidelity), higher-order dispatch through container
subscripts, and comprehension late-binding. The remaining higher-order
cases are characterised below: most are decidable-but-unhandled (future
work, currently sound nondet); a residual core is genuinely undecidable
(sound nondet is the only correct answer).**
This was always a **sound precision gap, not an unsoundness**:
*non-escaping* closures were already correct (late binding within the
defining scope `x = 10; g = lambda: x; x = 20; g()` → 20, and `nonlocal`
mutation via the `qualify_name` redirect). An *escaping* closure
(returned/stored, called later) over-approximated its captured free
variables to **nondet** — a false positive, never a false proof.

**Landed (`038067bc4e`, `02d1495520`).** The carry mechanism + heap-cell
substrate for closures bound to a NAMED variable:

- **Read-only escaping capture** (`def f(): x = 5; return lambda: x;
  g = f(); g() == 5`). The factory-assign rewrite previously bypassed
  `f`'s body, so captured *locals* stayed nondet. Now `f`'s body is run
  (its code-typed return discarded) and each captured local is
  snapshotted at the call site. Lambdas are expressions and cannot
  reassign a capture, so this is inherently read-only/sound; the
  snapshot equals the factory's final value = the late-binding value.
- **`nonlocal`-mutating escaping capture** (counter / accumulator
  factories). The mutated nonlocal becomes a per-invocation **heap
  cell** (`side_effect` `ID_allocate`, initialised from the enclosing
  value at the nested def's site, pointer `python::<parent>::__cell_<v>`);
  the nested body dereferences a pointer capture-param instead of the
  `qualify_name` shared-symbol redirect. The cell persists across calls
  (the counter advances) and each factory invocation gets a fresh cell.
- **Per-closure-variable binding** (`closure_var_captures`, keyed by the
  target name) replaced the destructive shared-`closure_captures` rebind,
  so `g1 = make(); g2 = make()` bind **independent** snapshot temps /
  cells. This is the soundness-critical fix: an unsound-if-shared
  assertion (`g2() == 3` when fresh) correctly FAILS, two independent
  counters verify, and multi-call read-only factories are now precise.

Sound gating: heap cells are applied only when the cell-var is assigned
before the nested def and not reassigned at/after it (so the def-site
init equals the late-binding value); anything outside that window falls
back to the existing nondet path.

**Container dispatch + comprehension late-binding (`4adb3bddbf`,
`ce5dfb6284`).** Calling a callable obtained by subscripting a
statically-known container — an inline/named list (`fns[i]()`), a named
dict (`d[k]()`), and the comprehension `[lambda: i for i in range(3)]` —
now dispatches: `convert_call` resolves the container's element
callables and a constant selector folds to one, while a symbolic
selector over a finite known element set becomes a guarded dispatch
(IndexError/KeyError on no match). Arguments are coerced to the callee's
parameter types and closure captures are appended. Comprehension element
closures observe the loop variable's FINAL value (Python-3 late binding)
via a unique per-comprehension symbol that does not clobber an enclosing
same-named variable. A code-typed capture (a closure capturing another
closure/function value) is left bound from its source rather than
snapshotted (avoids a symex abort; degrades to sound nondet).

**Remaining higher-order closure cases.** Characterised by measurement:

- **Decidable but unhandled** (sound nondet today; future work, not
  inherent limits):
  - *Capture-through-param*: `apply(make())` where `apply(f): return f()`
    and `make()` returns a capturing closure. A direct `apply(lambda: 5)`
    already works (the [§12](#higher-order) param-callable binding); the
    call-returning-closure argument is not resolved and the capture is
    not carried into the specialised callee.
  - *Append-built containers*: `fns = []; fns.append(lambda: 5);
    fns[0]()` — `list_literals` does not track appended callables, so the
    dispatch cannot enumerate the element set.
  - *Instance-attribute closures*: `self.f = lambda: 42; c.f()` — the
    closure stored in an instance field is not resolved at the call.
  - *Closure capturing a closure* (`compose`/`twice`): graceful (no
    abort) but nondet; the code-typed capture is not carried.
- **Genuinely undecidable** (sound nondet is the only correct answer):
  the closure's *identity* is not statically determinable — chosen by
  `random`/nondet from an unbounded set, read from external input, or a
  container whose contents are not tracked. Guarded dispatch is possible
  only over a finite, statically-known candidate set; beyond that, nondet
  is sound and required. (`fns[k]()` with symbolic `k` over a *known*
  list IS decidable and handled.)

**The whole-group fix** for the decidable-but-unhandled cases is a
*fat-closure* representation (the closure value carries its captures
per-instance, so they travel through any channel). Two per-site attempts
at capture-through-param produced false proofs (shared-symbol read; then
cached-clone staleness), establishing that the captures must travel with
the value. The full design and a phased, validation-gated implementation
plan are in
[doc/python-frontend-fat-closure-plan.md](python-frontend-fat-closure-plan.md).

---

## 3–4. Strings & regex — moved

All `str`/`bytes` and `re` (regex) work now lives in the dedicated
[Python frontend strings & regex plan](python-frontend-strings-plan.md)
(native SMT-String backend, refined-string ceilings, regex). The
architecture gaps table links there directly.

## 5. dict pass-by-reference & value-string storage  {#dict-byref}

**Status: DONE.** List and class-instance parameters pass by reference
soundly. Dict parameters now do too, for **all** key types:

- **Option B** (commit `714ca9866b`) landed by-reference for key-matching
  (string-keyed) dicts via the shared `safe_typecast` container promotion.
- **Option A** (commit `9da530b0e4`) then inlined the refined string into
  `python_value` (`__str` field instead of `__str_ptr`), which removed the
  string-refinement perf cliff and unblocked flipping the bare-`dict`
  default to `dict[value, value]`. With that, a **non-string-keyed** dict
  argument also promotes through the generic boundary (keys and values
  both widen to the tagged union) and its mutations propagate — closing
  the last dict pass-by-reference latent unsoundness.

The full diagnosis and option analysis that led here is preserved in
[python-frontend-dict-byref-plan.md](python-frontend-dict-byref-plan.md).
Remaining (precision, not soundness): a dict literal larger than
`PYTHON_MAX_DICT_SIZE` is bounded; deeply heterogeneous value-keyed dicts
carry the usual tagged-union precision cost.

---

## 6. Module / library support  {#modules}

**Status: PARTIAL.** Import resolution, library models (`random`,
`datetime`, `math`, …), the `@c_intrinsic` decorator route, and the
stub-loading pipeline are landed (see the architecture doc). Library
files live in `src/python/library/<name>.py` and are ingested like user
code.

**Open:**

- Migrate ad-hoc `math.*` handling to a declarative `library/math.py`;
  model more C-backed modules (`cmath`, `os.getenv`, `time.time`); provide
  `nondet_string` helpers; document stub-authoring conventions.
- Model `datetime`, `dataclasses`, `collections`, `json` more fully;
  migrate third-party stubs from the benchmarks repo into this repo.

*Fix shape:* each is a stub-authoring task (pure-Python model + optional
`@c_intrinsic` for C-backed primitives), low architectural risk.
*Prioritisation:* order new stubs by **import frequency in the ESBMC
benchmark corpus** (`~/esbmc.git/regression/python`) — count `import`/`from`
occurrences and model the most-imported unmodelled modules first; this turns
an open-ended breadth task into a ranked queue.

---

## 7. `--python-check-annotations`: status, the `--python-strict` preset & the default-on prerequisite  {#check-annotations}

**Status update (2026-06-26): the two CBMC-core CRASH blockers are RESOLVED.**
Re-tested `--python-check-annotations` across the full `regression/python` suite
(717 tests) plus `websocket_url_validator` (the original solver-ERROR witness):
**0 flag-induced crashes / invariant violations** (the only rc≠0-without-output
cases were two `syntaxerror-*` tests, which fail identically without the flag).
The `boolbv_map` width-mismatch and per-property solver ERROR no longer
reproduce -- almost certainly closed by the leaf-boxing / per-instance allocation
/ native-string work landed across this arc. So the flag **no longer needs to be
off for stability**. Default-on is now gated only by **precision**: the checker
flags annotation mismatches that are not runtime errors when the value is never
misused (Python checks no annotations at the call; the `greet(42): pass` case),
so turning it on by default would add spurious failures on legal code. The precision cost is now
**quantified (2026-06-26)**: forcing `--python-check-annotations` on flips
**43 / 2718 ESBMC-corpus tests PASS→DIFF (~1.6%)** and **5 / 577 success-expecting
`regression/python` tests (~0.9%)** to spurious failure. An initial sampled
classification suggested **most of these were FIXABLE checker false positives**
— but this estimate was **superseded by the 2026-06-26 re-measurement after the
fixes landed** (see the updates further down): once the fixable checker-bug
classes were removed, the remaining residual is in fact **mostly INHERENT** (real
annotation mismatches that are not runtime errors). The initial fixable-looking
categories were:
  - flagging an **Any / unannotated-function-return RHS** (`a: int = unann()`,
    `d: Dict[str, Any] = {...}`) — the checker should not flag a `python_value`
    source;
  - flagging an **inferred parameter** type (lambda params, `*args`/`**kwargs`,
    argparse-style flexible signatures) — the same annotation-provenance gap the
    call-boundary obligation already solved (`annotation_types_incompatible` is
    NOT provenance-gated);
  - not recognising a **builtin return type** (`r: range = range(4)`,
    `dict[Any,Any] = {comprehension}`).
The genuinely **inherent** cost (a real mismatch that is not a runtime error
because the value is never misused as the annotated type, e.g. `x: int = f()`
where `f()->str` and `x` is used as a str) is the smaller remainder.

**Path to default-on:** fix the checker false positives above (reuse
`explicitly_annotated_params`-style provenance to skip inferred params; skip a
`python_value`/Any RHS; recognise builtin/`range` return types), then re-measure
— the residual inherent cost should fall well below 1%, at which point a
default-on (or a `--python-strict` preset) annotation soundness mode becomes
viable.

**Update (2026-06-26, FP-reduction pass).** Fixed the call-argument checker-bug
class: the call-arg annotation-mismatch checks are now provenance-gated (reuse
`explicitly_annotated_params`), so an inferred/default param (lambda,
`*args`/`**kwargs`, argparse) is no longer flagged; this also required populating
`explicitly_annotated_params` for METHOD parameters (separate param-processing
path). Result: curated-suite FPs 5->3, corpus FPs 43->40, no default-mode
regression (`calc.multiply(5,"ten")` and the cross-module mismatch still
detected). The re-measurement reveals the REMAINING cost is mostly INHERENT --
real mismatches the flag is designed to catch but that are not runtime errors
because the value is never misused (`a: int = <float>`, `x: int = f()` where
`f()->str` and x is used as a str -- the github_3775 / function-keyword /
recursion / while / sequence clusters). The smaller fixable remainder is
`range`/builtin-return recognition (`r: range = range(4)`, github_3751*) and
Any-valued-container AnnAssign (`dict[K, Any]`), both rooted in
`convert_type_annotation` fallbacks whose naive fix has DEFAULT-mode side effects
(a `dict[K,Any]->dict` attempt regressed `dict-if-not-in-idiom`), so they need
careful separately-validated handling. The inherent floor is the real default-on
gate.

**Update (2026-06-26, the `convert_type_annotation` unknown-fallback fix).**
Found and fixed a genuine WHOLE-GROUP architectural defect: `convert_type_annotation`
overloaded `python_int_type()` as BOTH the legitimate `int` type AND the
"I-can't-model-this-annotation" fallback. That single collision caused two
otherwise-unrelated-looking symptoms:
  - **PLR soundness (default mode):** an unknown-typed value was modeled with
    *concrete int semantics* instead of being over-approximated to the top type.
    This is a latent unsoundness -- and it was real: flipping the fallback to
    `python_value` made the by-value sweep *gain* `ethereum_bug-fail` (the int
    fallback had been masking a genuine bug).
  - **`--python-check-annotations` FPs:** the checker read the unknown-fallback
    `int` as a precise `int` declaration and flagged the real value (a `range`,
    a bare `tuple`, an unknown forward-ref) as a mismatch.
The fix: the unknown-annotation fallback is now `python_value` (Any / top) -- the
sound over-approximation, which the checker already treats as
compatible-with-everything. Applied to the unknown-forward-ref string, the final
catch-all `else` (covers `range` etc.), and bare `tuple`. Left the intentional
`Constant None -> int` (None sentinel) and `enum-without-value -> int` untouched.
Validation: full default suite green; by-value sweep PASS 2719 (baseline 2718),
0 regressions + the `ethereum_bug-fail` gain; oracle 0 NEW false proofs.

Cumulative corpus FP under the flag this session: **43 -> 34** (call-arg
provenance gating -3, range/unknown -> Any -4, bare tuple -2). The remaining 34
are now dominated by the INHERENT narrowing class (real mismatches the flag is
designed to catch but that are not runtime errors: `github_3775*` `int=<str>`,
`function-keyword*` `int=<float>`, `recursion`/`while`/`sequence`, `inheritance2`
`sound: int = dog.bark()`).

**The one remaining shared-root case that is NOT fixed -- and why (a genuine
deeper entanglement, not a point fix).** The dict-with-non-"safe"-value fallback
(`dict[str, Optional[int]]`, `dict[str, Any]`, `dict[Any, Any]` -- `github_3658_6`,
`any-dict-subscript`, `crash-comprehension-type-reuse`) is the SAME int-collision
root, but every faithful fix (dict-with-`python_value`-values, or whole-thing
`python_value`) regresses `dict-if-not-in-idiom`. The failure was diagnosed and
is NOT the KeyError elision (that elision is AST-structural and type-independent):
it is `[python-model-bound] container capacity exceeded` on
`providers[key].append(item)` once the dict values become Any. So the Any-valued
dict fix is gated behind a *separate, deeper* Any-valued-CONTAINER
capacity-modeling representation issue, which must be addressed on its own (and
validated) before the dict-value-nonsafe fallback can be flipped. Tracked here as
the next step for this cluster, and pinned by the KNOWNBUG regression test
`regression/python/check-annotations-any-dict-knownbug` (desired: SUCCESSFUL;
currently the spurious FAILURE — promote to CORE when the representation issue is
fixed).

**Update (2026-06-26, `--python-strict` landed).** Decision taken: ship the
annotation-strictness family as the opt-in preset `--python-strict`
(= `--python-check-annotations` + `--python-missing-return-check` +
`--python-required-kwarg-checks` + `--python-check-typeddict-fields` +
`--python-check-any-arg-attrs` + `--python-check-iter-none`) rather than
flipping any of them on by default. Rationale: the residual precision cost is now
mostly INHERENT (real annotation mismatches that are not runtime errors), so
default-on would change what `VERIFICATION FAILED` means (conflating a runtime
fault with a static annotation mismatch CPython tolerates) — a category change,
not a tunable FP rate. The preset is additive (no default-semantics change) and
deliberately does NOT imply `--python-raising-ops-check` (a separate
runtime-exception-soundness axis). **The prerequisite for any future *default-on*
decision is use-site misuse gating**: only flag an annotation mismatch when the
value is actually used *as* the annotated type in a way that causes a real
runtime fault (`n: int = "x"; n + 1`) and stay silent otherwise — that converts
the inherent floor from false-positive to correctly-silent and re-aligns the
property with runtime semantics. That gating is the tracked next step for this
cluster.

**Update (2026-06-26) — use-site misuse gating is ALREADY the default behaviour
(reframes the default-on question).** Investigating how to build use-site gating
revealed it largely already exists: in DEFAULT mode (no `--python-check-annotations`)
the runtime obligation system (operator operand-type / subscript / call-arg tag
obligations) catches an annotation-mismatched value *exactly when it is misused
at a use site*, and stays silent when it is not — verified:
`n: int = "x"; n + 1` → **FAILED** (caught), `n: int = "x"` unused → **SUCCESSFUL**
(no FP), `s: str = 5; len(s)` → **FAILED**, `s: str = 5; x = s` → **SUCCESSFUL**.
This is precisely the "flag only on misuse" semantics, and it is keyed on the
value's ACTUAL runtime type (PLR-correct: annotations are not runtime coercions),
independent of the annotation. So **there is no large new feature to build, and
no soundness reason to make `--python-check-annotations` default-on** — runtime
type-misuse is already caught by default; the flag adds *static declaration*
strictness (mypy-style), which is correctly opt-in. Remaining default-mode
use-site gaps are the SAME documented clusters, not new work: (a) a concrete
mismatched scalar passed to an annotated param is *punned* by boundary coercion
(`s: int = "x"; f(s)` with `f(k: int)` — the coercion-boundary PUN family, same
root as list-element/attribute-field), and (b) some operand-type corners (now
including `str` bitwise, closed 2026-06-26). Conclusion: the default-on question
is **resolved** — keep `--python-check-annotations` opt-in (static strictness);
the runtime-soundness goal is met by the default obligation system, and is
extended incrementally as the coercion-boundary PUN cluster is addressed.

The decision The original blocker write-up is kept below for the
record.

**Original (now-resolved) blocker write-up.**
The annotation checker itself is implemented and correct when it runs.

- **Issue 1 — `boolbv_map` width mismatch** (`boolbv_map.cpp:68`
  invariant). A symbol re-created with a different width trips the map's
  consistency invariant. *Fix direction:* either type-check on lookup, or
  force consistent width at symbol creation in the frontend. *Feasibility
  (2026-06-15):* confirmed — the invariant is exactly `literal_map.size() ==
  width` (bit-vector width consistency), so the frontend-side fix (a symbol
  must keep one width across its re-creations) is the sound lever; still
  **BLOCKED** in that the change lands in flattening or in frontend symbol
  creation, not in the annotation checker.
- **Issue 2 — solver ERROR per annotation property** (seen on
  `websocket_url_validator`). *Frontend-side mitigation:* short-circuit the
  annotation-mismatch check when the declared element type is
  `python_value` (Any), avoiding the construct that trips the solver.

**Coverage-extension backlog (the whole-group view of `--python-check-annotations`).**
The checker fires at the call-argument and annotated-assignment boundaries, but
NOT yet at the **container-element** boundaries: `list[int].append("s")` (the ty
`007` laundering witness) and dict-value stores. Extending it there would let
the flag catch the *whole* coercion-boundary laundering cluster (the architectural
prerequisite for ever making it default-on). **Implementation note / blocker
(2026-06-26):** the natural AST hook (`convert_expr_stmt`'s append/insert mutator
block) cannot safely `convert_expression` the appended argument just to read its
type — a side-effecting arg (`xs.append(src())`) would be converted twice. A
correct implementation needs the single append element-coercion site (currently
dispersed across the method-dispatch path) so the already-converted element +
the list's declared element type can be compared once. Scoped, opt-in, sound (gated on the flag).
**Partially landed (2026-06-26):** `--python-check-annotations` now flags
`list[T].append(v)` / `insert(_, v)` when `v` is a **Constant or Name** whose
type is incompatible with a concrete element type `T` (idempotent to convert, so
no side-effect double-evaluation) -- guard `check-annotations-list-append`.
**Still deferred:** a **Call** argument (`xs.append(src())`, the exact ty-007
shape) is skipped to avoid double-evaluating a side-effecting expression; closing
it needs the single (currently dispersed) append element-coercion site so the
already-converted element can be compared once. Dict-value stores likewise
pending.

---

## 8. Performance optimization backlog  {#performance}

**Status: PARTIAL.** Landed: the `irept::compare` sharing fast-path,
`--slice-formula` default-on (the slicer ↔ string-refinement contract is
documented in
[architectural/python-perf-analysis.md](architectural/python-perf-analysis.md)),
and the **parse daemon** (Unix-socket `python_ast_server.py`, eliminating
per-module Python startup). The empirical 51-benchmark analysis (layered
call-stack breakdowns, per-outlier trajectory) is the reference in that
doc.

**Open optimization targets** (from the analysis):

- **String-refinement cliff — effectively RESOLVED (verified 2026-06-15).** The
  string-keyed dict scan / value-update blow-up that was the dominant
  refined-backend limitation is gone after the §5 Option-A inlining of the
  refined string into `python_value`: an 8-key string-keyed dict scan at unwind
  10 runs in ~2.5 s on *both* back-ends. (The separate "`str.in_re` + `len()`"
  item was misfiled here — it is the P1 model-parse crash, see the worklist.)
- **`python_value` SSA expansion — now the top target (spike-confirmed).**
  Field-by-field SSA on tagged-union structs dominates, and the 2026-06-15
  TIMEOUT re-profile ([§9](#precision)) pins it as the cause of the
  frontend-bound timeouts (`dict65`, `shedskin`, `github_3684` time out in
  `--program-only` conversion alone). *Fix shape:* cap `field_sensitivity`
  recursion depth, or emit struct-level (not per-field) SSA for tagged-union
  assignments. Highest-leverage perf item.
- **`--python-required-kwarg-checks` axiom volume.** *Fix shape:* an O(K)
  hash-based formulation replacing the current O(K²).
- **`irept::operator==` in `merge_irept::merged`.** *Fix shape:* pre-cache
  `number_of_non_comments`, or switch the relevant maps to `unordered_map`.
- **Solver-side tuning** for solver-bound outliers (cvc5 theory hints).

**Parse-daemon follow-ups:** a CMake `FIXTURES_SETUP/CLEANUP` so
`ctest -R python-` auto-starts the daemon; an in-memory parse cache keyed
on `(path, mtime)`; a multi-process pool for parallel parse requests.

---

## 9. Precision clusters (sound today; precision misses)  {#precision}

All items here are **sound** (misses / over-approximations, never false
alarms). The nested-mutable-aliasing item below WAS a false proof; it is now

### Fuzzer-found precision residuals (2026-07-02) — sound over-approximations {#fuzz-precision}

The PLR differential fuzzer catalogued three sound precision misses. Two are now
CLOSED (2026-07-02); the third rides with the set-representation project:

- **`*args` value unpack** (`f(*t)`) — **CLOSED (`55d3efaf5a`,
  `star-arg-value-unpack`).** PLR §6.3.4 / PEP 448: a `*`-prefixed iterable
  expands into consecutive positional arguments. Root: a tuple `*`-unpack was
  misread with list layout (`{length, data[]}`), so the element values were not
  bound; now a tuple struct's operands (its elements) are spread directly (list
  `*xs` / literal `*[..]` were already handled). Arity check unchanged.
- **List-backed set operations & set-comprehension length** (`{"a"}|{"b"}`,
  `{e for …}`) — **OPEN.** PLR §3.2 / §6.2.5: `set` is a distinct type with
  order-insensitive, deduplicated membership; a set display/comprehension keeps
  one representative per equal element. The frontend models a non-int set as a
  `python_list` (no dedup on `|`/`&`/`-`/`^`, and SetComp routes through the
  list-comprehension path), so `len` over-counts. This is the PRECISION face of
  the same root as the deferred §0 set-representation item — a real `python_set`
  (element array + canonical-key dedup, reusing `canonical_key`) would make both
  the soundness (list-bitwise, already closed) and precision (union / comp len)
  faces precise at once. Deferred with that project.
- **Same-category ordering RESULT** (`True < 2`, `{1} < {1,2}`) — **CLOSED
  (`d4e0e27c7b`, `compare-bool-set-result-precision`).** PLR §6.10.1: `bool` is a
  subtype of `int`, so a concrete bool operand is promoted to int for ordered
  comparisons (the relation was built at bool width, truncating the other side).
  PLR §3.2: `set` ordering is the subset partial order, now modelled as the
  bitmap subset predicate (`A&B==A` for `<=`, `+ A≠B` for `<`).

**Rounds 5–6 residuals (2026-07-02) — OPEN, distinct roots, low priority.** Each
is a sound-direction FALSE ALARM tracked by the PLR-fuzz false-alarm list; none
is a whole-group and none is a quick win:
- **Comprehension over `range(param)`** (`def f(n): sum([i*i for i in
  range(n)])`; `f(3)` FAILs). Root: the function summary converts the
  comprehension ONCE with `n` symbolic — it is not inlined/specialised at the
  concrete call `f(3)`, so the materialised list has symbolic length and the sum
  is unprovable. A CONSTANT-range comprehension IS precise (`sum([i*i for i in
  range(3)])` PASSes). This is the function-summary/symbolic-loop-bound
  limitation (PLR §6.2.4), not a comprehension-model bug; a fix needs call-site
  specialisation or symbolic-range sum reasoning (not local).
- **Walrus-in-comprehension** (`[y for x in … if (y := x*2) > 2]`) length
  (PLR §6.2.8) — the `:=` binding inside a comp filter is not tracked precisely.
- **`bytearray`** — `len(bytearray(b"ab")) == 2` PROVES, but a spurious uncaught
  exception fires at the `len` site (a stray raising-op/model-bound check on the
  bytearray path; §4.8). Investigate + suppress.
- **Custom `__iadd__`** in-place result (`c += x` dispatching a user `__iadd__`)
  — not modelled (nondet). (**`pow` CLOSED 2026-07-03** `bc13e1f145`: builtin
  `pow(a,b[,m])` now routes through the **/% operator lowering; **`zip` CLOSED**
  same commit: the two-list case materialises a precise list of tuples.)
- **Any-param store→read VALUE** (`def f(o): o.x = 5; return o.x` returns nondet,
  not 5; PLR §3.3.2). The attribute-error store false alarm is closed
  (`276f4ff045`); the VALUE does not propagate because an Any/`python_value`
  param has no concrete struct slot for `x`. A fix needs a per-Any-instance
  attribute store map — the same per-instance-identity root as the deferred
  dict-value-by-ref / container-element Phase 4.



Investigated the "symbolic-key dict precision" cluster end-to-end; it is **not a
single architectural root** — four distinct sub-cases:
1. **symbolic-key build + constant-key read** (`for k,v in src.items(): d[k]=v` then
   `d["const"]`) — **already works** (the `github_3684` shape verifies), and a read
   of a definitely-unwritten key still raises `KeyError` (soundness intact).
2. **int/bool-keyed constant re-store** (`d={1:10}; d[1]=20; d[1]`) — **FIXED**
   (commit dropping the string-only const-fold for the dict on a non-string
   constant-key store, so the read uses the updated runtime array;
   `dict-int-key-restore`). Was a stale-read precision bug.
3. **dict-VALUE in-place mutation** (`d[k]=[]; d[k].append(x)`; also literal
   str-keyed `{"a":[10]}; d["a"].append`) — **OPEN**: the subscript-read value is
   a by-VALUE copy, so the append does not propagate (only the int-*literal*
   value happens to alias via the int-keyed lvalue value-slot). This is the
   documented **dict-value-by-reference** limitation (per-instance value
   identity) — see [dict-value-byref plan](python-frontend-dict-value-byref-plan.md).
4. **genuinely symbolic/nondet key** read — **OPEN**: over-approximates to a
   nondet value/length, so a downstream `.append` capacity guard or `KeyError`
   fires spuriously. Deep symbolic-dict-modelling work.
Sub-cases 3 and 4 are deep (not point fixes); 1 and 2 are resolved.

### Corpus precision-gap DIFF triage (2026-06-23) — `got=FAILED exp=SUCCESSFUL`

Triaged the sweep rows where we FAIL a program that should verify (the
user-visible "raise the PASS count" set). Finding: these are a **long tail of
individually-rooted moderate/hard cases, NOT a clean whole-group** — in
particular the `github_3560` family (initially hoped to be one easy root) is
**hard on both backends**. Per-case root cause:

- **`github_3560` / `_1` / `_3` / `_4` (symbolic `split(sep, maxsplit=1)`)** —
  `(s + ",end").split(",", 1)` with `s = input()`. **HARD, both backends:** the
  refined string solver cannot prove the substring relations of even the
  hand-expanded `find`+slice model on a symbolic concat (refined-string
  ceiling); native (`--cvc5`) either returns nondet for `split` or **times out**
  on the `find`+`substr`+concat+equality. A bounded `maxsplit=N` split IS
  exactly `N` `find`+slice ops in principle, but neither backend discharges it
  on a symbolic subject today. Research-grade (symbolic-string reasoning).
- **`function-default-function-var` (PLR §8.7) — FIXED (`32bf9f7acd`).** Root was
  NOT the default value-freeze (that worked) but **higher-order
  monomorphisation**: a callable-valued NAME default (`operator=cur`, `cur=mul`)
  was dispatched to `cur`'s *current* binding, so after `cur=sub` the defaulted
  call `do_op(2)` was specialised to the `sub` variant. Fix: `convert_module_body`'s
  def-time freeze loop now also snapshots the callable a Name default resolves to
  (def-time `function_aliases`), and `try_monomorphise_call` consults that
  snapshot before live resolution. +1 corpus PASS, 0 regressions; guard
  `func-default-callable-reassign`.
- **`forward-declaration5` — FIXED (`007bd7c53a`).** Was NOT scoping: a
  **forward-reference in return-type inference**. Sub-pass 1b registered
  unannotated functions with the int default and the real type was set only in
  source order during body conversion (1c), so `f` returning `g()` (with `g`
  defined later) was typed against g's int default → downstream false alarm
  (`f() == "global"` folded to constant-false). Fix: new sub-pass **1b.4**
  infers unannotated return types from the body (constants, calls to user
  functions / class constructors) and iterates to a **fixpoint** so forward
  tail-call chains (f→g→…) converge before bodies are converted; only refines a
  determinable type (conflicts→`python_value`, undetermined→unchanged), so it is
  sound. +1 corpus PASS, 0 regressions; guard `forward-ref-return-type`.
  Forward refs whose callee returns a CONTAINER (dict/list/tuple) are now
  ALSO handled (`f0c…` follow-up): sub-pass 1b.4 was unified to call the same
  `infer_return_type_from_body` as 1c (which gained bare-constant + tail-call
  cases), so containers/tuples/class-constructors/tail-calls all resolve
  across forward references with 1b and 1c in exact agreement. (That unify
  also tightened the resolver: a value-return + a None-return now always
  yields `python_value` / Optional regardless of scalar type — fixing a
  transient regression in the `github_3563*` Optional-dispatch tests.)
- **`builtin_all_genexp_inner_iter_shadow` — re-diagnosed: NOT scoping.**
  Shadowing works (the list-comp form `[x for x in xs for x in range(x)]`
  passes). The failure is **`all()`/`any()` folding over a 2-generator genexp
  when the two loop vars are the SAME (shadowing) AND the inner iterable is a
  data-dependent `range(x)`**: the 2-generator fold path
  (`call_builtins.cpp` ~3102) explicitly bails on `outer_var == inner_var` and
  only handles static list/Name inner iterables, so it falls through to the
  single-generator path which ignores the inner `for`. Narrow, intricate
  fold-unroll extension (not a group); deferred.
- **`github_3594`** — `"ß".upper() in ("SS","ẞ")`: Unicode case-mapping
  (ß→SS); `upper` is ASCII-only. HARD (Unicode case maps; see the strings-plan
  `casefold`/`title` residual).
- **`constants` (`uint64(...)`), `gb-2915` (local package `import l; from l.ks
  import foo`)** — test-specific (an unusual width-typed builtin; a local
  package-import path), not general gaps.
- **`complex_constructor_extended` / `complex_math_typeerror_edges`** — complex
  precision; `complex(<non-literal str>)` parse is the strings-plan residual.

**Net:** no single fix raises many; the largest cluster (`github_3560`) is the
refined-string-ceiling / native-perf-cliff, already the documented strategic
hard problem. Recommended order if pursued: `function-default-function-var`
(clean §8.7 fix) → the two scoping cases → defer the symbolic-split/Unicode/
complex ones (hard) and the test-specific ones.

**Update (2026-06-23, soundness + flag-artifact + string-method pass):**
- **Soundness bucket cleared.** The `got=SUCCESSFUL / exp=FAILED` DIFFs have no
  default-config false proof: `github_3836_fail` FAILS correctly under the
  sweep's `--unwind 10` (CSV verdict is a harness artifact); `global2_fail` is
  an unwind-bound artifact (`range(15)` needs unwind ≥ 15); the rest are
  flag-dependent (`--python-check-annotations`, `--python-raising-ops-check`,
  `--fixedbv`); `string-nondet-embedded-null` is sound under our documented
  `nondet_string(N)` == EXACTLY-length-N contract (`nondet_str()` covers
  [0,15]).
- **Flag-artifact finding (REVISED 2026-06-23).** Initial impression was that
  the DIFF count was heavily inflated by the sweep's uniform `--unwind 10` vs
  per-test flags. A proper re-audit (running each `got=FAILED/exp=SUCCESSFUL`
  DIFF with its OWN unwind + check flags, dropping only solver/`--ir`/
  `--smt-during-symex`/`--incremental-bmc`/`--nondet-str-length` which our cbmc
  rejects) shows **30 of 32 still FAIL** — they are GENUINE precision gaps, not
  config artifacts (only 2 inconclusive: `nondet_list4/5`). So the precision
  backlog is real, ~30 gaps, clustered: symbolic-split `github_3560*` (4, hard);
  string `string-casefold-accent`/`github_3594` (Unicode, hard) +
  `string-index-empty-inverted`/`string-replace-count-nondet-success`
  (tractable); nondet/list `nondet_list2`/`list_extend12,17`/`range36-nondet`/
  `set_from_param`/`github_3719_4,5-nondet`/`github_3783_5-nondet` (~8, varied);
  complex (2); import `heapq_import`/`import`/`github_3667`; misc
  (`builtin_all_genexp_inner_iter_shadow`, `constants` uint64, `gb-2915`,
  `global`, `int_subclass`, `loop-invariant2`, `method-instances`,
  `object-empty-not-found`, `github_3701_14`). (Unwind-bound artifacts DO occur
  in the OTHER bucket — `global2_fail` needs unwind ≥ 15 — but not here.)
- **`str.replace` empty pattern — FIXED, constants + symbolic length
  (`9fdc5906e9`, `79525a4702`).** Constants compute the exact result
  (`"a".replace("","x")=="xax"`); a symbolic source with a constant empty
  pattern binds the exact result length `len(src)*(1+len(new))+len(new)` on both
  back-ends (content nondet, sound). Flipped `string-replace-empty-nondet-success`
  (PASS 2709). Guard `string-replace-empty-pattern`. RESIDUAL:
  `string-replace-count-nondet-success` is a different case (non-empty pattern +
  CONTENT assertion on an `assume`-constant string → needs assume-folding);
  `string-index-empty-inverted` needs `str.index("",start,end)` inverted-bounds
  `ValueError`. The "empty-arg" cluster is themed, not single-root.

**Update (2026-06-23, nondet/list cluster triage + string edges):**
- **nondet/list cluster is mostly NOT tractable point-bugs.** Triage:
  - **`github_3719_4/5` + `nondet_list2` (float) — SOUND NaN divergence, NOT
    bugs.** `nondet_float()` includes NaN (correct PLR), so `v == y` / `elem ==
    elem` are legitimately false for NaN; with NaN excluded (`assume(y==y)`)
    they pass. Our FAILED is the SOUND verdict — "fixing" to match the tests
    would require excluding NaN (unsound). MUST NOT fix.
  - **`range36-nondet`** — `len(range(n)) == n` fails for n > the materialised
    cap (range is built as a bounded list); proper fix = lazy/symbolic range
    length, a large change. (Negative-n is handled correctly: `n<0 →
    len==0`.)
  - **`set_from_param`** — `set(s)` over a string PARAMETER called with 2
    different constants; needs per-call-site specialisation/inlining (the
    constant `len(set("aaa"))==1` works). Moderate-hard.
  - **`github_3783_5` (popitem)** — real bug but deep: dynamically-added dict
    string keys are stored as pointers to distinct temp char arrays, and
    `cprover_string_equal_func` doesn't relate `keys[i]` to the literal key
    (popitem returns the right VALUE but a wrong KEY; literal-dict popitem +
    `key in d.keys()` both work). Refined-string-representation issue.
  - **`list_extend17`** — `list.extend(<generator expr>)` unsupported (extend
    with a list works). Moderate.
- **`str.index`/`find` empty-substring bounds — FIXED (`63976ea006`).** Empty
  sub is found at `start` only when `start<=len && start<=end`; inverted/
  out-of-range bounds raise ValueError (index) / return -1 (find). Also: the
  index/rindex ValueError now sets the exception TYPE so `except ValueError`
  catches it (benefits ALL index ValueErrors). Flipped
  `string-index-empty-inverted` (PASS 2710). Guard `string-index-empty-bounds`.

**Update (2026-06-23, precise-pathlib BLOCKED + Tier-4 triage):**
- **precise-pathlib — BLOCKED by two frontend limitations** (stub-only attempt
  reverted; would otherwise regress pathlib). To compute `name`/`suffix`/`stem`/
  `__str__`/`is_absolute` from the path string a stub must (a) capture the
  `PurePath(*parts)` constructor args and (b) run string ops on the stored
  path.
  1. **`self, *parts` varargs binding — FIXED (`9a6de18316`).** Method/
     constructor calls now pack trailing positionals into the `*args` list
     (`build_class_init_call`), so `len(parts)`/`parts[0]`/`name, *rest` work
     (guard `init-varargs`). Whole-group fix: any `*args` method/constructor.
  2. **constant-string tracking through instance attributes — PARTIAL.** A
     PARAM-stored attribute folds (`self.r = s; c.r.upper()` works), but a
     literal-stored one (`self.r = "x"; c.r.upper()`) and a *parts/loop-built
     `_raw` do NOT (constant tracking doesn't survive the join loop).
  3. **NEW BLOCKER — accessor string-ops perf.** With (1) fixed, a single-arg
     precise pathlib works (verified: `PurePath("/usr/lib/foo.txt").name ==
     "foo.txt"` etc.). BUT the multi-arg case (`PurePath("a","b","c")`, in the
     `python-library-functools-pathlib-enum` test) builds a NON-folding `_raw`
     via the join loop, and the accessors then run SYMBOLIC `rfind`/slice on it
     → solver blowup / **timeout**. The stub can't cheaply do "fold if constant,
     else nondet" — that needs a frontend string-method guard
     (constant-fold-else-cheap-nondet). So precise-pathlib was reverted again;
     it stays at the sound (nondet/`""`) fallback. Remaining prerequisite is now
     a FRONTEND `extract_string_value`-fold-or-bail guard for str methods, not
     varargs.
- **Tier-4 individual-DIFF triage:**
  - **`object-empty-not-found` — FIXED (`b46f2bff8d`)**: `set.pop()` now returns
    a bitmap-constrained element (precise for singletons, sound for multi).
    +1 PASS (2711).
  - `complex_constructor_extended` — fails only at `complex("5+6j")` from a
    NON-literal string variable: the documented hard `complex(<symbolic str>)`
    parse residual (strings plan).
  - `github_3667` — nested-list shallow `copy()` aliasing (`nested[0].append`
    seen through `shallow[0]`): the documented HARD per-instance-identity
    problem.
  - `method-instances` (unbound method with POSITIONAL self —
    `MyClass.m(inst)`; keyword `self=inst` works), `int_subclass`
    (`class X(int)`), `heapq_import` (heapq ops): moderate individual gaps.
  - `loop-invariant2` (`__loop_invariant` + 5e6 loop), `import`/`global`
    (local-module import): flag/feature/test-specific.

**Update (2026-06-23, constant-string propagation — premise CORRECTED):**
Investigated "constant-string propagation through attributes and call params"
as a unifying whole-group fix. **The call-param half is mostly ALREADY SOLVED**
— multi-call propagation with DIFFERENT constants works for `return s`,
`s.lower()`, `len(s)`, `s[0]`, `"a" in s`, `s + "!"` (verified passing with two
distinct constant args). It FAILS only for **container-producing ops that
materialise per-character at CONVERSION time**: `set(s)`, `sorted(s)`,
`s[::-1]`. Those need `extract_string_value` to succeed (a conversion-time
constant), which single-call 1b.5 supplies (`string_constants[param]`) but
multi-call (runtime-propagated args) does not. So:
- The real call-param gap is narrow (~1 corpus test, `set_from_param`) and would
  need per-call VALUE-monomorphisation (clone f per distinct constant arg,
  seeding `string_constants` in the clone) OR runtime-materialisation of
  `set`/`sorted`/reverse over a bounded symbolic string. A large/perf-sensitive
  change for a 1-test payoff — NOT justified now.
- The **attribute half** remains blocked by per-instance struct-value tracking
  (the documented hard per-instance-identity problem); there is no
  instance-literal map analogous to `list_literals`/`dict_literals`.
Conclusion: this is NOT the large whole-group lever it appeared to be — the
common cases already work. Recorded to prevent a mis-targeted effort.

**Update (2026-06-23, #1 string-iteration ops + #2 individual gaps):**
- **`list()`/`reversed()`/`sorted()` over a string — FIXED (`28706f7918`)**:
  iterate code points into a list of single-character strings (constants;
  `sorted("cba")` failed even for a literal before). Correctness fix, no corpus
  flip.
- **pure `int` subclass — FIXED (`4d09b5a812`)**: `class U(int)` (no own attrs)
  modelled as int for both construction (`U(5)→5`) and annotation (`x: U →
  int`). +1 PASS (`int_subclass`, 2712). Limitation: an UNannotated `x = U(5)`
  still infers x as the struct.
- **unbound instance-method positional self — FIXED (`0b3fb25977`)**:
  `Class.method(inst, ...)` now binds the explicit first positional as self
  (gated on first param == `self`, so classmethods` `cls(...)` are untouched —
  caught + fixed an intermediate `classmethod-cls-construction` regression).
  +1 PASS (`method-instances`, 2713).
- **`heapq` — BLOCKED by list sort/del pass-by-reference.** The stub models
  ops via `heap.sort()` / `del heap[0]` / `heap.append(...)`.
  **FIXED (`6091534cd4`, `73fce93762`, `48245ddbd9`).** Closing heapq took four
  layers, all now resolved:
  1. `sort` by-ref: write the sorted elements IN PLACE (not a whole-struct
     reassign) and compare the by-ref container's python_value `__int_val`
     payload (a raw `>` on the structs didn't compare values).
  2. `del l[i]` by-ref: unwrap the by-reference container to the shared list
     lvalue before the in-place shift.
  3. module/stub call by-ref: annotate the heapq stub params as `list` so the
     call site promotes the argument to a by-reference container with
     write-back (same path user-function list params use).
  4. **SOUNDNESS — call-duplication (`73fce93762`):** a python_value operand of
     a comparison is referenced twice in the lowering (tag predicate + payload
     unwrap); a side-effecting call (e.g. `heappop`, which pops a by-ref list)
     was RE-EVALUATED and the two evaluations DIVERGED → a FALSE PROOF
     (`f(h) == <wrong>` provable). Pre-existing hole, surfaced here; fixed by
     materialising such an operand into a temp once. Guards `call-eval-once`,
     `call-eval-once-fail`. heapq_import → PASS (sweep 2714, 0 regressions).
     Residual: float/mixed-payload sort still compares only `__int_val`.

**Update (2026-06-23, call-duplication class CLOSED + complex-from-var):**
- The side-effecting-call double-eval false-proof class is now fully closed:
  `==`/ordered/arithmetic (`73fce93762`) and **membership `in`** (`d210f808b0`,
  materialise a container that embeds a side-effect). Audited sound: subscript,
  boolean-op, augmented assignment, f-string. Guards `call-eval-once-fail`,
  `membership-eval-once-fail`.
- **`complex(<non-literal str>)` — FIXED:** parse via `extract_string_value`
  so a variable holding a constant string is parsed, not just a literal.
  complex_constructor_extended -> PASS (2715).

**guarded for the common cases** (2026-06-17) with a documented residual — see
it for the details. Verified against the 2026-06-08
sweep baseline.

### Nested mutable element aliasing — false proof, now GUARDED (proportionate sound fix landed 2026-06-17) {#nested-aliasing}

**This was a soundness bug, not a precision miss** (corrects the earlier
classification of `github_3667` as a sound precision miss). PLR object
identity: a Python list element that is itself a mutable container is held by
*reference*; replicating or sharing it aliases the SAME object. The frontend
stores anonymous (un-named) nested mutable literals **by value**, so every
operation that replicates or shares such an element produces independent
copies and **wrongly proved** programs that rely on (or are bitten by) the
aliasing. Confirmed false proofs (2026-06-17, were all `VERIFICATION
SUCCESSFUL` where CPython raises `AssertionError`; now reported via
`python-model-bound`, see the landed fix below):

```
g = [[0,0]]*3 ; g[0][0]=1 ; assert g[1][0]==0        # repetition
a=[[0,0]] ; b=a+a ; b[0][0]=1 ; assert b[1][0]==0    # concatenation
a=[[0,0]] ; a.append(a[0]) ; a[0][0]=1 ; assert a[1][0]==0   # append-element
a=[[1],[2]] ; b=a[:] ; a[0].append(9) ; assert b[0]==[1]     # slice copy
a=[[1],[2]] ; b=list(a) ; a[0].append(9) ; assert b[0]==[1]  # list() copy
g=[{}]*3 ; g[0]['k']=1 ; assert 'k' not in g[1]      # dict-element variant
```

The **named** variants are already correct (`row=[0,0]; g=[row]*3; …` →
`VERIFICATION FAILED`): `collect_escaped_mutables` marks a name that appears as
a list/dict element as escaped and promotes its storage to a pointer
(`make_python_value(LIST, &symbol)`), which replicates correctly. Distinct
literals, comprehensions, scalar repetition, and flat lists are all correct.
So the gap is precisely **anonymous mutable literals stored by value**.

**Architectural fix (validated, then reverted — needs completion).** The
whole-group fix is representational, at the single chokepoint of *literal
construction*: route anonymous mutable-container elements through the same
by-reference path the heterogeneous-list branch already uses (`wrap_value` →
`make_python_value(TAG, &symbol)`), so all downstream copy/replicate
operations duplicate the pointer (correct aliasing) for free — one change
fixes the entire group. A one-line spike in `convert_list`
(`python_converter_expressions.cpp`: force the `is_heterogeneous` wrap path
when `is_python_list_type(elem_type)`) **closed every false proof above AND
turned `github_3667` precise** (shallow copy now shares inner lists), with the
read path (`g[i][j]`) still precise.

**Why it is not yet landed (measured fallout).** Python lists have *reference*
element semantics but *structural* `==`. By-reference storage breaks the
value-semantics operations that assumed inline structs: the byref sweep showed
**9 regressions** — structural equality `[[1]]==[[1]]` (`list-eq1/2/6/9`),
`list_extend13/14/16`, `list_depth_test`, `github_3238` — **plus a new crash**,
net PASS 2930→2925.

**Step 1 (structural equality) — SOLVED via static tag dispatch, LANDED
2026-06-17 (`be4131cde6`).** A first prototype of `python_value_structural_eq`
that emitted ALL tag branches per element (string-solver `str_eq` + LIST-deref)
at every recursion level was O(width^depth) × string-solver cost and **timed
out at 60 s on a 3-element list** — which initially looked intrinsic. The fix
is **static tag dispatch**: when an element's tag is a compile-time constant
(the dominant literal / known-structure case) build ONLY that branch, with no
eager string-solver/deref emission for the dead branches. That collapses the
same case to **0.05 s**, and nested literals (`[[1],2]==[[1],2]`) are precise
at <0.2 s. Symbolic-tag elements use a sound bounded fallback (scalars exact;
STR/LIST by **identity-or-nondet** — same pointer ⟹ equal, else nondet;
DICT/SET/deeper ⟹ nondet), which is strictly MORE sound than the old field-wise
`equal_exprt` (that treated distinct pointers as not-equal, unsound for `!=`).
Sweep-neutral (PASS 2933, 0 regressions); fixes the latent heterogeneous
nested-equality precision bug as a bonus. **So the equality blocker is removed**
— the earlier "by-reference is intrinsically untenable" conclusion was wrong; it
was the naive all-branches encoding, not by-reference per se.

**Remaining byref blockers — re-measured under byref + cheap-equality
(2026-06-17).** With the static-dispatch equality in, re-applying the
`convert_list` wrap and running the previously-regressing tests shows the
remaining work is NOT "apply the equality pattern to extend/depth" but a
**chain of distinct consumer-side breakages**, each because a nested element is
now a pointer that the consumer must normalize:
- `github_3238` (`pascal(1)==[[1]]`): **now PASSES** — the `[[1]]` literal
  operand anchors static dispatch. Cheap-equality fixed it.
- `list_depth_test` (`a==b`, both `[[[1]]]`, depth 3): **fails** — both operands
  are *symbols* (no literal to anchor static dispatch) and the level-3 element
  is a LIST behind a materialised symbol → identity-or-nondet → nondet. Needs
  either symbol→literal resolution (via `list_literals`) or precise symbolic
  deref (the expensive path).
- `list_extend13/14/16` (`x.extend([1] + r for r in [[]])`): **fail with a
  spurious uncaught exception** at the concat/extend itself — a wrapped `[[]]`
  element flowing through `[1] + r` and the generator-extend, NOT an
  equality-cost issue. A separate consumer fix (concat/iteration must
  deref/normalise the wrapped element).
- the **crash** the original byref sweep surfaced — not yet re-triaged.

**Architectural assessment.** byref-everywhere requires EVERY consumer of a
nested element (concat, extend, iteration, equality, depth/`repr`, `in`,
dict/set subscript, …) to normalise the wrapped pointer. There is an inherent
conflict: *aliasing* needs the pointer preserved through reads/copies, while
*structural ops* need it dereferenced to a value — you cannot have both
transparently, so each consumer needs explicit handling. That is a large,
pervasive substrate, and the false proof it fixes is **corpus-invisible**.
Recommendation stands: keep the cheap-equality win (it is sound + standalone),
and for the actual soundness bug prefer the proportionate targeted guard below;
only pursue full byref as a deliberate, large, separately-scoped project. The
"static-dispatch where the tag is known, sound bounded fallback otherwise"
pattern is the right tool for each consumer *if* that project is undertaken.

**(Earlier note, now superseded for equality.)** By-value nested lists get deep
structural `==` for free from a single `equal_exprt`; the static-dispatch helper
matches that cost for the literal case and degrades gracefully (sound nondet)
for the symbolic case. (A whole-program heap model — [§5](#dict-byref) — would
*not* avoid this cost; it would universalize per-element dynamic-tag dispatch
and regress the cheap flat-scalar path, so it remains off the table.)


**Proportionate sound fix — LANDED 2026-06-17.** Option (a), the taint +
element-mutation guard, keeping the by-value representation (so the cheap
structural ops are untouched). A list symbol is tainted when it is assigned the
result of a replicating/sharing op (`l*n` / `n*l`, `a+b`, `a[:]`, `a.copy()`,
`list(a)`) whose result element type is a by-value mutable container; BOTH the
target and any Name operand are tainted (a shallow copy shares elements with
its source), and the taint propagates on a whole-list alias `h = g`. A
`python-model-bound` report+cut (`assert false` + `assume false`) is emitted
when an *element* of a tainted list is mutated in place — subscript-assign
`g[i][j] = v` (in `convert_assign`) or a mutating method `g[i].append(..)`
(`{append,extend,insert,remove,pop,clear,sort,reverse}`, guarded in
`convert_expr_stmt`, since nested-element method calls bypass `convert_call` /
`try_method_call`). Read-only access, whole-slot reassignment (`g[i] = v`), and
`g.method(..)` on the outer list stay precise; distinct nested literals and
comprehension rows are never tainted. Helper `is_aliased_list_element` +
`emit_aliased_mutation_guard`; taint set `aliased_mutable_lists`. Validated: the
five confirmed false proofs (repetition / concat / slice / `list()` / method)
now report; read-only / nested-method-write-back / distinct / outer-append /
flat-scalar stay SUCCESSFUL; native crash-scan 0/589; `regression/python` green
(+`nested-list-alias-modelbound`, +`nested-list-alias-readonly`); ESBMC sweep
PASS 2933, **0 regressions**.

**Documented residual (sound-but-incomplete, accepted tradeoff).** The guard
covers direct element mutation of a tainted list, its whole-list aliases, AND
direct element-extraction (`row = g[i]; row.append(..)` / `row[j]=..` — the
extracted name is tracked as a shared inner, `8795ef2408`). It does NOT cover:
an alias of an extracted inner that takes the escaped_mutables early-return path
(`row=g[i]; s=row; s.append(..)`), the append-of-element producer
(`a.append(a[0])`), and function-parameter / container-stored aliases — these
can still false-prove via the same aliasing. Closing them fully needs the
by-reference substrate (above), which is empirically untenable /
disproportionate. (Option (b), a coarser construction-time report, was
rejected: it cuts common read-only slice/copy.) **Do NOT pursue the byref
substrate.**



- **Method default-args not filled on optional/union-typed receivers
  {#method-default-optional} — RESOLVED (2026-06-15, `27d677fc91`).** A method
  called on a value whose static type is optional/union (e.g. the
  `Match | None` returned by `re.search`, represented as `python_value`)
  dispatched through the tagged-union path, which built the call from provided
  arguments only; omitted defaults were nondet-filled by the GOTO layer,
  making any default-driven branch nondet. Fixed by filling trailing parameter
  defaults in the `python_value` method dispatch (single- and multi-owner
  branches) from the module-independent `default_values` map that
  `convert_user_call` also uses — one fix for every defaulted method reached
  through an optional return. It made `re.search(...).group()` (no-arg) as
  precise as `group(0)`. Sound: required (default-less) args still left to the
  GOTO layer; provided args override defaults.
- **Empty-container element type defaults to `int` {#empty-container-elem-type}
  — RESOLVED (front-end annotation half 2026-06-15 `9173fea6ce`; back-end
  defensive net 2026-06-15 `1c62587a8e`).** An empty list literal `result = []`
  is given a `python_int` element type. Appending a non-int (e.g. a string)
  then emits an element-type coercion; under `--python-smt-strings` a string
  element produces an `smt_string -> signedbv` typecast that hit
  `PRECONDITION(false)` in `smt2_convt::convert_typecast` — a hard abort.
  - **(a) front-end — DONE.** `x: list[T] = []` now re-types the empty literal
    from the (authoritative) annotation in `convert_ann_assign`, so
    `parts: list[str] = []; parts.append(s)` is precise (and `dict[K,V] = {}`
    already pinned its types).
  - **(b) back-end (defensive) — DONE (`1c62587a8e`).** `find_symbols`
    pre-declares a fresh nondet (`string_cast.N`) of the destination sort and
    `convert_typecast` emits it for an otherwise-unconvertible
    `smt_string`↔scalar cast, instead of `PRECONDITION(false)`. The
    non-annotated `result = []` + call-indexed slice append in a loop no longer
    aborts — the crash class is fully removed (sound nondet on the unconvertible
    cast).
  Resolving (a) cleared blocker #1 for precise `re.findall`/`re.split`
  ([regex-position-plan](python-frontend-regex-position-plan.md) Phase 2).
- **String operations:** the `string-concat` loop cluster
  (`string-concat4/5/6/13`) and `string.digits` / `string.ascii_uppercase`
  population are **all PASS now** — closed. No open items in this group.
- **ESBMC-nondet primitives (PARTIAL):** most of the previously-listed
  residuals are **closed** (`nondet_list17/18`, `nondet_dict14` now PASS).
  Still open (DIFF): `nondet_list4` (a typed-int nondet element can take
  the None sentinel; excluding it would be an under-approximation) and
  `nondet_list5` (loop-unwinding sensitivity).
- **TIMEOUT tests — re-profiled 2026-06-15 (frontend `--program-only` vs full,
  unwind 10); no single root, now grouped by cause:**
  - **Stale (close):** `github_3560_1/3/4` now verify FAILED in < 0.2 s — no
    longer timeouts; drop from the list.
  - **Frontend/`python_value`-SSA-bound** (the `--program-only` conversion
    itself times out): `dict65` (heavy dict `.items()/.keys()/.values()` +
    `sorted`-of-tuples + tagged-union compares), `shedskin` (breadth of
    list/dict ops; frontend ~9 s), `github_3684` (frontend ~19 s). These are
    driven by the **§8 `python_value` SSA expansion** target (cap
    `field_sensitivity` depth / struct-level SSA for tagged unions) — fixing
    that should clear them.
  - **Frontend, structural** (own root): `list31` (deeply nested list literals
    `[[[]]]`, lists of dicts/sets — nested-literal construction / element-type
    prescan recursion) and `github_3626-nondet`
    (`[[nondet_int()] for _ in range(2)]` then `nested[i].pop()`/`len` with a
    symbolic index — symbolic-index-into-nested × bounded-unroll). Each needs a
    targeted profile (`scripts/profile_cbmc.py`) to pin the hot function.
  - **Solver-bound** (frontend < 0.1 s, full times out): `nondet_list6`,
    `redundancy` — formula structure / SAT-SMT, a separate (smaller) group from
    the frontend timeouts; needs formula-size / solver-tuning analysis.
- **`complex` precision (PARTIAL — numeric core fixed 2026-06-08).** A
  fresh triage of the 10 `complex_*` DIFFs found the cluster is *not* one
  root but six sub-groups. The two genuine **numeric-precision** roots are
  fixed: (a) `abs(complex)` now pins the IEEE boundaries (zero/inf/nan)
  instead of leaving a non-injective `r*r == re²+im²` constraint
  (`94e5d2fef4`); (b) integer/bool complex powers now use exact repeated
  multiplication, exact and symbolic-base-capable, instead of the lossy
  `exp(w·log z)` form (`c0e69a8aca`). Gained complex_abs_handler,
  complex_pow_handler, complex_attr_div_pow, complex_pow_special_cases
  (sweep PASS → 2911, no regressions). **(E) `complex()` argument-validation
  TypeErrors** — unknown kwargs, `real`/`imag` duplicating a positional
  arg, and `bytes`/`bytearray` rejection — is also **fixed** (`f4afdb0ac3`,
  +complex_keyword_args). **(F) `math.*` on a complex argument →
  TypeError** is **already handled architecturally**: the `math.X` dispatch
  rejects complex for every real-domain function (except `prod`/`sumprod`)
  and recursively walks List/Tuple literals and names bound to complex/list
  literals — verified for direct positional args, kwargs from a literal
  dict, and list-literal args. The remaining sub-groups are *not* numeric
  precision and remain open as distinct point/feature gaps:
  **(C) signed-zero preservation** through `complex()` construction and
  +/−/* (e.g. `complex(-0.0,0.0).real` must keep its sign) — delicate IEEE,
  low value; **(D) `complex(<str variable>)`** parsing — only constant
  strings parse today, a runtime form needs solver-level string parsing;
  **(F-residual) indirect complex-argument detection** —
  `complex_math_typeerror_edges` stresses complex reaching `math.X` via
  `**kwargs` from a *function-returned* or *aliased* dict, via an
  unannotated function return, inside a `sumprod` list arg, and the
  exception-ordering case (`ValueError` from `complex("bad")` before the
  complex-guard `TypeError`). These are fragile indirection point-cases
  with no shared root; left as a documented residual. (C)/(D)/(F-residual)
  still affect complex_binop_promotion, complex_conjugate_handler,
  complex_builtins, complex_constructor_extended,
  complex_math_typeerror_edges.
- **`math` precision (PARTIAL):** per-function domain handling. *Fix
  shape:* declarative `@c_intrinsic` domain annotations (depends on
  [§6](#modules)); cross-function tracking of return constants for
  dict/list literals.
- **`jpl` / `jpl_1` — FIXED (2026-06-08/09).** Both had reached
  `counter == -1` (which CPython never does) after the string-scoping fix
  removed the vacuity masking them: a state machine filters enabled
  actions with `list_comp(actions, lambda a: a.pre())` then runs
  `enabled_actions[random.randint(0, len-1)].act()`. Four layers were in
  play and all are now fixed: (a) the lambda's object parameter typed as
  nondet int — `4d808cefda`; (b) `list_comp` calling its function-valued
  parameter — per-call-site monomorphisation `54b829c6bd`; (c) the
  monomorphised clone comprehending over its list *parameter* —
  specialising the clone to call-site argument types + re-inferring its
  return type `eb80586ebc`; (d) the loop-based variant building the
  enabled list via `result.append(candidate)` and dispatching
  `enabled[idx].act()` — preserving the object element type on append
  `f771788f7c`. Both now verify SUCCESSFUL **soundly** (the `counter`
  invariant holds; `counter == -1` is unreachable, as in CPython).
- **`github` real-world cluster — refreshed triage 2026-06-09 (17
  precision DIFFs).** Grouped into shared-root sub-clusters (biggest /
  cleanest first):
  - **Enum (2) — FIXED (`4f58e3f7d5`).** `github_3642` (member `==` /
    `light == TrafficLight.GREEN`), `github_3642_alias` (`A.X.value` with
    `Enum as E` base). Member `.value`/`.name` resolution + enum-typed
    parameters + aliased-base recognition; see [§12](#higher-order)-style
    pre-scan in convert(). PASS 2916 → 2918.
  - **Heterogeneous dict values (3) — investigated; no sound fix.** The
    mixed-value modelling is already correct: `convert_dict` promotes a
    heterogeneous value array to `python_value`, and tagged comparison
    works (verified). `github_3719_4/5-nondet` fail only because
    `nondet_float()` may be **NaN** and `v == NaN` is correctly False (the
    assertion is false for NaN in CPython too); excluding NaN to "pass"
    would be **unsound**. `github_3783_5-nondet` is a different issue —
    `popitem()` after a string-keyed `d["y"]=v` returns the wrong key,
    which reduces to **symbolic-string-key equality** (int keys work; see
    below).
  - **`chr()` string building (2) — investigated; string-refinement.**
    `github_3090_4/5` (`s += chr(i)` over `nondet_int` assumed-constant
    code points, then `assert s == "foo"`). Constant `chr()` already folds
    and compares correctly; the symbolic case builds a non-interned string
    struct, and string `==` compares structurally (length + pointer)
    rather than by **content**, so it never equals the interned literal.
    This same **symbolic-string content-equality** gap underlies the
    `github_3783_5` string-key `popitem`. It is string-refinement
    territory best addressed by the native SMT-LIB String backend
    ([§3](python-frontend-strings-plan.md#strings)), not a fragile point fix.
  - **Module-stub + isinstance (2):** `github_2960`, `github_3286`
    (`import ll; ll.create(...)` then `isinstance(x, ll.Bar)`).
  - **Container-stored / default-arg callables (2) — FIXED
    (`efb707770a`):** `github_3690` (`{'+': lambda: 1.0}[x]()` — a callable
    in a dict-literal callee) via dict-of-callables dispatch + KeyError;
    `github_3707` (`g = f; def h(op=g): op(...)` — function as default arg)
    via default-arg callable monomorphisation. See
    [§12](#higher-order). Bonus gain `lambda12`.
  - **Singletons (per-test root, triaged 2026-06-09):**
    - `github_3772_3` (annotation says `str`, returns `int`) — **FIXED
      (`afe6acb0e0`)**: a variable annotation is a hint, so an
      incompatible scalar/string RHS keeps its value instead of coercing
      to nondet.
    - `github_3313` (isinstance-narrowing on `str | datetime`) — **FIXED
      (`49fcc4a5fe`)**: a class instance assigned to a tagged-union
      variable is now constructed into a temp and wrapped (CLASS tag +
      `__class_ptr`); previously `__init__` ran on a nondet self so the
      instance was uninitialised and the post-narrowing field read was
      nondet.
    - `github_3728` (`y.tail.head` over `Optional["List"]`) — **FIXED
      (`be02fbcffa`)**: `Optional[ClassName]` now lowers to the tagged
      union (like `Optional[container]`/`Optional[scalar]`), so a
      self-referential field reaches the instance via `__class_ptr` and is
      fixed-size, instead of being truncated to a `{__class_tag}`
      placeholder. Linked lists and trees verify; a None link still fails
      soundly (AttributeError). This + 3313 are the same architectural
      capability — the **class-instance ↔ python_value union boundary**
      (construction wrapping + field access through `__class_ptr`).
    - `github_2960` / `github_3286` (cross-module class resolution) —
      **FIXED (`15961b484f`)**: (a) `process_imported_module` resolves the
      imported module's own imports transitively (so ll.py's
      `from md import Foo` registers md's classes), (b) `isinstance` now
      resolves a module-qualified classinfo (`ll.Bar`), (c) `@overload`
      stub defs are skipped in imported modules so the real implementation
      registers.
    - `github_3667` (shallow `list.copy()` inner-list aliasing) —
      **substantial (open):** `list.copy()` is a struct (deep) copy, but
      Python's copy is shallow (inner lists shared), so after
      `nested[0].append(99)` the snapshot `shallow[0]` is still length 1
      and `shallow[0][1]` raises a spurious IndexError (imprecision, not
      unsoundness). The inner lists in `[[1],[2]]` are *anonymous* nested
      literals stored by value; `escaped_mutables` only makes *named*
      lists by-reference, so it does not apply. A sound fix needs
      anonymous nested mutable literals stored by reference + shallow-copy
      sharing + subscript/append deref — the full nested-container
      by-reference root; no minimal sound fix exists on the value-based
      representation.
    - `github_3560` (`input()` + `split`), `github_3594` (`"ß".upper()`
      unicode case mapping) — reduce to the symbolic-string /
      string-refinement root ([§3](python-frontend-strings-plan.md#strings)).
- **`decimal` cluster (4) — P1/P2/P3 LANDED (`8f8ebf3aea`, `2fcd9c7b46`;
  see [decimal plan](python-frontend-decimal-plan.md)):** the old
  `decimal.py` stub modelled `Decimal` as a **float wrapper**, unsound for
  exact decimal (e.g. `Decimal("0.1") + Decimal("0.2") == Decimal("0.3")`
  is True for `Decimal` but False in float) and unable to construct from a
  string. Replaced with a base-10 exact `(sign, coefficient, exponent)`
  model: a converter intrinsic parses `Decimal(<str/int literal>)` into
  the typed struct, and the stub implements comparison/arithmetic on the
  parts, aligning exponents via an integer `_pow10` loop (NOT `10 ** n`,
  which Python types as float). P1 (parse + accessors + equality/ordering)
  + P2 (`+,-,neg,abs,*,//,%`) cover all four `decimal*` tests. P3 added
  float/symbolic construction soundness (now an unconstrained finite
  Decimal, not 0 — which had let `Decimal(1.1) == 0` false-prove),
  special values (Inf/NaN), `quantize` (ROUND_HALF_EVEN), and exact
  terminating `truediv`. **Sound residuals:** non-terminating division +
  `sqrt` (28-digit context rounding exceeds 64-bit → nondet),
  Inf-comparison precision (nondet), bounded exponent alignment.
  Separately, `!=` now dispatches to `__ne__`/negated `__eq__` for any
  class with custom equality (`7367a713bf`), fixing value-based `!=`.
- **`lambda7` / `lambda18` body emission:** **closed** (both PASS in the
  2026-06-08 baseline).

> **Re-validation note (2026-06-08):** this doc was consolidated from a
> wave-41-era roadmap, and several entries proved stale on inspection —
> the generator cluster (§1), the regex bridge state (§4), the TIMEOUT
> list, and most of the string/nondet/lambda items above were already
> resolved. The **actual** 2026-06-08 sweep baseline (PASS 2905/3091) has
> 97 genuine DIFF mismatches — far fewer than the old roadmap implied —
> bucketed as: ~30 `github_*`, ~10 `complex_*`, ~3 `nondet_*`, and ~54
> other (notably a `casting*-fail` group). The `math`/`complex` and
> `github` fix-shapes above are still directionally right, but their
> scope is smaller than stated; a per-test DIFF triage should precede any
> push on these clusters.

**Guard-coverage audit + extension (2026-06-18).** A soundness audit of
the taint guard's *actual* coverage found it had only ever fired on the
**replication** channels (repetition `*`, concat `+`, slice `[:]`,
`copy`/`list`); three further channels that also alias an extracted
mutable inner were **unguarded false proofs** (corpus-invisible; sweep
neutral). Two are now guarded (sound over-approximation, sweep PASS 2945
= baseline, 0 regressions):
- **Self-append / insert** `a.append(a[i])` / `a.insert(_, g[i])` — taint
  the receiver when the appended value is a subscript or a shared-inner
  name (a scalar subscript is harmless: no nested mutation follows).
- **New-container literal** `h = [g[i]]` — taint the target when a list
  literal holds a subscript / shared-inner element.

**Residual (documented, NOT yet guarded): extraction from an *untainted*
list** — `r = g[i]` where `g` is a plain nested literal (no prior share
op), then mutate `r` and observe via `g[i]`. This is the matrix-row
pattern (`row = m[i]; row[j] = ...`), which is **common and correct** when
the extracted row is used on its own; tainting every such extraction
would over-report and regress real numeric code. Distinguishing the
unsound (aliasing-observed) sub-case from the sound (row-only) sub-case
needs data-flow, and the precise representational fix is the
byref-at-construction substrate that is empirically untenable (above).
So this single channel stays a known, corpus-invisible residual false
proof. (The doc previously overstated the guard as covering all unsound
patterns; this audit corrects that.)

> **Unified extraction-aliasing root (analyzed 2026-06-22).** The `r = g[i];
> mutate r` pattern here is the *same* residual as `v = a[k]; v.append(...)`
> for dicts (d3). **Direct** nested mutation now works for both containers
> via lvalue slots (lists already; dicts per
> [dict-value-byref](python-frontend-dict-value-byref-plan.md)); the shared
> residual is **extraction-then-mutate**. A slot-pointer fix
> (*by-reference-at-extraction*) was investigated and found **unsound**:
> CPython's `r = g[i]` aliases the *object*, not the slot, so it diverges
> under subscript-assign / `insert` / `pop` / `sort` / rebind /
> cross-function reassignment — a **false proof** (see the
> dict-value-byref doc for the worked CPython examples). The only sound fix
> is per-object identity = the **byref-at-construction** substrate already
> found perf-untenable, so this residual is **blocked on the same
> representation barrier**, not a missing point fix. It stays a sound,
> guarded, corpus-invisible residual.

### List-precision cluster — implementable plan (empirically triaged 2026-06-19) {#list-precision}

Triage of the spurious-failure DIFFs (`list-sort7`, `list_extend12`,
`nondet_list2/4/5`, `list13`) against the current binary shows these are
**distinct roots, not one architectural fix** — recorded honestly so each
is actioned on its merits. Whole-group vs point is flagged per item.

1. **Mixed `int`/`float` `.sort()` mis-orders — FIXED (2026-06-19).**
   `[3, 1.5].sort() == [1.5, 3]` FAILED because a mixed list is stored as a
   `python_value` tagged-union struct array and the bubble-sort fallback
   compared whole structs with `>`, ordering by the **tag** field first
   (every int before every float). The element *equality* path already
   promotes across the union; the sort comparator did not. *Landed:* the
   constant-fold sort path gained a value-keyed numeric branch — classify a
   list whose every element is a constant numeric (raw scalar or a
   `python_value` INT/FLOAT/BOOL struct), read the active field via
   `try_eval_double`, and `stable_sort` by that double key while preserving
   each element's original int-/float-typed expr (CPython reorders the same
   objects; stable for equal values like `2.0`/`2`). One change covers the
   mixed-numeric constant `sort`/`sorted`. *Validated:* gained `list-sort7`,
   `list-sort-mixed-numeric` regression added, full `regression/python` +
   corpus sweep at **0 regressions**. *Residual:* the **symbolic** (non-
   constant) mixed-numeric bubble sort still compares whole structs (tag-
   ordered); no failing corpus test exercises it — left as a documented
   follow-up (a cross-tag numeric comparator in the bubble path, mirroring
   `python_converter_compare.cpp`). *PLR:* CPython orders int/float by
   numeric value; never by tag.

2. **`extend([literal] + param_list)` value precision — ROOT SHARPENED
   2026-06-19; narrow inline-fold, shared boxed/unboxed representation.**
   The real root is **not** in `extend`/concat: a list *parameter* is
   reconstructed as a `python_value`-**boxed** element array (`__byref_cont`,
   elements `{tag,val,…}`), whereas a homogeneous literal `[5]` keeps
   **unboxed** raw-typed elements. Reading one element (`r[0]`) and `len(r)`
   unbox fine, and the runtime list-`==` has a `can_bridge` path that
   unwraps — so the only failing shape is the **inline** fold
   `f([5]) == [5]` where `f` returns its parameter *directly*: that folds to
   a constant `false` (boxed-vs-unboxed struct compare) instead of taking
   the bridge. Materialising the result first already works:
   `y = f([5]); y == [5]` PASS, and `s = r; return s` PASS. So real-world /
   corpus impact is marginal (the corpus `list_extend*` DIFFs are L3
   recursion or generator+nested-list under SMT-only flags, not this).
   *Fix-shape (deferred, fold-sensitive):* either have the "returns its
   parameter" inline fold yield the **argument's** representation, or make
   the inline list compare fall back to the runtime `can_bridge` path
   instead of constant-folding `false` on mismatched element
   representations. This lives in the regression-sensitive comparison-fold
   machinery (many `list-eq*` tests), so it should be done deliberately with
   a full sweep, not as a point patch. *PLR:* sound today (false positive on
   one inline shape; never a false proof). Part of the broader **boxed vs
   unboxed list-element representation** theme (shared with how mixed lists
   are stored — see L1).

3. **`for r in f(k-1)` spurious `UnboundLocalError` — ROOT SHARPENED
   2026-06-19; deep architectural item, NOT a point fix.** Isolation
   nailed the trigger to a **recursive self-call in the loop iterable**
   (`for r in f(k-1)` inside `f`), independent of the accumulator type
   (`ret = 0` scalar reproduces it; empty-list is irrelevant). Mechanism:
   the path-sensitive unbound check asserts a **single function-scoped
   `python::f::<local>$bound` flag**, and all locals are **static
   per-function symbols** (the frontend has no per-activation call stack —
   recursion is bounded inlining). On `for r in f(k-1)`: the outer
   activation sets `ret$bound = true` (`ret = 0`), then evaluating the
   iterable **re-enters `f`**, whose entry resets `python::f::ret$bound =
   false`; the base case (`k==0`) returns **without** re-assigning `ret`,
   so the shared flag stays `false`, and the outer activation's next read
   (`ret = ret + r`) sees `false` → spurious `UnboundLocalError`. A
   non-recursive call in the iterable (`for r in g()`) is fine because `g`
   owns *different* symbols. **Why it is not a point fix:** the correct
   remedy is per-activation local storage (a real call-stack / save-restore
   of locals **and** their `$bound` flags around a self-recursive call) —
   the same static-symbol limitation also lets a recursive callee clobber a
   caller's local *values*, so this is one facet of a model-level gap, not a
   sort/list bug. It deserves its own work item (candidate: save/restore the
   recursive-self-call frame's locals+bound-flags at the call chokepoint, or
   move locals to an activation record). **Soundness caution:** the
   `$bound` flag underpins a real PLR §4.2.2 check; any change must not
   weaken genuine `UnboundLocalError` detection — validate against
   `unbound-local-*` regressions and a full sweep. Until then this stays a
   sound **false positive** (over-reports; never a false proof).

4. **`nondet_float()` NaN domain — PLR/soundness, NOT a bug to "fix".**
   `nondet_list(8, nondet_float())` then `assert elem == elem` FAILS
   because a nondet float can be `NaN` and `NaN != NaN`. This is the
   **PLR-correct** result: `NaN` is a valid `float`, so the assertion is
   genuinely not guaranteed. The corpus expects `SUCCESSFUL` only because
   ESBMC's `nondet_float` *excludes* NaN — which is **unsound** (it would
   miss NaN-triggered bugs). **HARD constraint: do not match the corpus by
   hiding NaN.** Options: (a) **accept the DIFF** (recommended; sound), or
   (b) add an opt-in, explicitly-documented-as-unsound
   `--python-nondet-float-finite` precision switch. The default stays
   NaN-inclusive.

### Complex-precision cluster — implementable plan (triaged 2026-06-19) {#complex-precision}

Two roots (`complex_binop_promotion`, `complex_builtins`,
`complex_conjugate_handler`, `complex_constructor_extended`):

1. **IEEE float-edge semantics in complex parts — DONE (2026-06-19), IEEE
   logic centralised in `util/ieee_float`.** The failures were all
   **signed-zero** subtleties (not the overflow/divzero edges first
   suspected): `copysign`, `fabs`/`abs`, complex construction of `-0.0`,
   and `0+0j` truthiness. Per review, the IEEE semantics now live in
   general, **unit-tested** helpers rather than ad-hoc frontend code:
   `util/ieee_float` gained `ieee_signbit` / `ieee_fabs` / `ieee_copysign`
   (sign = the sign **bit**, so `-0.0` is negative — a `x < 0` test is
   wrong), with dedicated Catch2 tests. The frontend now delegates:
   `math.copysign`→`ieee_copysign`, `abs(float)`→`ieee_fabs`, complex-abs
   magnitude assumes a clear sign bit, complex truthiness uses IEEE float
   equality (`-0.0 == 0.0`), and `complex()` imag accumulation preserves a
   `-0.0` addend. *Validated:* `complex_binop_promotion`, `complex_builtins`,
   `complex_conjugate_handler` all flipped DIFF→PASS; unit + full
   `regression/python` + corpus sweep at **0 regressions**; new
   `ieee-signed-zero` regression. *Note:* the C99-Annex-G complex mul/div
   overflow cases were not the failing ones and remain on the naive
   formula (sound; no failing corpus test) — a future `ieee_float` helper
   if needed.

2. **`complex()` constructor + dunder protocols — B + C DONE (2026-06-19);
   A moved to the strings plan.** `complex_constructor_extended` went from
   16 failing asserts to 2.
   - **A. `complex(<non-literal string>)`** — runtime parsing of a symbolic
     complex string (`"5+6j"`→(5,6)); a **string-solver** task, now tracked
     in the [strings plan](python-frontend-strings-plan.md#strings). The
     only remaining failures in the corpus test (the literal-string forms
     already fold).
   - **B. `__complex__`/`__float__`/`__index__` dunder dispatch — LANDED**
     (`python_converter_call_builtins.cpp`): `complex(obj)` dispatches the
     numeric dunders in CPython priority order, materialising the call into
     a temp; a wrong return type raises `TypeError` (PLR: `__complex__` must
     return complex, etc.), while unannotated/`python_value` returns fall
     through soundly (no false positive); a dunder that itself raises
     propagates.
   - **C. `TypeError` matrix — LANDED**: string-first-with-second
     (`complex("1",2)`), str/bytes second arg, and >2 positional args are
     now flagged (all genuine CPython `TypeError`s; sound to add).
   *Validated:* `complex-constructor-dunders` regression added; full
   `regression/python` + corpus sweep at 0 regressions. *Residual:* only A
   (strings plan).

> **Architectural verdict (answering "is there a whole-group root?"):**
> mostly **no** — the spurious-failure DIFFs are separate roots. The real
> whole-group levers are narrow: the mixed-numeric **compare/sort**
> promotion (item L1, covers sort/min/max) and the **complex IEEE-edge
> helper** (item C1, covers the arithmetic/abs/conjugate edges). The
> recursion-binding miss (L3) is a genuine cross-cutting root but in the
> recursion lowering, not in list code. The remaining message-format FAIL
> rows (`github_3010*`/`3015*`, `casting*-fail`, `range*-fail`) are the
> cosmetic NO-PLAN output-format item, tracked separately — not precision.

### `github_3560` family + dict/set spurious failures — triaged 2026-06-19 (each maps to a known area)

Empirical triage converted these "no plan" DIFFs into concrete fix-shapes;
they are **distinct features**, not one root:

- **`github_3560` / `github_3560_1`** = `str.split(sep, maxsplit)` on a
  **symbolic** string (`(input()+",end").split(",",1)`). This is the
  **split list-valued residual** already tracked in the
  [strings plan](python-frontend-strings-plan.md#strings) (variable-count
  result; native or a bounded list-valued lowering). Not an everything-else
  cluster — re-pointed there.
- **`dict_fromkeys` — DONE 2026-06-19 (whole-group via shared
  `build_dict_value`).** Extracted a `build_dict_value(pairs)` from
  `convert_dict` that infers element types, **de-duplicates equal constant
  keys** (PLR §6.4, last value wins), pads, and guards capacity.
  `dict.fromkeys(list-literal[, value])` builds (key, value) pairs (value
  defaults to `None`) and reuses it. The dedup also **fixed duplicate-key
  dict literals** (`{1:5,1:5,2:5}` was len 3, now 2). Flips `dict_fromkeys`;
  0 sweep regressions. New `dict-fromkeys-dedup` regression. (Residual:
  `fromkeys` over a non-list iterable, and the int/float-key-equality edge
  `{1:.., 1.0:..}`, are not deduped — uncommon.)
- **`dict_setdefault_list` — the dict-VALUE-by-reference limitation
  ([§5](#dict-byref)); NOT a standalone setdefault fix (characterized
  2026-06-19).** Empirically, *all* mutation of a list stored as a dict
  value is lost, not just via setdefault: `a={1:[]}; a[1].append(5)`,
  `v=a[1]; v.append(7)`, and `a.setdefault(1,[]).append(v)` all fail,
  because dict values are stored **by value** in the values array (a
  retrieved value is a copy; `setdefault` returns a copied temp; an empty
  `{}` even infers an `int` value type so storing a list mismatches). A
  correct fix is the dict-value-by-reference representation (mutable values
  behind a pointer, like the list-element `escaped_mutables` mechanism),
  see
  [dict-value-byref](python-frontend-dict-value-byref-plan.md): Option 2
  (lvalue value slots) is **LANDED for int keys** (`a[k].append`,
  `setdefault(k,d).append` now mutate in place, 0 regressions). The
  remaining `dict_setdefault_list` failure is the empty-`{}` value-typing
  residual (`a={}` infers an int value type); string-keyed dict-value
  mutation and `v=a[k]` extraction-aliasing are documented residuals.
- **`set_from_param` — NOT a set fix; multi-call constant-fold conflation
  (characterized 2026-06-19).** `set(<str>)` itself works (constant-folds a
  string to a unique-char bitmap; `len(set("abc"))==3`, and a single
  `f(s)=len(set(s.lower()))` call folds). The failure is that
  `set_from_param` calls `f` **twice** with different constant args
  (`f("aAa")`, `f("abc")`): the body is converted once, so arg-side
  constant propagation (`string_constants[s]`) can't hold both — both calls
  read one conflated value. This is a general
  function-called-with-different-constants constant-fold limitation (the
  monomorphisation/clone-per-call-site machinery doesn't cover the
  string-constant-fold case), not a `set` bug. Deeper than a point fix.

*Net:* one (split) folds into the strings plan; `dict.fromkeys` is an
implementable standalone feature; `setdefault`-returns-mutable is dict-by-ref;
`set(str)` is set-from-iterable. No new architectural root.

---

## 10. Attribute / descriptor protocol residuals (PLR §3.3.2)  {#descriptors}

**Status: PARTIAL.** `@property` on all receiver shapes (incl. inherited
via MRO), `__getattr__` fallback, and stateless custom-descriptor `__get__`
are landed.

**Residuals (KNOWNBUG, sound):**

- **Non-data-descriptor (method) shadowing** (`method-shadow`):
  an instance attribute shadowing a method. **RESOLVED (2026-06-22,
  `7dd6429f0d`).** A method-shadow attr (`c.m = v` for a method `m`) gets a
  `python_value` storage field + a runtime `__shadow_m` flag; a bare read
  `c.m` dispatches via `if(__shadow_m) instance.m else <nondet>` (the
  unshadowed fallback is a sound nondet over-approximation; method CALLS
  `c.m()` are unaffected). Reuses the existing class-level-data-attr
  shadow-fallback ternary, extended to non-data descriptors. 0 sweep
  regressions.
- **Custom-descriptor `__set__` + stateful `__get__`. DONE (2026-06-22).**
  `c.x = v` routes through `__set__` (`emit_descriptor_set`), `c.x` through
  `__get__`; the instance is boxed as a CLASS `python_value` so `obj._v`
  aliases it, and a 1a-bis re-pass (third condition) re-converts descriptor
  methods after the field-owning class is registered, so forward-defined
  owners resolve. Stateful descriptors verify (`data-descriptor-stateful`,
  `data-descriptor-state-forward`, `data-descriptor-set`).

**Instance-`__dict__` substrate — PLANNED (2026-06-15 spike).** Today an
instance is a fixed CBMC struct whose fields are the attributes discovered by
scanning `__init__`/the class body (`member_exprt{obj, attr,
st.get_component(attr).type()}` throughout `python_converter_assign.cpp`), so
there is nowhere to store a *dynamic* attribute, a shadowing instance entry, or
a stateful descriptor's per-instance state. The fix is a per-instance
**`__dict__`** (a string-keyed `python` dict `[str, value]`, now efficient
after the §5 inlining) plus routing attribute access through the CPython
lookup order (PLR §3.3.2 descriptor protocol + §3.2):

1. data descriptor (defines `__set__`/`__delete__`) found on `type(obj).__mro__`
   → `descr.__get__` / `descr.__set__`;
2. `obj.__dict__[attr]` if present;
3. non-data descriptor (`__get__` only) or plain class attribute on the MRO;
4. `__getattr__` fallback, else `AttributeError`.

**Hybrid (perf):** keep the fixed struct fields for *declared/annotated*
attributes (the current fast path) and add the `__dict__` only for the dynamic
remainder, so common code is unaffected. **Phases:**

1. **Instance `__dict__` for dynamic attributes** — a write to an attribute not
   in the struct stores into `__dict__`; a read of one reads from `__dict__`
   then `__getattr__`. Fixes dynamic attribute assignment. **PARTIAL via static
   discovery (2026-06-17, `9f52de49ee`):** instead of a runtime `__dict__`, a
   whole-program pre-pass discovers `<x>.attr = ...` for `x` a typed parameter
   (pre-existing) OR a local bound to an instance (`c = C()` / `c: C`, new) and
   declares `attr` as a struct field up front. Covers the common literal-name
   case with no per-instance storage cost; the **runtime `__dict__` is still
   needed** for truly-dynamic names (`setattr(o, computed, v)`), instances
   returned from functions / aliased through containers, and method shadowing
   (next).
2. **Shadowing** — **DONE (2026-06-22, `7dd6429f0d`).** A method-shadow attr
   gets a `python_value` field + `__shadow_m` flag; bare reads dispatch via
   `if(__shadow_m) instance.m else <nondet>`. Fixed `method-shadow` (was
   KNOWNBUG). The static-discovery phase still skips method-named attrs for
   *field* declaration of non-shadow uses; the shadow path declares the field
   when a `c.m = v` (m a method) is discovered.

   **Whole-group primitive — bound-method-as-value boxing — LANDED
   (2026-06-22).** A bound method is now boxed as a runtime CLOSURE
   `python_value` capturing `self` (`box_bound_method`; see
   [§12](#higher-order)), so it flows through containers / conditionals /
   returns and dispatches self-first. This is the shared primitive for the
   group: it can now make (a) the unshadowed shadow-ternary fallback EXACT
   (replace the nondet with `box_bound_method(C::m, self)` — a small,
   optional precision follow-up; the nondet is already sound), and (c) the
   runtime-`__dict__` method fallback (phase 3). Higher-order bound-method
   values (b) are done.
3. **Custom data descriptors** — `__set__` / stateful `__get__`. **DONE
   (2026-06-22).** `c.x = v` routes through `emit_descriptor_set` →
   `__set__`; the instance is boxed as a CLASS `python_value`
   (`coerce_to_typed_slot`, sets `__class_tag`) so `obj._v` aliases the
   instance; a stateful descriptor (`__set__` stores `obj._v`, `__get__`
   reads it back) verifies (`data-descriptor-stateful`,
   `data-descriptor-state-forward`).

   **Whole-group root + fix — LANDED.** `obj.attr` on a `python_value`
   resolves at *conversion time* against `class_types`; a
   **forward-referenced** class/field (defined later in the file) used to
   bake a nondet — a *group* root governing any `python_value` attribute
   access to a later-defined class/field, not just descriptors. Fixed by a
   third **1a-bis re-pass condition**: re-convert a class if any method
   accesses `<p>.attr` on a non-self UNANNOTATED parameter (a
   `python_value`), so its body re-converts after the full 1a loop has
   registered every class struct (incl. discovered dynamic attrs). The
   re-pass is idempotent; 0 sweep regressions, +0.7% wall time. Closes the
   common forward-defined stateful descriptor pattern AND non-descriptor
   forward-referenced field access (`forward-ref-field-access`).

**Risk:** the attribute-access reroute is pervasive; mitigated by the hybrid
fast path. This substrate also subsumes `setattr`/`getattr` with dynamic names.

---

## 11. icontract → DFCC contracts  {#icontract}

**Status: PARTIAL (substantially landed).** `@require` / `@ensure` /
`@snapshot` / `@invariant` route into CBMC's DFCC machinery; single-level
Liskov inheritance composition (precondition OR-weakening, postcondition
AND-strengthening) works, with a regression suite. See the architecture
doc's contracts section for the bridge semantics.

**Residuals:**

- **Multi-level Liskov inheritance** composition across a 3+-deep class
  chain — single-level is confirmed; multi-level is not. *Fix shape:*
  recurse the OR/AND composition through the full MRO.
- **MRO precedence for mixin override conflicts** uses first-found-wins
  rather than strict C3. *Fix shape:* use the existing `class_mro` C3 order
  in the contract-inheritance walk.
- **Contracts on async functions: NO PLAN YET** (depends on
  [§13](#async)).

---

## 12. Higher-order functions / function values  {#higher-order}

**Status: PARTIAL.** Function aliasing (`g = h`), lambda-returning
functions, and bound-method reassignment are tracked via
`function_aliases` / `lambda_returning_functions` side-tables.

**Bound method as a runtime value — LANDED (2026-06-22).** A bare method
read `c.f` (not immediately called, not an alias target) is boxed as a
runtime bound-method value (a CLOSURE `python_value` capturing `self`,
reusing the fat-closure runtime; `box_bound_method` +
`bound_method_closures` self-first dispatch). This lets a bound method
flow through a **container** (`handlers=[c.f]; handlers[0]()`), a
**conditional** (`m = c.f if cond else c.g; m()`), and a **function
return** (`pick(c)()`) and be dispatched later — each previously a "no body
for callee" false positive. The direct `m = obj.f; m()` case keeps using
the (cheaper) conversion-time alias. Bound methods with args dispatch
self-first; negatives correctly FAIL. Regression `bound-method-value`; 0
sweep regressions. This is the shared bound-method-as-value primitive
([§10](#descriptors)) that also enables an exact method-shadow fallback
and the runtime-`__dict__` method fallback.

**Object-accessing lambda parameters — FIXED (`4d808cefda`).** A lambda
parameter used as an object (`lambda p: p.age`, `lambda a: a.m()`) was
typed by the body heuristic as `int`, so member access / virtual dispatch
on it was nondet. It is now typed `python_value` (matching regular
unannotated parameters), so these resolve on the argument's runtime class.
This is what made the polymorphic-dispatch half of jpl tractable, and it
also makes object key/predicate lambdas work as arguments to the builtin
HOFs `filter()` and `map()` (verified).

**Calling a function value indirectly — LANDED via per-call-site
monomorphisation (`54b829c6bd`).** A callable passed as an argument and
invoked through the *parameter* (`def apply(fn, x): return fn(x)`) used to
hit "no body for callee" → nondet. `convert_user_call` now detects a
positional argument that is a resolvable callable (lambda, or a name bound
to a function/lambda) whose matching parameter is *called* in the callee
body, builds/reuses a freshly-scoped **clone** of the callee with that
parameter bound to the callable (reusing the decorator `function_aliases`
+ body-re-conversion machinery), and redirects the call to the clone;
redundant callable args become nondet placeholders. The clone is cached
keyed by callee + bound-callable ids, so a loop reuses one clone and
distinct callables get distinct clones — sound for multi-callable HOFs
(no last-binding-wins). Handles lambda/named-function args and nested HOF
application; gained `higher-order2`, `callable4`, `github_3720`. The clone
is also **specialised to the call-site argument types** (refining an
unannotated `python_value` parameter to the concrete `list[int]` passed)
and **re-infers its return type from the specialised body**, so a HOF that
comprehends over its list parameter (`def keep(xs, p): return [x for x in
xs if p(x)]`) verifies precisely for both int and object elements; this
fixed **jpl** (now PASS, soundly). Falls back to the sound nondet path for
the unresolved cases below.

**Object lists built via `append` — FIXED (`f771788f7c`).** A HOF (or any
code) that builds a list of objects with `out = []; out.append(elem)` and
later dispatches `out[i].method()` used to mis-dispatch: the empty list
defaulted to a scalar element type that dropped the class tag. The
empty-list element-type prescan now infers `python_value` for object
appends (constructor, subscript `xs[i]`, or a name bound to one), and the
monomorphised clone re-runs the prescan in its own scope, so this works
through a HOF over a list parameter too. This closed **jpl_1** — the last
jpl residual — so both jpl and jpl_1 now verify SUCCESSFUL **soundly**. A
follow-up (`1ad49a3c60`) extended the subscript handler to deref a
**by-reference list parameter**, so a *non-HOF* function building an
object list from a list parameter (`def collect(xs): out=[];
out.append(xs[i])`) dispatches correctly too.

**Immediately-applied lambdas — FIXED (`528355daab`).**
`(lambda ...: ...)(args)` is now converted and called (arithmetic,
multiple parameters, and attribute/method dispatch on an object argument),
instead of falling through the empty-callee path to nondet.

**`sorted(key=lambda o: o.attr)` over objects — FIXED (`ef4e9735e7`).** The
runtime sort now compares the named attribute of each element (a member
access on the element struct) instead of the whole struct, so object lists
order correctly (ascending and `reverse=True`). Keyless sorts and the
constant-fold int/string fast paths are unchanged.

**Container-stored callables — LANDED (`efb707770a`).** A call whose callee
is a subscript of a dict *literal* of callables
(`{'+': add, '-': sub}[op](5, 3)`, `{'+': lambda: 1.0}[x]()`) now
dispatches: a result temp is assigned per entry under a `key == entry_key`
guard that calls that entry's callable, and a key matching no entry raises
KeyError (PLR §6.10). Falls through to the generic nondet callee path when
the dict values are not all resolvable callables (so non-callable dict
subscripts are unaffected). Gained `github_3690` (+ bonus `lambda12`).

**Default-arg callables — LANDED (`efb707770a`).** `try_monomorphise_call`
now also binds a parameter whose *default* value is a resolvable callable
and which is called in the body (`g = f; def h(op=g): return op(1, 1)`
called as `h()`), not only positionally-passed callables. Gained
`github_3707`.

**Residuals (sound; still open).**
- Callables stored in a *named* container (`d = {...}; d[k]()`) or in a
  list, and closures through containers
  ([§2 phase 4](#closures)), remain unmodelled — the dispatch above
  covers dict *literal* callees and the monomorphisation clone covers
  *argument-passed* / *default-arg* callables.

---

## 13. Async / await  {#async}

**Status: PARTIAL** (reclassified 2026-06-15 after a spike — the prior "no
plan yet" was stale). The **sound concurrency-collapsing design is already
chosen and partly implemented**: `await EXPR` is lowered to `EXPR`
(`python_converter.cpp:4725`, sequential / no concurrency), `async def` is
registered and called like a regular function (`defs.cpp:1284/2212`), and a
real `asyncio` stub (`src/python/library/asyncio/__init__.py`) collapses the
event loop (`run`/`run_until_complete` pass the eagerly-evaluated coroutine
value through, the loop is a no-op). Verified working: `assert (await f(4))
== 5` *inline* is SUCCESSFUL — `await` evaluates the coroutine to its return
value.

**Live gap (specific):** binding an `await` / async-call result to a variable
**Await-result binding — RESOLVED (verified 2026-06-19).** The prior live
gap (binding an `await` / async-call result to a variable left the target
**unbound** — `v = await f(4)` raising a spurious `UnboundLocalError`) no
longer reproduces on the current binary. All forms now bind correctly and
verify: inline `assert (await inc(4)) == 5`, assignment `v = await inc(4)`,
reassignment `v = await inc(v)`, and `await` inside an `async def` driven by
`asyncio.run(main())`. Locked in by the `async-await-assign` regression
test. Single-task `await` chains are sound and exact.

**Plan (remaining).**

1. ~~Fix `await`/async-call result binding~~ — **DONE** (see above).
2. **Async generators** — reuse the existing generator **list-with-cursor**
   lowering ([§1](#generators)); `async for` / `async with` desugar to the
   sync `for` / `with` over the collapsed awaitable.
3. **Soundness boundary (documented).** Concurrent tasks
   (`asyncio.gather` / `create_task`) with *shared mutable state* execute as
   **one sequential schedule**, so inter-task interleavings at `await` points
   are **not** explored — a concurrency-bug unsoundness. This is **out of
   scope** (faithful interleaving = a full concurrency model) **unless** the
   tasks share no mutable state (then any schedule is equivalent and the
   sequential model is sound). PLR §8.8.x.

---

## 14. Deferred residuals index (sound; low priority)  {#residuals}

Known sound gaps with no committed plan, kept here so they are not
rediscovered as "new":

- **dict comprehension over a runtime iterable** (`dictcomp-runtime-knownbug`)
  — currently sound nondet; needs find-or-insert + dedup store in the loop
  (the list/set comprehension loop lowering already exists; dict needs the
  keyed-store variant).
- **Comprehension scope isolation** — a comprehension's iteration variable
  can leak to the enclosing namespace (not a soundness issue).
- **Generator-expression inner-iterator variable shadow**
  (`for x in xs for x in range(x)`) — punts to the single-generator path;
  needs proper generator scoping.
- **Typed-numeric `is None` = False fast-path** (P0.F residual) — blocked
  by two patterns (annotated fall-through return widening; inherited-method
  sentinel patterns). *Fix shape:* a return-type pre-pass or per-call-site
  "implicit-None-capable" tracking.
- **`type-inference-for-len`** — symbolic-string for-loops need per-call-site
  specialisation or a bounded default unwind.

---

## 15. Decorator application (PLR §8.7)  {#decorators}

**Status: DONE (2026-06-30, commit `27bb327b26`).** Both decorator false proofs
`dec_not_callable` and `dec_wrong_arity` are closed. Implementation notes (where
it diverged from the spike plan) are in the **OUTCOME** block at the end of this
section.

**PLR semantics.** `@dec def f(x): …` lowers to `def f(x): …; f = dec(f)`,
evaluated at def-time (stacked decorators apply bottom-up: `@d1 @d2 def f` →
`f = d1(d2(f))`). `dec` must be callable (else `TypeError` at def-time); the
result rebinds `f`, and the *returned* callable's signature governs subsequent
calls.

**Spike (confirmed by code read + cbmc).** The frontend ALREADY partially applies
general decorators: `convert_function_def` has a `user_decorators` application
loop (`python_converter_defs.cpp:1932`–~2062) that, for each decorator, resolves
the decorator value and registers a `function_aliases` entry so calls to `f`
dispatch through the wrapper. Two precise gaps:
- **`dec_not_callable`** — at `:1967`, `if(dec_expr.is_nil() || dec_expr.type().id()
  != ID_code) continue;` *silently skips* a non-callable decorator value (e.g. an
  `int`), emitting no TypeError.
- **`dec_wrong_arity`** — the wrapper lookup at `:2054` builds the nested-function
  symbol as `"python::" + inner_name`, but a function nested in `dec` is qualified
  `python::dec::<inner>`; the lookup misses, the alias is not registered, and the
  call bypasses the wrapper (dispatching to the original `f`, whose arity matches)
  — so the wrapper's arity is never enforced.

Both confirmed: `dec_not_callable`/`dec_wrong_arity` verify SUCCESSFUL today; the
cited code sites exist; `function_max_positional`/`function_vararg_index` already
back `validate_call_signature`.

**Phase 1 — def-time callability check (`dec_not_callable`).** At `:1967`, when
`dec_expr` is non-nil and its type is neither `ID_code` nor `python_value`
(Any) — i.e. a *provably non-callable* concrete value (int/float/str/list/…) —
emit `emit_conditional_exception(true_exprt{}, "TypeError")` instead of silently
`continue`-ing. The `FunctionDef` statement flushes pending checks, so the
TypeError fires at the def site (CPython's def-time semantics).
*Soundness gating (no FP):* skip a `nil` decorator (unresolved import/forward-ref
— cannot prove non-callable) and a `python_value`/Any decorator (might be
callable); functions/classes/lambdas are `ID_code` and fall through unflagged;
`@staticmethod`/`@property`/`@icontract`/`@c_intrinsic` are filtered out before
this loop. ~10 lines, one site.

**Phase 2 — wrapper-arity enforcement (`dec_wrong_arity`).** Fix the wrapper
lookup at `:2054` to use the decorator's qualified name (`dec_name + "::" +
inner_name`) with a fallback to the bare name. Once the alias points at the real
wrapper symbol, the EXISTING `validate_call_signature` enforces the wrapper's
arity at the call site (the wrapper is undecorated, so it is in
`function_signature_checkable` with `function_max_positional = 0`) — *no further
code change* for the check itself. *Soundness gating (no FP):* a wrapper with
`*args` has a `function_vararg_index` entry → arity check correctly skipped; a
wrapper whose arity matches the call is unaffected.

**Acceptance criteria.** Gates: `dec-not-callable-knownbug` → CORE FAILED (Phase
1); `dec-wrong-arity-knownbug` → CORE FAILED (Phase 2). No-FP: a parametric
decorator (`@deco(arg)` / `@functools.wraps(fn)`), an Any-typed decorator
(`d: Any; @d`), a `*args` wrapper, `@staticmethod`/`@classmethod`/`@property`,
and the existing `python-decorator-varargs` / `python-decorator-inside-function`
tests all stay SUCCESSFUL. Per phase: suite green, sweep 2719/0-reg, oracle
0-NEW. Estimated ~20 lines + the no-FP regression tests.

**OUTCOME (DONE — what actually shipped).** Two divergences from the spike plan:

1. *Phase 1 emission point.* `emit_conditional_exception` at `:1967` did **not**
   fire for a module-level `@d def f`: a module-level FunctionDef is registered
   in an earlier pass and its `convert_function_def` result (`dec_block`) is
   **not** added to `__main__` (`convert_module_body` special-cases FunctionDef
   and only evaluates defaults), and `pending_checks` are discarded at the def
   site. So the def-time TypeError is emitted at **two** points: (a) module-level
   defs — directly in `convert_module_body`'s FunctionDef branch, with an
   explicit `uncaught exception` assert (the per-statement loop skips FunctionDef
   for that assert); (b) nested defs — into the returned `dec_block` in
   `convert_function_def` (those DO reach their enclosing body via
   `convert_statement`). Gating tightened beyond the plan: only a **bare
   `@Name`** decorator is checked (Call/Attribute factory & library decorator
   forms are skipped — this is what keeps `@icontract.require(...)` from
   false-positiving), and a user-class-instance decorator is callable iff its MRO
   defines `__call__` (`concrete_class_lacks_dunder`).
2. *Phase 2 alias collision.* The qualified wrapper lookup
   (`python::<dec>::<inner>`) was necessary but not sufficient: the oracle witness
   names the decorator parameter `f` — the same as the decorated function — and
   the fn-param binding `function_aliases["python::f"] = original` then clobbered
   the decorated-function→wrapper alias (same key), masking the wrong-arity call.
   Fixed with a guard that skips the global bare-name fn-param binding when it
   equals the decorated function's symbol id (the wrapper-scoped and
   param-qualified bindings still resolve `fn` inside the wrapper body).

Validated: regression/python suite green; sweep 2719 PASS / 0 regressions; oracle
false proofs **3 → 1** (only `gen_send_before_start` remains), 0 new. CORE
lock-in tests: `dec-not-callable-typeerror`, `dec-wrong-arity-typeerror` (uses
the colliding-param witness), `dec-callable-nofp` (identity / `*args` / callable
instance — all SUCCESSFUL).

---

## 16. Representation and architectural candidates (2026-11-30)  {#architecture-candidates}

Problem report items 01 (None as an in-band int), 03 (lists and dicts copied
through returns and attributes) and 07 (a generator body run at creation)
were false proofs although section 0 recorded none. Each came from a
representation choice, not from a missing case. This section lists the open
items left by the fixes so far and three structural patterns behind groups
of point fixes, with the measurements that support them.

User reports 09-23 (hand-over of 2026-12-11, written against `e4d3b7a417`)
and the re-check of 01-08: on 2026-12-14 (HEAD `97a9867fbe7`, CPython
3.12) 134 of the 141 re-check cases of 01-08 give CPython's answer (87 at
43e67a737c5), and of the reproducers of 09-23, 09a, 12a-c, 14b, 18, 19a-c,
21 and 22b do. The others are rows of 16.1 marked "user report".

### 16.1 Open items

| Item | PLR | Current behaviour | Status / plan |
|---|---|---|---|
| None (or a str) stored into a list or dict whose elements are otherwise ints (`xs.append(None)`, `d[k] = None`, `d.setdefault(k)`), directly or through an alias, parameter, field or returned list | 3.1, 3.2 | PARTIAL (2026-11-30): `infer_container_element_classes` joins the slots that may refer to one object (names, parameters, fields, returns; union-find over assignments, calls and returns) and widens a class with stores of two categories outside int/float/bool to `python_value` elements at every member (CORE `container-element-categories-over-aliases`). Not covered: a list made by a call or comprehension (`list(range(3))`, `[i for ...]`) and a store whose category the pass does not see (`xs.append(v)` with `v = None` bound earlier, `xs.append(get())`, a nested list's element `g[0].append(None)`, a field stored from a parameter): these still report the model bound `None in a slot of a numeric type` |
| A tagged value coerced into a typed int, float or bool slot read its payload whatever its runtime type: `xs = [1]; xs.append(get(True))` with `get` returning `None if c else 3` made `xs[1] == 0` verify; also `x = 1; x = get(True)` and a str into a list of floats | 3.2 | **false proofs** (pre-existing, at `43e67a737c5`) | CLOSED (2026-11-30): the element inference gives a module function's call the categories of its returns (so such lists, dicts and names are tagged), and `coerce_to_typed_slot` reports the model bound `value of another type in a slot of a scalar type`, guarded by the runtime tag, where a tagged value still reaches a scalar slot (CORE `tagged-value-into-scalar-slot`, `tagged-value-into-scalar-slot-bound`) |
| A constant-key dict store of a non-constant value (`d["c"] = f()`) left the construction-time placeholder in the tracked dict literal, so `d["c"]` folded to 0 | 4.10.1 | **false proof** (pre-existing) | CLOSED (2026-11-30): such a store drops the tracked literal (CORE `dict-store-call-value-not-folded`) |
| A bare `list` / unannotated / `Any` parameter is `list[python_value]`, so a typed argument is copied in and written back: the returned parameter (`b = ident(a)`), both parameters of `f(a, a)`, and `b` after `a.append(...)` were other objects | 3.1: an argument is the object itself | **false proofs** (problem report item 03, reproducer 1) | CLOSED for module functions and methods called directly (2026-12-01): when the element inference follows every binding of the parameter, every store into its lists and every use that could store into them, and all elements have one category, the parameter gets that element type (`container_narrowed_params`) and the caller's list is passed itself; `list-param-element-type-from-aliases`, `list-alias-through-return-bare-list-fail` (was the KNOWNBUG). Residual rows below |
| **The element inference missed bindings**: a module list mutated from a function without `global` (the free name was taken as a local), a store through a nested function's free variable, a parameter bound by a keyword argument | 4.2.2, 6.3.4 | **false proofs** (the stored str or float was lost) | CLOSED (2026-12-01): scopes with PLR name resolution (locals, global, nonlocal, enclosing functions), nested functions and lambdas walked, keywords and starred arguments, tuple and for targets, conditional and boolean expressions joined; `container-inference-binding-forms` |
| **Write-back after a by-reference copy read the payload whatever the tag**: a float (or str) the callee stored into the temporary list of tagged values became the int 0 in the caller's list | 3.2 | **false proof** (`a[1] == 0`) | CLOSED (2026-12-01): the write-back checks each element's tag below the length (model bound `value of another type in a slot of a scalar type`); `byref-writeback-tagged-element-bound`, `-ok`. The bound is reached when the inference does not know the stored category (here `math.sqrt`) |
| **A tagged bool read through an int or float slot was 0**: `__int_val` of a BOOL was not set | 3.2 (bool is a subtype of int) | **false proof** (`f(True)` with `x: int` saw 0) | CLOSED (2026-12-01): with fixed-width ints a BOOL carries 0 or 1 in `__int_val` too; with unbounded ints `unwrap_value` reads `__bool_val`; `tagged-bool-into-int-slot` |
| **A boxed list passed to a list parameter**: a free-function call passed `__class_ptr` (null for a list), a method call passed `__int_val` as the address | 3.1 | false alarms (capacity bound; garbage reads) | CLOSED (2026-12-01): `boxed_list_argument` (the boxed list itself for `list[python_value]`, else a checked copy written back), also from `unwrap_value` for any pointer target |
| **Lists held by value in fields and through method returns**: `self.l = l` copies (reproducer 2, also with `list[int]`), `return self.l` copies, `x = c.l` copies, `b = K().ident(a)` copies | 3.1 | **false proofs** | CLOSED (2026-12-02, `72c361b30b3`): an alias class of lists held by a field and by a name, parameter or method return (or returned to the caller that passed it) is held by pointer at every slot (`heap_list_fields`, `heap_list_slots`, `heap_list_returns`); lists made at a binding or a call argument are allocated per execution; `list-shared-through-fields`, `list-alias-through-attribute-fail` (was the KNOWNBUG). Residual rows below |
| **`is` on lists compared names**: two different names were always different objects (`c.l is not a` verified) | 6.10.3 | **false proof** | CLOSED (2026-12-02): `container_identity`, shared by `is` and `is not` (two copies of the logic before), compares the pointers of lists reached through pointers and is nondeterministic for a pointer against a list held by value; `list-identity-through-references` |
| **A method call's receiver was evaluated once per use**: `k.get().append(5)` called get() six times, `xs[idx()].append(5)` called idx() as often | 6.3.4 | **false proof** (`k.n != 1`) | CLOSED (2026-12-02, `936d75b8522`): `bind_receiver_once` in the method-call lowering and in the statement-level append/insert emitters (a second implementation of those methods); `list-receiver-evaluated-once` |
| **A subclass without `__init__` constructed with a list**: the inference did not follow `D(a)` to the base's `__init__`, so the stored list was copied | 3.1 | **false proof** | CLOSED (2026-12-02) |
| Special methods returning a shared list (`__getitem__` returning `self.rows`) return a copy: the operator, subscript and builtin lowerings that call them expect a list by value | 3.1 | wrong value when the caller mutates the result | OPEN: return the pointer and dereference it at the dispatch sites |
| A nested function returning a shared list returns a copy (the return-type decision looks the function up as `inner`, the inference names it `outer::inner`) | 3.1 | wrong value (rare) | OPEN; same root as the next row |
| **A method calling a module function had no callee**: methods are converted in sub-pass 1a, before any function signature is registered (1b), so the call found no symbol, returned some int and failed a `no body for callee` property, wherever the function was defined | 4.2.2 | false alarm for every such method (present at 43e67a737c5); no suite test and no harness has the shape | CLOSED (2026-12-02): `callee_signatures_seen` records the signature each body's calls saw; after sub-pass 1c, `reconvert_stale_callers` converts again the definitions whose callees' signatures changed, to a fixed point (at most 4 rounds); `method-calls-module-function` |
| **Calls converted before the callee's definition saw a forward signature**: no parameters, no defaults, no `*args`, an int (or annotated) return; a body's own conversion can also change its return type (`convert_return`) after its callers were converted | 4.2.2 | **false proofs**: a `list[int]` result stored into a slot of tagged values (`c() != [2, 2]`, present at 43e67a737c5), a tagged None result read as an int (`a() == 7`, since 52a93969860); lost defaults (false alarm), `*args` (converter abort) | CLOSED (2026-12-02), same mechanism; `call-before-callee-definition` |
| A function's return type is decided in four places (free functions, methods, forward signatures of the main module, signatures of imported modules), each applying its own subset of the rules | – | the re-conversion above now repairs every call converted against a signature that changed; the four places still differ (methods lack the TypedDict and the `saw_python_value_return` rules, though probes of both gave CPython's answer) | PLANNED: one function computing a function's signature from its AST before any body is converted; the re-conversion then remains as the check that no signature changes during body conversion |
| **The write-back of a list boxed for an untyped parameter read the int payload**: `wrap_argument` copies a list into a box for a parameter holding any value and copies it back after the call through `unwrap_value`, whose default read `__int_val` also for a tagged target: a str the callee appended became 0 | 3.1, 3.2 | **false proof** (`q[1] != "s"`, present at 43e67a737c5) | CLOSED (2026-12-02): `unwrap_value` into a tagged slot is the identity; the write-back checks each element's tag against a typed slot (model bound); `list-boxed-argument-writeback` |
| **The element inference counted a parameter named like a module function as a use of that function**: `def f(k: int = 4)` made the function `k` "used as a value", so all of k's parameters were unknown and their lists copied | 4.2.2 | precision; with the row above a false proof | CLOSED (2026-12-02): module-name loads are counted in the scope walk with PLR name resolution (pattern (c): a scope-unaware walker) |
| **A list stored as an element of another list is a copy**: `rows.append(row); row.append(1)` left `rows[0] == [0]`; `rows[0].append(x)` missed `row`; through a parameter (`keep(G); G.append(5)`, `self.rows.append(row)`) likewise | 3.1 | **false proofs** (present at 43e67a737c5) | CLOSED (2026-12-03) for list holders: the element inference records (holder, element) pairs; an element class whose holders are all lists is held by pointer at every slot with tagged elements (`escaped_heap_slots`), wrap_value boxes it by that pointer, and the holders' elements are tagged; harness programs unchanged; `list-stored-as-element-is-shared` |
| A list stored as a value of a dict (`d["k"] = xs; xs.append(1)`, also `put(d, xs)` and `self.m[k] = xs`) was a copy | 3.1 | **false proofs** (present at 43e67a737c5) | CLOSED (2026-12-04, `0a3bf27d19a`): a dict is a holder of its values in the element inference; a list stored in one is held by pointer at every slot of its class and the dict holds tagged values (`container_pv_dicts`). Costs: 1p1lo_tight 6079749 -> 6190928 variables (two module lists stored into a dict now have tagged elements), mut_false 5065915 -> 5309467; `list-stored-in-dict-is-shared`. Typed elements behind a tagged value are not possible while every boxed list is a list[python_value] |
| `d.setdefault("k", []).append(1)`, `d.get(k).append(x)` and `for v in d.values(): v.append(x)` changed a copy of the stored list | 3.1 | **false proofs** (present at 43e67a737c5) | CLOSED (2026-12-05, `ea5d2f11858`): a dict on which get, setdefault, values, items, pop or popitem is called and that may hold lists or dicts holds tagged values (references); `dict-value-from-method-is-shared` |
| **Tuples and dicts compared as structs** (a list inside compared beyond its length; dicts of different value types did not compare): `(a, 1) == ([1], 1)` and `{"k": a} == {"k": [1]}` false for a shrunk a | 6.10.1 | **false proofs** (present at 43e67a737c5) | CLOSED (2026-12-05, `f254f853078`): `container_slot_equal` is recursive (lists to their length, tuples by component, dicts by matching keys, a tagged value against a list or tuple through its list slot) and `==`/`!=` of tuples and dicts use it; `container-equality-is-elementwise` |
| `tuple(xs)` of a non-constant list was some value; `.index`/`.count` of a tagged list or tuple were not dispatched; a tagged value against a tuple display was open when the lengths differ | 4.6.5, 6.10.1 | false alarms (present at 43e67a737c5) | CLOSED (2026-12-05, `aaa5ee62f69`); `tuple-of-any-list`. `enumerate`/`zip` of tagged sequences closed by `f254f853078` |
| `b in [a, [7]]` (a list among lists) was reported as a model limitation, and a list against a list of tagged values stopped the conversion (an invariant failure) | 6.10.2 | false alarm and a crash (present at 43e67a737c5) | CLOSED (2026-12-05, `5c309542891`); `list-membership-among-lists` |
| **Numbers of different types inside containers compared by a cast**: `1 not in [1.5, 2.5]` refuted (the float truncated), `(1, 2) != (1.5, 2)` refuted once tuples compared element-wise (`f254f853078`), `xs.index(2.0)` of ints a model bound and `xs.index("a")` raised nothing | 6.10.1 | **false proofs** (present at 43e67a737c5, the tuple one since `f254f853078`) | CLOSED (2026-12-05, `91ba1c29b24`): `container_slot_equal` compares numbers exactly and a str with a number as unequal; membership and index/count/remove compare instead of converting; `numbers-in-containers-compare-by-value` |
| `d.get(1.0)` of a dict with int keys converts the key to the key type (a model bound; `d.get(1.5)` too) | 6.10.1 | model bound (sound) | OPEN: the same compare-instead-of-convert rule for dict keys (a float key equal to an int finds it; another does not) |
| **A function returning a module list returned a copy** (`f().append(1)` missed the module's list) | 3.1 | **false proof** (present at 43e67a737c5) | CLOSED (2026-12-05, `8b5499ae455`): a list class with a module name and a return is held by pointer; `module-list-returned-is-shared` |
| A special method returning an element of a list field (`__getitem__` returning `self.rows[i]`) returns a copy (`t[0].append(5)` misses `t.rows[0]`) | 3.1 | **false proof** (present at 43e67a737c5) | 2026-12-10: no longer a false proof: the field is a tagged value (lists in a list are references) and both `t[0].append(5)` and an ordinary method's `t.at(0).append(5)` verify with `--python-type-analysis`; without it the append on the returned tagged list reports "container capacity exceeded" (the tagged subscript of the tagged field loses the list's length): OPEN, imprecise |
| **Lists and dicts held by a list were copies**: `for r in grid: r.append(7)`, a method or function returning `rows[i]`, `for rec in recs: rec["a"] = 1` | 3.1 | **false proofs** (present at 43e67a737c5) | CLOSED (2026-12-05, `e0cb4723da8`): a list whose elements may be lists or dicts holds references (tagged values); a tagged list or dict returned into a list or dict slot is returned as such; dict comprehensions are converted as loops; no harness program changed; `elements-of-lists-are-references` |
| **A list display held by a tuple was a copy** when the tuple was unpacked or iterated: `t = ([0], 1); x, y = t; x.append(1)`, `for a, b in [([0], 1)]: a.append(1)` | 3.1 | **false proofs** (present at 43e67a737c5) | CLOSED (2026-12-06, `2e9fa7b1fa3`): every list or dict component of a tuple display is boxed; the paths that read components by static type were made to take tagged ones first (hashing `b2e7c1c1c38`, nested unpacking `9737b86e2e0`, bytes(), tuple membership); no harness program changed; `tuple-components-are-references` |
| **Hashability read the static type**: hash(), set elements and dict keys of a tagged list, dict or set (or a tuple holding one, or an instance of a class defining `__eq__` without `__hash__`) raised nothing | 3.2, 3.3.1 | **false proofs** (the tagged-list case appeared between 81e658b1f80 and bafe43c8a97, with tagged results of unannotated functions; the set() and instance cases present at 43e67a737c5) | CLOSED (2026-12-06, `b2e7c1c1c38`, `a03896bedb6`): `unhashable_condition` at the hashability sites; a boxed tuple records its unhashability in `__bool_val` when made (reading the elements through the box doubled a harness's solver time); `unhashable-tagged-values`, `unhashable-elements-and-instances` |
| **Nested target lists** read components by static type: `(x[i], i), j = (5, 1), 7` left x unchanged | 7.2 | **false proof** (present at 43e67a737c5) | CLOSED (2026-12-06, `9737b86e2e0`): converted as `t0, t1 = v; <nested> = t0` with fresh names (the for statement's desugaring); `nested-target-lists` |
| **Returned tuples of two shapes** were one kind of return: the other shape became some value (`f(0)[1] != [2]` verified) | 3.2 | **false proof** (present at 43e67a737c5) | CLOSED (2026-12-06, `c36b0841270`): the result is a tagged value; `return-tuples-of-two-shapes` |
| **A tagged value into a str slot** read its `__str` payload: an int key of a `dict[str, int]` was stored as `""`, and `d.get(f())` found `d[""]` | 3.2 | **false proofs** (present at 43e67a737c5) | CLOSED (2026-12-06, `bcb14e38d18`): the tag-guarded model bound, as for numeric slots (fail-closed); `tagged-value-into-str-slot-bound` |
| **Membership took a key of another type as unequal**: `1.0 in {1: "x"}` and `f() in d` (f returning "a", tagged, among str keys) were false | 6.10.1 | **false proofs** (present at 43e67a737c5) | CLOSED (2026-12-07, `1d411d06890`): such a key is compared by `container_slot_equal`; a typed scalar against a tagged value by tag and payload (`typed_scalar_equal_tagged`, `6fdc89e5d5f`); `dict-membership-compares-key` |
| **Defaults of constructors and methods**: `A(1)` with `def __init__(self, a, b=2)` bound b to 0; two classes' methods of one name shared their defaults; a keyword-only parameter shifted a method's positional defaults; a function's keyword-only defaults were misplaced with `**kwargs` | 8.7 | **false proofs** (the first two, present at 43e67a737c5) | CLOSED (2026-12-08, `c8ace167ff4`): keyed by "Class::method", aligned to the positional parameters, used by constructors; found by the type analysis cross-check; `constructor-and-method-defaults` |
| A method with `*args` and a keyword-only default: `C().m(1)` with `def m(self, a, *args, c=3, **kw)` does not get c's default (some value) | 8.7 | imprecision (no false proof found) | OPEN: the method call path that packs `*args` fills defaults by position only |
| The function and method default writers are two copies (defs.cpp): the positional alignment was fixed in one only, and mutable defaults are frozen differently (`mutable_default_objects` for functions, `__mdef_` symbols for methods) | 8.7 | architecture | OPEN: one writer for both, keyed by the qualified function |
| **A typed argument of another type than its annotated parameter** raised nothing (`Foo().bar("oops")`, `def bar(self, n: int)`); a tagged one raised TypeError at the binding | 3.2 | **false proof** (present at 43e67a737c5) | CLOSED (2026-12-08, `54d39d86ca4`); `typed-argument-into-annotated-parameter`. The TypeError at the binding is the model's approximation (CPython raises where the str is used as an int, or not at all: `def f(n: int): return n`): an annotated parameter is typed by its annotation. With the type analysis, a parameter can be typed by the arguments that reach it instead (stage 3) |
| Iterating a typed int under a handler for TypeError reported the property `object is not iterable` (the tagged case raised the catchable TypeError) | 8.3, 8.4 | imprecision | CLOSED (2026-12-08, `a3fb8995844`); `iterate-typed-scalar-typeerror` |
| **match literal and singleton patterns**: the subject cast to the literal's type and compared bitwise (`"x"` matched `case 1`; a tagged True did not match `case 1`), `case None:` matched anything, and the comparisons' statements were dropped when a case body was converted | 8.6.4.2 | **false proofs** (present at 43e67a737c5) | CLOSED (2026-12-08, `6dc0439dd1f`): found by the fuzz oracle; `match-literal-and-singleton-patterns` |
| **Two local classes of one name** in different functions were one class: the later definition replaced the earlier (`a()` used b's Pt) | 4.2, 9 | **false proof** (present at 43e67a737c5; found by the fuzz oracle) | CLOSED (2026-12-08, the commit "local classes of one name are distinct classes"): when a module is parsed, each local class whose name is defined more than once is renamed with every use that resolves to it (`qualify_local_classes`, python_language.cpp, a scope-aware rename; closures included, nested scopes binding the name excluded); `local-classes-of-one-name`. The converter still names classes by their bare name: a class redefined in one scope (`class Pt` twice in a function or the module) and two nested classes of one name in different classes (`A.Inner`, `B.Inner`) still collide (OPEN); `__name__` of a class is not modelled, so the renaming is not observable yet, but a model of it must use the source name |
| Class attributes of a local class: `def c(): class Pt: n = 3; return Pt.n` gives some value | 9 | imprecision (fail-closed) | OPEN |
| A class or function redefined in one scope: `class Pt` (get returns 1), `p = Pt()`, `class Pt` again (get returns 2): `p.get() == 1` fails and its negation verifies; the same for `def f` twice (`x = f(3)` before the second); `class Pt(Pt)` made the program vacuous | 7.1, 9 | **false proof** (probe r1, 2026-12-08; present at 43e67a737c5) | CLOSED 2026-12-10 for straight-line definitions: qualify_redefinitions (python_language.cpp) renames every undecorated definition of a name in one scope's body but the last (`N__def1`, ...) with the uses its position decides, the next definition's bases, defaults and annotations included; a read the position does not decide (a function or lambda body, or another binding of the name) is not encoded (`redefinition-in-one-scope`, `-late`). OPEN: definitions in a compound statement (`if c: def f` / `else: def f`, the last kept as before), decorated redefinitions (overload stubs, property setters: kept, which is right for them), late-bound reads (fail closed; exact would need a definition to be a value the name holds, the architectural fix); a function as a default value (`def f(g=f)`: CBMC's 'assignment to symbol not handled', present at 43e67a737c5); a local class's attribute read (`P.v` of a class in a function: imprecise) |
| Two nested classes of one name in different classes (`A.Inner`, `B.Inner`) | 9 | imprecision (fail-closed: `A.Inner().get()` gives some value) | OPEN: nested classes are not modelled as class attributes |
| **A module's global rebound from another module** was not seen by the module's functions: `import m2; m2.COUNT = 4; assert m2.scale(1) == 3` verified (the store was dropped, and `m2.COUNT` folded the initial value) | 4.2.2, 7.11 | **false proof** (present at 43e67a737c5) | CLOSED (2026-12-08): the store assigns the module's global, a read through the module does not fold a global stored that way, a store the model cannot hold fails as not encoded; `module-attribute-store` |
| **The module namespace is flattened**: every imported module's globals and functions are the symbols `python::<name>`, so a main-module global (or another module's) of the same name is the same variable: `import m2; COUNT = 9; m2.scale(1)` used 9 (CPython: 3) | 4.2.2, 7.11 | **false proof** (present at 43e67a737c5) | PARTLY CLOSED (2026-12-09, `module-globals-of-one-name`): a user module's *variable* that another module of the program also assigns is renamed in its module when the program is parsed (`qualify_module_variables`); `m.X`, `from m import X` (rewritten to bind the importer's name from the renamed one, PLR 7.11) and star imports read it. Functions and classes too (2026-12-09, `module-definitions-of-one-name`): renamed in their module; `m.f` and a top-level `from m import f [as g]` rename the importer's uses (the converter does not follow a function bound to another name, `f = g; f()` gives some value: OPEN). 2026-12-09: a from-import inside a function renames the uses in that function (`module-from-import-in-function`); a star or from import of a renamed function or class into a scope that binds the name otherwise is not encoded unless only later top-level statements bind it and none in between uses it (`module-star-import-ambiguous`, `module-star-import-order`); a main-module name shared with a library model is renamed in the main module, the models keeping theirs for the converter's intrinsics (`library-name-collision`; probe: a user `def floor` replaced math.floor, and a user `def dumps` json.dumps, false proofs). OPEN: names bound by imports, `import a.b` chains (`pkg.util.COUNT` fails closed), the library's models among themselves (one namespace, as their authors assume), models the converter loads without an import, a module imported relatively (fails closed). The architectural fix is the qualified name per definition in the converter (16.2) |
| The unannotated-parameter inference and the Name agree-rule read the module through hand-written partial walkers: a call site in a display, a comprehension, an f-string, a lambda, a keyword argument or a starred display, and a binding by tuple unpacking, a chained or annotated assignment or a walrus, were not seen, so a parameter was typed from the sites that were (`f("s"); xs = [f(10)]` made 10 some str), and a function's parameter was the module variable of its name | 4.2.2 (scopes), 6.3.4 | **false proofs** (also at 43e67a737c5) | CLOSED 2026-12-18 for this inference: every node, with its scope (module, function, lambda, class body, comprehension; global and nonlocal declarations), in python_converter_module.cpp (`call-site-parameter-types-whole-module`). OPEN: the converter has about 80 other hand-written `std::function` walkers (container inference 16, module 17, defs 12, python_converter.cpp 11, ...), each a possible partial view (16.2 note (i)) |
| The local-class renaming renamed every str equal to the class's name (`return "Pt"` returned "Pt__in_a") | — | **false proof** introduced by `553f1cc5763` | CLOSED (2026-12-09, `89fab8108fa`): only strs in annotations are renamed; `local-classes-names-in-strings` |
| A function of a package's submodule (`from pkg.util import twice`) gives some value without the type analysis (`twice("ab") == "abab"` fails; it verifies with it) | 7.11 | imprecision | OPEN |
| Bytes literals reach the converter as their repr (`b'x'` is the JSON string "b'x'"), so a str literal `"b'x'"` is converted as bytes | 2.4.1 | **wrong value** (not probed for a false proof) | OPEN: the AST server and the inline parse script should serialise bytes distinctly (as complex numbers are); the type analysis gives such a literal the kinds str and bytes |
| Arithmetic on tagged operands computed numeric views only: `v[0] + v[4]` of two tagged strs, a tagged str + int (no TypeError), None + 1 of two tagged values, a tagged list + list or * int, and the concatenation of two lists held in a list (`rows[0] + rows[1]`, reachable since lists in a list are references) were false proofs (present at 43e67a737c5 but the last); a typed str or list + a tagged operand was a definite TypeError (false alarm) | PLR 6.7 | soundness | CLOSED 2026-12-09: tagged_arithmetic dispatches over str and list views too (string_concat, list concatenation and repetition), raises TypeError for any other combination and fails closed (python-not-encoded) for tuples, complex numbers, instances and `str % x` of a tagged str (`tagged-sequence-arithmetic`). OPEN: tagged tuples and instances (their `__add__`), `str * n` of a non-constant n (a nondet str, imprecise), an augmented assignment of a name bound to a list element (`x = v[0]; x += v[0]` havocs v: imprecise) |
| The value of a built-in mutator's call (`r = xs.append(5)`, `d.update(...)`, `s.add(1)`) was the lowering's (a nondet int, 0, the receiver; append and insert had no expression form, the receiver became any list): `xs.append(5) is not None` and `d.update(c=4) is not None` held. dict.update with keyword arguments, or of a dict that is not a literal, and the set's in-place operators (update, intersection_update, difference_update, symmetric_difference_update) were no-ops | Library "Built-in Types" | **false proofs** (all but the append and insert results present at 43e67a737c5) | CLOSED 2026-12-16: builtin_method_returns_none (one table of the mutators of list, dict, set) and builtin_method_result (python_converter_method_dispatch.cpp) behind try_list_method, try_dict_method and try_set_method: the call's value is None, and a lowering that declines makes the receiver any value of its type; append and insert share lower_list_append_insert between the statement and the expression form; the set's in-place operators store the operator's result; dict.update takes keyword entries (`builtin-mutator-results`, `builtin-mutator-unmodelled-effect-fail`). Battery /tmp/x48/mu (60 calls of every public method of list, dict, set, bytearray): 26 false proofs, 1 after (`bytearray(b"abc").upper()` gives some value) |
| A set of elements that are not small ints is held in a list; the queries that decide on its kind read side facts (`#python_set_semantic`, set_semantic_symbols, container_kinds), which a read out of a dict does not carry: `v = d["k"]` of `d = {"k": {"a", "b"}}` is a list to hasattr and to method calls (`v.append("c")` raises nothing, `not hasattr(v, "add")` holds) | 3.2, Library "Built-in Types" | **false proofs** (present at 43e67a737c5) | OPEN (representation, with frozenset): the kind in the value (a SET-kind list type, or the set's own representation for any element type) instead of side facts. 2026-12-16: hasattr of a local or literal such set asks the kind (`attribute-presence-sets-held-in-lists`; `not hasattr({"a", "b"}, "add")` held, a false proof at 43e67a737c5) |
| A set update with elements the bitmap does not represent (`{1, 2}.update({"b": 2})`): the result is any bitmap set, which `== {1, 2, "b"}` (a set held in a list) never equals | 3.2, Library "Built-in Types" | **false proof** | OPEN (representation, with the list-held sets row) |
| str.join of a tagged value under native SMT strings gives some string (the refined backend joins a tagged list or tuple of strs; both raise TypeError for a non-str element or a value that is not iterable) | Library str.join | imprecise | OPEN: the native join_list over unwrapped handles |
| A method call on a typed instance was its static class's method: only a direct subclass's override of an explicit call `a.m()` was dispatched by class tag (a grandchild's override, or an override inherited from an intermediate class, called the base's); the special methods (`len`, `a[i]`, `==`, `<`, `in`, `bool`, `a()`) of an instance of a subclass through a base-typed parameter called the base's; an unbound `A.m(b)` was dispatched to the subclass's; `super().m()` found only the next class's own method (any value when that class inherits it) | 3.3.10, 3.3.2.1 | **false proofs** (present at 43e67a737c5) | CLOSED 2026-12-16: dispatch_overridden_methods (python_converter_virtual.cpp), a pass over every converted body once the slot types are final: for every instance method C::m that a subclass of C (along class_mro, transitively) resolves to another class's method, a dispatcher `C::m$virtual` switches on the class tag; every call of C::m is a call of the dispatcher, but super(), an unbound call, an icontract wrapper's call of the inherited method and dispatch_method_by_tag's branches (marked `#python_nonvirtual`). method_owner_groups is the resolution shared with dispatch_method_by_tag. super() takes the first class after the current one along the MRO that defines the method (`method-of-instance-class`). Battery /tmp/x49/vd, calls through a base-typed parameter: 41 false proofs of 64, 0 after; harness programs unchanged |
| An override whose defaults differ from the overridden method's (`def m(self, x=1)` and `def m(self, x=2)`), takes fewer parameters, or returns a type the method's result slot does not hold (an int method, a str or float override) is not encoded when called through the dispatcher (python-not-encoded at the method's definition): the call site has filled in the base's defaults and typed the result as the base's. An explicit call whose overrides are converted before it joins the results as tagged values instead | 3.3.10, 8.7 | fail-closed | OPEN: the call sites pass which arguments were given (the dispatcher then binds the override's defaults), and the method's result slot is joined over its overrides before the call sites are converted (16.2 (a)) |
| A special method that a typed instance's class inherits is not found (the lookup is of the static class's own method): `bool(e)`, `not e`, `3 in e`, `e < e`, `e > e`, `e == e` of `class E(B)` where B defines them give the default (truthy, identity, ...); the rich comparisons had no reflection (a proper subclass's reflected method first; the reflected method of the same type), no `!=` by `__eq__`, no NotImplemented, and were gated to class structs by value | 3.3.10, 3.3.1 | **false proofs** (present at 43e67a737c5; battery /tmp/x49/vd, local and self forms: 20 each) | CLOSED 2026-12-16: the rich comparisons go through the binary operators' protocol (special_method_protocol, with instance_rich_comparison's rules: reflection for any proper subclass and for the same type, `!=` by `__eq__` negated, identity for `==`/`!=` when neither answers, TypeError for the orderings); `__bool__`/`__len__` and the keyed special methods (`__contains__`, `__getitem__`, `__setitem__`: keyed_dunder_candidates) along the MRO; `in` reads its method's result by its truth (`rich-comparison-special-methods`). Battery /tmp/x49/vd: 0 false proofs in the three forms |
| `str(a)` of an instance of a subclass through a base-typed parameter gives some string | Library str() | imprecise | OPEN |
| The binary operators of instances: the typed path called the left class's own `__op__` (no MRO), then the right's own `__rop__`, never checked NotImplemented (an int sentinel value, -2^62+1, that a real int could equal), ignored the subclass priority of the reflected method, and a pointer-held instance missed both; tagged instance operands were not encoded; `x op= y` of an instance fell to the scalar lowering (`a += b` gave `*a + nondet`); a tagged value plus a typed tuple crashed (simplify_node postcondition) | 3.3.8, 7.2.1, 3.2 | **false proofs**, crashes (present at 43e67a737c5) | CLOSED 2026-12-16: instance_binary_operation: per pair of the operands' runtime kinds (built-in; a class with the operator's special methods, by class tag; the other classes together), CPython's order (the reflected method of a proper subclass that overrides it first, `x.__op__(y)`, `y.__rop__(x)` for different types), the first result that is not NotImplemented, else TypeError; a pair of built-in types is the built-in lowering; an instance result by value is a new heap object. NotImplemented is its own tag (NOT_IMPLEMENTED). `x op= y`: `x.__iop__(y)` when the class defines it, else `x = x op y` for an instance target or an immutable one with an instance value; `lst += obj` tries obj's reflected method, then extends (TypeError for a non-iterable). A tagged tuple is concatenated and repeated (the box's list, tagged TUPLE). `binary-operator-special-methods`. Battery /tmp/x49/bo (316 cases): typed 20 false proofs and 3 crashes, 0 after; tagged 4 false proofs and 75 not encoded, 0 and 0; `+=` typed 30, 0 |
| `x op= y` of a tagged target and a tagged value, when a class has the operator's special methods: not encoded (the target may be a list, which `+=` extends in place) | 7.2.1 | fail-closed (battery /tmp/x49/bo: 79 of 79) | CLOSED 2026-12-24 (aug_assign_by_kind: the in-place protocol for a tagged target; battery 74 of 79 precise, 5 not encoded). OPEN: a tagged target that is a list, set or dict at run time is reported as not encoded (the change in place) |
| `n = 3; n += V(1)` later in a program where `n`'s slot is an int: the result (an instance) does not fit the slot (python-model-bound) | 7.2.1, 16.2 (a) | fail-closed | OPEN: the slot pre-pass counts an augmented assignment whose value may be an instance as a rebinding of another kind |
| A name rebound to a value of another type becomes a versioned symbol (`a__v1`); the name-to-name alias assignment `r = a` read the first symbol | 4.2.2 | **false proof** (present at 43e67a737c5) | CLOSED 2026-12-16: the alias shortcuts are skipped for a versioned name (the general path reads the current version). OPEN (16.2 (a)): the versioned symbols themselves (a slot typed by its first binding) |
| `return C(args)` constructed into one static temporary per function; a tagged result held its address, so every call returned the same object (`u = f(1); w = f(2)` made `u.x == 2`) | 6.3.4 | **false proof** (present at 43e67a737c5) | CLOSED 2026-12-16: a heap object through a pointer local to the call (`returned-instance-is-new-object`). CLOSED 2026-12-17 (the locals-per-call row below): `x = C(args)` keeps a pointer per site in the function's scope, now declared per call; with `Node.__init__` constructing `Node(n - 1)`, `r = Node(2); assert r.child.n == 0` verified (a false proof at 43e67a737c5) |
| An attribute of a runtime-typed instance was the field of the first class that has one (a field of another type: a wrong value) | 6.3.1 | **false proof** (present at 43e67a737c5) | CLOSED 2026-12-16: the field of the instance's class, by its class tag read once; fields of one type are one lvalue (an if-chain; a pointer field read once), of several types joined as tagged values (`returned-instance-is-new-object`) |
| Solver time depends on more than the GOTO program: with identical GOTO programs and symbol tables, mut_false took 96 s at one build and 139 s at the next, def 34 s and 61 s (string refinement's formulas 1.65M and 2.66M clauses). 2026-12-17: with the per-call declarations def takes 313 to 324 s (MiniSAT and CaDiCaL alike), all in the last solve of its assertion `t == ((int(h, 16) >> 44) & 3)` (310 s; the assertion alone: 45 s, at the previous build 25 s); prepending one to three statements `zz = 1` to the program gives 35 to 42 s with the declarations and 32 to 55 s without; declaring half of the temporaries (either half) gives 35 to 41 s. The instance is chaotic rather than harder. Tried: the refined parse as arithmetic over char_at (the digits folded in 128 bits, the parse axioms not used): def did not finish in 900 s (350 s with the axioms in the same run): not pursued | — | measurement | OPEN: likely the numbering of irep strings (the order of sets and maps keyed by them in symex and string refinement); time each change against several builds, and consider an order by content in string refinement |
| A function's variables exist per call (PLR 4.2.2), but only the user locals of free functions without nested scopes were declared: a method's locals and every front-end temporary (a constructor's object pointer, a dispatcher's receiver, ...) were one variable for all calls, so a recursive call overwrote its caller's (`A().f(2) == 0` with `x = n; self.f(n - 1); return x` verified; a recursive constructor's child was the innermost object); a method's locals had no is-bound flag (`self.g(False)` reading a local assigned only under `if c:` raised nothing); UnboundLocalError was a property, not catchable | 4.2.2 | **false proofs** (present at 43e67a737c5) | CLOSED 2026-12-17: declare_function_locals (python_converter_virtual.cpp), a pass over every converted body: every symbol of a function's scope that is not a parameter or static, is used in that body only and whose address is not taken is declared at the body's entry (generators excluded); analyse_function_locals and initialise_bound_flags serve functions and methods; UnboundLocalError is raised (`locals-per-call`). OPEN: a temporary whose address is taken (a struct read through its address) is still one variable for every call; a generator's and a function with nested scopes' user locals are not declared |
| Function and method bodies are converted by two code paths (convert_function_def; the method loop of convert_class_def, about 1000 lines), each with its own pre-scans, locals analysis, declarations, defaults and contract handling: the method path lacked the locals analysis and the is-bound flags (above), and its comments record earlier gaps (the empty-dict pre-scan) | 16.2 (e) | the source of a group of method-only false proofs | OPEN (architecture): one function-body conversion that both call, the method path supplying only the receiver binding and the class context |
| A statement converted inside another statement's conversion (setattr's desugared store, an inlined `super().__init__` body, a tuple target's store) cleared the enclosing statement's pending statements (convert_statement_body clears them on entry): a call evaluated before it in the same statement was dropped (`(g(), setattr(a, "y", 2))`, `(g(), super().__init__())` ran no g); a desugared store's own checks were left pending and emitted before the whole enclosing statement (a model-bound check of `__unpack_fld_1` before the right side was evaluated); the RHS statements of a tuple assignment with subscript targets were emitted after the snapshot that reads them | 8.x, 7.2.1 | **false proofs** (super: present at 43e67a737c5; setattr: since 80ca6ede992), spurious failures | CLOSED 2026-12-17: convert_statement keeps the enclosing pending statements and returns its own checks in its code; the tuple assignment emits the right side's statements before its snapshot and converts each subscript or attribute target's store as a statement (`nested-statement-checks-and-stores`). OPEN: the chained and split assignments (`a, b = x, y` split per target) still call convert_assign directly |
| A tagged value stored by subscript into a typed list slot (`xs[0] = vs[0]` with `vs = [7, "a"]`) was a raw cast of the tagged struct's bits | 16.2 (d) | spurious (any value) | CLOSED 2026-12-17: coerce_to_typed_slot (by the tag; another type is a model bound) |
| The pre-passes that find attributes stored outside a class recorded only Assign and AnnAssign targets that are themselves attributes: tuple and list targets (`a.y, a.z = 5, 6`), for and with targets, AugAssign and setattr calls added no field, so the store was lost | 7.2.1, 8.3 | spurious failures (present at 43e67a737c5) | CLOSED 2026-12-17: attribute_stores_of lists the store forms once (tuple, list and starred nesting; AnnAssign; AugAssign; for; with; setattr anywhere in the statement's expressions) for the module-level and the class-typed-parameter scans (`attribute-store-forms`). OPEN: collect_presence_tracked_attrs and collect_assigned_attr_names keep their own walkers |
| Operands are evaluated left to right (PLR 6.16): a call is lowered into a temporary before the statement while a plain read stays in the expression, so an operand read left of a call that changes it is read after the call: with `f` appending to `xs`, `len(xs) + f()`, `len(xs) < f()`, `g(len(xs), f())`, `(len(xs), f())`, `[len(xs), f()]` and `len(xs) == 2 and f()` all see the appended list | 6.16, 6.11 | **false proofs** (present at 43e67a737c5) | CLOSED 2026-12-17: keep_earlier_operands (python_converter_eval_order.cpp): after an operand's conversion emitted statements, each earlier operand they may change (it reads a symbol they assign or whose address they pass, a global or the heap while they call or store through a pointer, or it has an effect of its own) is read into a temporary before them; used by binary operators, comparisons (and chains), `and`/`or`, user-function call arguments, tuple and list displays (`operands-left-to-right`). OPEN: method-call and builtin-call arguments, keyword arguments, subscripts (`a[i] + f()` is covered, `a[f()]`'s base is not), dict and set displays, f-strings |
| A method call on a tagged receiver dispatches by the method's name only: when any class (the user's, or a library model such as collections.deque) defines `append`, `rows[0].append(3)` on a tagged list calls that class's method, and the list is unchanged: a false proof (`import collections; rows = [[1], [2]]; rows[0].append(3)`; present since lists in a list are references, and at 43e67a737c5 for `for r in rows: r.append(3)`). Without such a class, the list method unwraps the receiver as a list whatever its tag | PLR 3.3, 6.3.1 | soundness | CLOSED 2026-12-09 for the container methods: a container method's name that a class defines too is split on the tag (try_method_call, and append and insert at the statement in convert_expr_stmt): an instance calls its class's method, any other value the container's (`tagged-receiver-method-by-tag`). 2026-12-10: a reading method (get, keys, values, items, copy) whose two results differ in type other than scalar against tagged takes the instance's result and fails closed for a value that is not an instance (`tagged-receiver-method-missing-reading`; `v[0].get("a")` of a tagged dict, with a class whose get returns an instance, was a false proof); a container method of a tagged receiver whose runtime type lacks it raises AttributeError (`tagged-receiver-method-missing`; `"s".append(1)` of a tagged str raised nothing: a false proof). 2026-12-12: a str method of a tagged value is the str's for a STR tag and raises AttributeError for any other (`v[0].upper()` of a tagged list raised nothing: a false proof; part of the tag split when a class defines the name; `tagged-str-methods`, and the KNOWNBUG `vartuple-slice-strmethod` is CORE now). OPEN: `split` of a tagged str (any list). CLOSED 2026-12-16, the full dispatch: dispatch_method_by_tag (python_converter_method_dispatch.cpp) replaces the five partial dispatchers (try_method_call's split, unwrap_any_container_receiver, dispatch_any_container_method_by_tag, the str-tag branch, the boxed-dict reads) and the statement form's split of append and insert: each runtime type that has the method (dir() of the type) gets a typed view of the receiver and the typed receivers' call; an instance is dispatched by the class that defines the method along its MRO (an inherited method of a tagged instance gave some value; a None receiver of a user method raised nothing, a false proof at 43e67a737c5); a type without the method raises AttributeError, a class the model does not know may raise it (opt-in) and gives any value; the branches' results are joined as one type or as tagged values (`tagged-method-by-runtime-type`). Battery /tmp/x48/md (336 calls of 21 methods on 8 tagged receivers): 41 false proofs, 0 after; typed receivers 89, 44 after (22 for each of the two class preludes: 21 methods of an int read out of a list of ints, which the model takes for a possible opaque object, and `{1, 2}.update({"b": 2})`) |
| The test `class-to-list-annotation-coercion` expected VERIFICATION SUCCESSFUL where CPython raises TypeError (`len()` of a Resp instance returned through a `-> List[...]` annotation: annotations do not convert, PLR 8.7, 8.11); coerce_to_typed_slot converted an instance into a list slot through its `__iter__`, a convenience for library stubs | 3.2, 8.7, 8.11 | PLR deviation | CLOSED 2026-12-11 (decided with the user): the conversion is removed, and an annotated function returning an instance, or a container or scalar of another kind than the annotation's (a container or an instance on either side; return_kinds_differ), returns a tagged value, the definition converted again (also `return Cls(...)`); the test expects the uncaught TypeError at line 28; `return-annotation-does-not-convert`. A stub should return the type the library returns. OPEN: an annotated variable or parameter holding an instance of another kind still takes the annotation's representation (safe_typecast: any value) |
| isinstance had two name-to-type tables (one for a class, one for a tuple of classes) and fell back to False for a name it did not know: a tagged value against `(set, dict)`, `(tuple, list)`, complex, object, frozenset; `isinstance(True, int)`; typed values against object; `b"x"` as a list; an abstract base class (`Sequence`, `Mapping`, `numbers.Real`) against a tagged value | 6.10.2, library "Built-in Functions", collections.abc, numbers | **false proofs**: 65 of 588 class/value combinations of a battery (`/tmp/x43/iv`) proved the negated answer at HEAD, all also at 43e67a737c5 for the cases checked | CLOSED 2026-12-13: `isinstance_of` (python_converter_call_builtins.cpp) decides one class for a typed or tagged value (by its tag; a class instance by its `__class_tag`) from one table of built-in classes, ABCs and typing aliases (bool is an int, every value an object, Counter derives from dict); a tuple or `A \| B` is the disjunction; an unknown name is a nondet bool. ABCs: names imported from typing / collections.abc / numbers (`abc_imports`), model classes of those names (`model_class_names`), the ABC hierarchy (Sequence is Iterable), subclass hooks by the class's methods (`__iter__`), and nondet when the program calls `.register` (`program_registers_abcs`). 9 of 588 remain, all from the two representation items below (`isinstance-builtin-classes-and-abcs`) |
| A frozenset is an int in the model (`frozenset({1})` has type int64) | 3.2, library "Set Types" | **false proofs**: `isinstance(frozenset({1}), int)`; `f.add(2)` verifies (AttributeError in CPython); `1 in f`, `len(f)` fail (fail-closed) | OPEN: represent it as a set with a frozen flag (or tag), so that isinstance tells set from frozenset and the mutating methods raise AttributeError |
| bytes held by a tagged value are a list (LIST tag, the elements ints) | 3.2, library "Binary Sequence Types" | **false proofs**: `v = [b"ab", 1]; v[0] == [97, 98]` is proven; `isinstance(v[0], list)`; `v[0].decode()` fails (fail-closed) | OPEN: a BYTES tag (bytes and bytearray share the representation: isinstance against one of them is a nondet bool for typed values too) |
| A call `mod.f(...)` bound its arguments itself (positional, keywords by name, positional defaults), apart from the binding of a call `f(...)`: keyword-only defaults were missing (nondet), and a set passed to an unannotated parameter the body subscripts arrived as a list (`warning: ignoring typecast`) | 6.3.4, 8.7 | imprecision (spurious failures: `random.choices(p, k=3)` raised its own TypeErrors) and a lost TypeError (`random.sample({1, 2}, 1)`) | CLOSED 2026-12-13: try_method_call converts `mod.f(...)` through convert_user_call (`module_attribute_call` skips the import-scoping NameError, f being named through its module) (`module-call-keyword-only-defaults`). 2026-12-17: a callee named through its module (or a method through its receiver) is looked up at module scope only, so this case goes through convert_user_call too and try_method_call's own binding is removed; the import-scoping NameError no longer takes a nested function for an imported module's function of its name (a call of the nested f raised NameError, spurious at 43e67a737c5) (`module-call-beside-nested-def`) |
| The random model: two implementations (inline lowerings of `random.X(...)` in try_method_call, a library model for `from random import X`) that had drifted, and a by-name lowering of any call `randint(...)`, even of the user's function | library "random" | **false proofs** (21 of 24 must-fail probes verified at 43e67a737c5): `choice` returned None (hasattr of a list was False); `shuffle` did nothing; `sample` took the first k, `choices` one element; `randrange(10, 0, -2)` read stop 0 as "no stop"; `uniform(5, 1)`, `triangular(5, 1)`, `randint(3, 1)`, `randrange(0)` assumed an empty range (every path cut); `expovariate(-1)` and `gammavariate` claimed signs CPython does not have; a user's `def randint` was replaced | CLOSED 2026-12-13: library/random.py follows CPython 3.12's code over two nondet primitives (`_randbelow`, `_random`), with its exceptions (`random-model-follows-cpython`, `random-model-raises-like-cpython`, `user-function-named-randint`); the converter keeps only `random.random()` (the module object of `import random` shadows the function's name) and `getrandbits(k)` for a constant k. Approximations that remain (sound): `random()` is any float in [0, 1) (CPython: multiples of 2**-53); `choices` with weights may pick an index of zero weight; gauss, normalvariate, weibullvariate are any float; `randbytes` is not modelled (the fallback is a nondet int: OPEN); `seed`'s TypeError for an unsupported type is not modelled (OPEN) |
| hasattr: a built-in value's methods are absent (`not hasattr([1], "append")`, `"ab"` and `upper`, `{}` and `get`, a tuple's `count` are proven); a method inherited from a base class is absent (`not hasattr(B(), "m")` proven); `__init__`, `__class__`, `__dict__` of an instance are absent; an instance attribute assigned only in another method is present before that method runs (`hasattr(a, "x")`) | library "Built-in Functions", 3.3.2 | **false proofs** (all also at 43e67a737c5) | PARTLY CLOSED 2026-12-15: attribute_presence (python_converter_attributes.cpp), one query for hasattr, getattr (with a default too: the read where present, the default where absent, the object evaluated once), callable (`__call__`) and the AttributeError of a read of a built-in or runtime-typed value: the parsing interpreter's dir() of the built-in types and exceptions (the AST payload's `_builtin_attrs`), a class's body names (class_body_names), MRO, built-in bases, the fields its construction certainly assigns, and absence only for a closed attribute set (no dynamic injection, decorator, metaclass or unknown base, no `X.attr =` of that name); a runtime-typed value by its tag. 1680 value/attribute cases: no wrong answer (249 before); precise 518, 480 and 374 of 560 for typed hasattr, tagged hasattr and getattr (`attribute-presence-builtins-and-classes`, `attribute-read-of-builtin-values`; user report 20). OPEN: rows below |
| math: `range=` assumes ignore NaN and underflow (`math.exp(-1000.0) > 0` and `not isnan(math.exp(nan))` proven; expm1 is claimed positive: `math.expm1(-1.0) > 0` proven); no OverflowError (`math.exp(1000.0)`, `math.cosh(800.0)` verify) and no ValueError for an infinite argument (`math.sin(inf)`) | library "math" (mathmodule.c math_1) | **false proofs** (also at 43e67a737c5) | CLOSED 2026-12-17: emit_math_intrinsic_nondet applies math_1 for the functions of one argument (a nan argument gives nan without an error, the domain excludes nan and, for sin/cos/tan, the infinities; OverflowError for exp, exp2, expm1, cosh, sinh beyond the overflow bound, nondeterministic within 0.01 of it; a used result of a finite argument is finite, in the range, with the argument's sign; the limits at the infinities); math_two_arguments applies math_2/math_pow_impl/math_fmod_impl/math_log_impl to log(x, base), pow, fmod, remainder, atan2, hypot, copysign for both call forms; constant folds raise what CPython raises. Battery `/tmp/x50/mb` (2732 cases, math.f and bare f, constant and symbolic, one and two arguments): 0 false proofs (43e67a737c5: 21+71+36+67 math.f and 26+87+34+95 bare f, and 68 crashes); symbolic precise 185 of 210 and 317 of 473 (row below). `math-error-policy` |
| An `except E:` whose class E is a name bound to a class at run time (a parameter, `E = ValueError`) never matches | 8.4 | fail-closed (a spurious uncaught exception) | OPEN |
| `import random; from random import random`: the module object and the function share the symbol python::random | 4.2.2, 5.3 | fail-closed (`no body for callee random`) | OPEN: module objects in their own namespace |
| Refined strings: a string read from a list at a symbolic index (`seq[k]` of `["Hi", "Yo"]`) has an unconstrained length and content for `==` and len (`s == "Hi" or s == "Yo"` fails; `s in ("Hi", "Yo")` holds) | strings plan | imprecision (spurious failures; the native SMT strings backend verifies it) | OPEN: strings plan |
| `[[0]] * 2` repeats one inner list (`rows[0].append(1)` changes rows[1] too) | 6.7 (sequence repetition), 3.1 | fail-closed (`python-model-bound`: in-place mutation through an unmodelled mutable-element alias) | OPEN: repetition of a list of lists as references to the same inner object (as the comprehension of a name, `named-objects-held-as-elements`) |
| A binary operator on tagged class instances (`v[0] + v[1]` with v holding instances that define `__add__`) | 3.3.8 | fail-closed (`python-not-encoded`) | CLOSED 2026-12-16: instance_binary_operation (python_converter_binop_dispatch.cpp) for typed and tagged operands, see the binary-protocol row below. 2026-12-16, battery /tmp/x48/md (30 `o + x` of a tagged o): `o + 4` of an instance whose `__add__` returns 19 is not 19 and `3 + C()` raises nothing (false proofs); `o + C()` and `o + (2,)` for a str, list, tuple, None or instance o crash (simplify_node postcondition: an operand type mismatch), also at 43e67a737c5 |
| Tuple membership of a runtime-typed needle that a `--function` entry makes nondet: after `a == "x"`, `a not in ("x",)` is proven and `a in ("x", "y")` fails; likewise `a not in (3,)` after `a == 3`. Needles the program builds (list elements, parameters with callers) give CPython's answer | 6.10.2 | **false proof** under `--function` (also at 43e67a737c5) | CLOSED 2026-12-15: each item is compared with the needle by Python equality (container_slot_equal); two None values are equal whatever their payload bits (value_equal) (`tuple-membership-tagged-needle`; user report 09) |
| `a in {1, 2}` with a runtime-typed `a`: invariant `can_cast_type<struct_typet>` in convert_compare, also when the function is never called (every body is converted) | 6.10.2 | crash (also at 43e67a737c5) | CLOSED 2026-12-14: a runtime-typed needle is read by its tag, an int or bool by its bit, another type some bool (the non-int policy) (`set-membership-tagged-needle`; user report 10) |
| `return None` in `__init__` (the model's `datetime.timezone(...)` too): goto_convert's invariant "function must not return value" once the constructor is called | 8.7, 3.3.1 | crash (also at 43e67a737c5) | CLOSED 2026-12-14: `return None` in a function whose return type is empty is a bare return; a value other than None returned by `__init__` raises TypeError (PLR 3.3.1; it was ignored, a false proof at 43e67a737c5) (`init-return-none`; user report 11) |
| A module-level rebinding of a class name (`Real = Dummy`, as urllib3 does): invariant in member_exprt, without an instantiation too | 4.2.2 | crash (also at 43e67a737c5) | CLOSED 2026-12-14: resolve_class_aliases (python_language.cpp) renames the class of a rebound name (`N__def1`) with the uses before the rebinding, and makes the uses after `N = M` (M a class of the module) read M; also plain aliases (`Alias = Cls; Alias()` was no body for callee). Reads in a function defined before the rebinding make the module after it not encoded. OPEN: N or M bound more than once, aliases in functions, an importer of N (`class-name-rebound`; user report 13) |
| A tuple indexed by a bool (`(-1, 1)[positive]`) and `fmt % (a,)` with a runtime-typed fmt: invariants of from_integer, also uncalled; a tuple indexed by an int parameter (`("MO", "TU")[i]`, `(10, 20)[i]`): `name(1) == "TU"` fails | 6.3.2, 4.7.1 (printf-style) | crash; spurious (also at 43e67a737c5) | CLOSED 2026-12-14: a non-constant tuple index selects the item (an if-chain over the items, tagged when they differ in type); a bool index is an int, a runtime-typed index is read by its tag (TypeError for other types); `v % x` with a tagged v and a non-number x formats a str (an unknown format, as for a str variable) and raises TypeError for the other built-in types, an instance or bytes not encoded (`tuple-index-bool-and-tagged`, `percent-tagged-left`; user report 14) |
| Class-level fields `items: list[C<i-1>] = []` nested over classes C1..Cn: depth 4 takes 23.6 s and 1.3 GiB, depths 5 and 6 exceed 300 s (16 GiB at depth 5) for `assert True` | — | out of time or memory | OPEN (user report 15: the zero value of each nesting level is built without sharing, 16 times per level) |
| `out = out + [x]` in a `for` loop is folded to one iteration's value: `len(out) == 1` verifies after three iterations | 6.7, 7.2 | **false proof** (also at 43e67a737c5) | CLOSED 2026-12-15: convert_for forgets the facts about what the body changes after the loop unless a lowering unrolled every iteration exactly (for_loop_unrolled_exactly), and before the body of the general and the set lowerings; convert_while before the test and after the loop; the else clause when the body may break; invalidate_loop_writes counts stores into containers and method calls on names as changes (`loop-tracked-facts`; user report 17, with 16 other false proofs of the same root) |
| The library's models share one namespace: `re.error` and `socket.error` are one class, so `raise re.error("x")` is caught by `except socket.error`; `re.error("bad pattern").msg` fails | 4.2.2, 8.4 | **false proof**, spurious (also at 43e67a737c5) | OPEN (user report 19d/e; the evidence for "the library's models among themselves" in the module-namespace row; 19a-c, user modules, give CPython's answer now) |
| `raise` in a `for` loop does not leave it: the remaining iterations run under the exception flag, so `--unwind 3 --unwinding-assertions` fails for a 6-element list whose first element raises; `break` leaves (22b) | 7.8, 8.3 | spurious (unwinding); cost (58 false loop findings in the reporter's evaluation) | CLOSED 2026-12-17: the loop's condition is conjoined with `not __exception_active` when its body may raise, as a while loop's is (sequence_exceptions) (`raise-leaves-for-loop`). Cost: 1p1lo_tight 232-234 -> 257-258 s (variables +3 %, the exits at each iteration), mut_false 110 -> 103 s, h1 86 -> 86 s |
| The model library not found (a cbmc binary copied without `share/cbmc/python/library`, CBMC_PYTHON_LIBRARY unset): `import re` raises ImportError without a message, and `try: import json except ImportError:` takes the handler (`assert not have_json` verifies) | 5.3 | **false proof** (configuration; also at 43e67a737c5) | CLOSED 2026-12-15: an import that the library would serve is a conversion error naming the directories tried and CBMC_PYTHON_LIBRARY (`regression/python-library-missing`). OPEN: a CMake install rule for the library (the first candidate path, share/cbmc/python/library, expects one), or embedding it in the binary as the C library is (user report 23) |
| sorted() and list.sort() of strings under `--python-smt-strings --z3`: `sorted(["b", "a"])[0] != "a"` verifies (`>` of the two strings is right); with refined strings the result is right, but sorting a list built under a nondet branch exceeds 300 s | library "sorted" | **false proof** (native strings; also at 43e67a737c5); time-out | PARTLY CLOSED 2026-12-15: sorted, list.sort, min and max read a native string handle as the string it denotes (python_order_compare, the constant folds), and a list started empty keeps the handle flag of its type (`sorting-strings-native`); a battery of 35 string-container facts: no false proof on either backend. OPEN: sorting a list built under a nondet branch with refined strings exceeds 300 s; min(d) of a dict and max(a, key=len) are unconstrained (user report 05) |
| itertools: `list(accumulate([1, 2])) == [1, 3]` and `next(accumulate([1, 2])) == 1` fail (the model's `it` is reported possibly unbound); cycle, islice(count) and count past 16 values report the infinite-iterator model bound (fail-closed) | library "itertools" | spurious | OPEN (user report 08, residue; count itself gives CPython's answer now) |
| printf-style float precision: `"%.2f" % 3.14159 == "3.14"` and its negation both fail (`%5.2f`, `%8.3f` too; `%5d` and f-string `{x:.1f}` are exact) | 4.7.1 (printf-style) | imprecision | LOGGED 2026-12-18 as KNOWNBUG (float value correctness is logged, not fixed in the front end; several upstream float PRs are open): `printf-float-precision-knownbug` (twin `printf-float-precision-fail`); also `fstring-float-precision-symbolic-knownbug` for an f-string precision of a symbolic float |
| A method with `*args` or `**kwargs` called on an instance: `C().m("a", 1, 2)` with `def m(self, msg, *args, **kwargs): return len(args)` gives some value; with `*args` alone reading `args[0]` raises an uncaught exception; with `**kwargs` alone the call has too few arguments ("not enough arguments, inserting non-deterministic value": every `Logger.warning(msg, *args, **kwargs)` of the logging model). Functions bind them right | 6.3.4, 8.7 | spurious; a call whose arguments do not match the parameters for other goto tools | CLOSED 2026-12-17: such a method's call (typed and tagged receivers) is convert_user_call's, with the receiver as an explicit first argument (explicit_receiver_call: not an implicit self, not a name the module must import); a bound method `f = c.m; f(...)` is the same call (its receiver was prepended after *args and keywords were bound, and box_bound_method's `__self` capture took the place of the last parameter: `g(1) != 4` verified, a false proof at 43e67a737c5, and `f("a", 1, 2)` crashed); a class-body alias `warn = warning` is a forwarding method (make_method_alias; `LOG.warn(...)` was a missing method) (`method-call-binding`). OPEN: a stub method whose keywords carry a contract (Unpack[TypedDict], regex assertions) keeps the inline binding, which alone checks them: the two binders (the method path's and convert_user_call) as one, with the contract checks in it |
| Requests for cost analyses of the goto program: container and string operations as calls of named operations with today's expansion as body (C1); `",".join(xs)` of a tagged list or tuple fails (C2; index and count of tagged receivers are exact now); loop variables and loop counters have no DECL/DEAD (C4); a cost-faithful lowering mode (C5); `cbmc --write-goto-binary` for Python and goto-analyzer reading Python goto binaries (the report's patches 0001 and 0002) | — | not semantics, except C2 (spurious) | OPEN (user report, cost-model requests C1-C5; a spike of C1 exists on branch `perf/seq-ops-py`) |
| Tests that depend on the host's CPython: `annotation-nameerror-eager-312` and `annotation-undefined-name` expect CPython 3.13's eager annotations and fail when python3 is 3.14 (the converter follows the parsing interpreter, PEP 649); `quantified-assume` exceeded 300 s in z3 on the reporter's arm64 host | — | test portability | OPEN (user report, test runs): gate the two tests on the interpreter's version |
| printf-style `fmt % args` with a format the converter does not know (a str variable, a parameter) never raised: `"%s %s" % (1,)` raises TypeError and `"%y" % (1,)` ValueError in CPython | 4.7.1 (printf-style) | **false proof** under --python-raising-ops-check (also at 43e67a737c5); by design without it (the default does not model may-raise operations) | CLOSED 2026-12-14: may raise TypeError and ValueError under --python-raising-ops-check (`percent-unknown-format-may-raise`). OPEN: KeyError for a dict argument with an unknown format |
| A `with` whose `__exit__` suppresses an exception kept the converter's facts of the body's end: `with Quiet(): raise E; s = "b"` then `assert s == "b"` | 8.5 | **false proof** (present at 43e67a737c5) | CLOSED 2026-12-15: the facts about what the body changes are forgotten after a with whose managers may suppress (`with-suppress-tracked-facts`) |
| An import of a module that resolves to no file: an unmodelled standard-library module (`import zlib`) raised ImportError (an `except ImportError` branch ran); `from m import x` of a module that does not exist never raised | 5.3, 7.11 | **false proof** (present at 43e67a737c5); spurious | CLOSED 2026-12-15 (unresolved_import): a module of the parsing interpreter's standard library (sys.stdlib_module_names, in the AST payload), or a submodule of a model package, imports with a warning that it is not modelled; a module neither modelled nor found may raise ImportError (CPython decides by what is installed), for import and from-import alike (`import-unmodelled-and-missing-modules`) |
| A call of a function the converter does not model (of an unmodelled module, an unresolved import) never raised, also under --python-raising-ops-check | 8.4 | **false proof** under the option (`try: zlib.decompress(b"x") except Exception:` unreachable) | CLOSED 2026-12-15: may raise Exception under the option (`unmodelled-call-may-raise`). By design in the default mode: such calls return any value and do not raise (the default favours precision); now that unmodelled standard-library modules import, more programs reach such calls |
| sorted() with a key on a list the converter does not fold ignored key=len and key=lambda t: t[0] (ordered the elements themselves); sorted() of a dict was an unconstrained list of ints | library "sorted" | **false proofs** (the dict case present at 43e67a737c5; the key case since python_order_compare ordered strings) | CLOSED 2026-12-15: the runtime sort applies both keys, and leaves the order open for a key it cannot apply; sorted(d) sorts d's keys (dict_keys_list, shared with list(d)); the fallback is a list of tagged values (`sorted-keys-and-dicts`) |
| A module object was a `python_value` symbol the model never set (Python start-up does not apply static values): `sys is not None` failed, `sys` was false, two modules were unequal to themselves; a runtime-typed function was false (`v = [g]; assert not v[0]` proven); a set in a list display was boxed as an int (`isinstance(v[1], int)` proven) | 3.2, 4.1 | **false proofs** (the function and set cases present at 43e67a737c5); spurious | CLOSED 2026-12-15: a MODULE tag (the module symbol's address its identity), assigned at program start; one truthiness for tagged values (unwrap_value to bool had its own copy, without functions, modules or sets); wrap_value boxes a set by address with the SET tag (`tagged-functions-modules-sets`) |
| Reading an instance attribute that construction does not certainly assign (assigned only in another method, or by a base's `__init__` that the subclass's does not run) gave some value and raised nothing: an `except AttributeError` around it was unreachable; hasattr gave some bool; setattr with a constant name was ignored and delattr had no body | 3.3.2, 6.3.1 | **false proofs** (present at 43e67a737c5) | CLOSED 2026-12-15: presence_tracked_attrs (collect_presence_tracked_attrs, a program-wide pre-pass over every class: the names its methods store on their receiver minus those its construction certainly assigns, by name so that base and subclass layouts agree) get the per-instance `__present_<attr>` flag of `del`-eted attributes; stores set it, reads raise AttributeError (a runtime-typed instance by its class), hasattr reads it; setattr and delattr with a constant name are the store and the `del` (`attribute-assigned-after-construction`). None of the harness programs has such an attribute (their formulas are unchanged). OPEN: an attribute assigned under an `if` of `__init__` reads wrong when the branch runs (`A(True).z == 3` fails, also at 43e67a737c5; spurious), and a tuple target `a.y, a.z = 5, 6` lost the second store on an instance whose class assigns neither (spurious, also at 43e67a737c5; closed 2026-12-17, attribute_stores_of) |
| The AttributeError of a bare class-body annotation never assigned and of a `del`-eted attribute was a property (`python-attribute-error`), not an exception: `try: v = p.x except AttributeError:` did not catch it | 8.4 | spurious | CLOSED 2026-12-15: an exception at those reads (`uninit-field-attribute-error`, `uninit-field-inherited-no-super` expect it uncaught) |
| An int-typed value may stand for an object the model does not know (an unmodelled call's result is a nondet int): `isinstance(zlib.compressobj(), int)` and `o + 1 == o + 1` are proven | 3.2 | **false proofs** (also at 43e67a737c5) | OPEN (16.2): a representation of opaque objects; attribute_presence already treats a non-folded int (and an INT tag) as possibly opaque (only object's attributes are certain). 2026-12-16: the method battery's 21 calls on an int read out of `[3, 3]` raise no AttributeError by default (may-raise under --python-raising-ops-check): the same policy, a false proof each for a real int |
| A read of an attribute of a runtime-typed class instance takes the field of the first class that has one (no dispatch on its class), and raises AttributeError by tag only (deciding by class, a dereference of the class tag per class, doubled mut_false's solver time, 41 to 91 s) | 6.3.1 | imprecise; a wrong value when two classes share a field name of different types | OPEN: the dispatcher by runtime tag (16.2). 2026-12-16: method calls are dispatched by class (dispatch_method_by_tag); the class tag is read once into a temporary there, which kept mut_false at 94 to 100 s (read at each use it was 121 s); the same binding may make the reads affordable |
| A runtime-typed list may be bytes (bytes are held as a list): hasattr of an attribute where list, bytes and bytearray disagree (`append`, `decode`) is some bool | 3.2 | imprecise (sound) | OPEN: a BYTES tag (the representation item above) |
| A comprehension over an empty list whose body may raise (an optional TypedDict field, `--python-smt-containers`): the representative row was assumed in range, `0 <= r < len`, also when len is 0, which cut every path after the comprehension | 6.2.6 | **false proof** (present at 43e67a737c5); soa-optional-comprehension's `if len(xs) == 0` branch was proven vacuously | CLOSED 2026-12-13: the assume is `len > 0 => 0 <= r < len`, as in the loop's representative lift (`soa-optional-comprehension-empty-fail`). Found by negating each suite assertion alone (first three per test, 2010 descs): no other hit |
| `t[k] op= v` with t a tagged value (a loop variable over a list of dicts, an element of a list of several kinds, a chain `c.m[0]`): the store was lost (`for d in ds: d["a"] += 10` left ds unchanged) | 7.2.1 | **false proof** (present at 43e67a737c5) | CLOSED 2026-12-13: convert_aug_assign desugars it to `t[k] = t[k] op v` when t is tagged (as it did for an instance with __setitem__), for a base that is a name or a chain without calls and a key that is a name or a constant (`augmented-store-through-tagged-base`). OPEN: a key with a call or a base with a call keeps the typed lowerings; the in-place `+=` of a tagged list value (`t[k] += [x]` with t[k] a list another name holds) makes a new list (`__iadd__` extends in place), imprecise for aliases |
| A named list or dict stored as an element was a copy: `[a for i in r]` (the comprehension's element a name of the enclosing scope), and a dict in a display (`rows = [d, d]; rows[0]["k"] = 5` left d unchanged) | 3.1, 6.2.4 | **false proofs** (present at 43e67a737c5) | CLOSED 2026-12-13: the container inference records a comprehension's name element as held by its slot (not an escape), and dicts held as elements are held by pointer like lists (left out before for two harnesses' formula sizes; none of the current harness programs changes); the binding of such a comprehension boxes the one object at every position (`named-objects-held-as-elements`). Found with single-assertion probes: a vacuity check that negates one assertion with the others kept misses false proofs whenever another assertion fails first (its assumption cuts the paths: here `a == [1, 2]` hid the false proof of `rows[1] == [1, 2]`); `scripts/python_type_analysis/negate_one.py` negates one assertion with the others' tests still evaluated, and the fuzz oracle's fourth check uses it (oracle 3 alone could only find false alarms: generated programs pass under CPython) |
| `==` of a tagged dict (an element of a list of several kinds, or the tagged result of a function returning a list or a dict) and a dict display is false: `[{"a": 1}, 2][0] == {"a": 1}` fails and its negation verifies | 6.10.1 | **false proof** (present at 43e67a737c5) | CLOSED 2026-12-12 as a group: a tagged str-keyed dict is boxed as dict[str, python_value] (wrap_value), and three consumers read it as another dict type (the pun): `==` (now compared in the boxed layout, boxed_layout_of), unwrap_value into a typed dict (an annotated variable: now a copy with the values unwrapped) and a typed dict parameter (`f(v[0])` with `d: Dict[str, int]`, false proofs too: now boxed_dict_argument, a copy written back after the call, as boxed_list_argument does for lists) (`tagged-dict-boxed-layout`). OPEN: unwrap_value of a CLASS-tagged value into a list slot still iterates its __iter__ (pv_class_iter_view), the same annotation-driven conversion removed from coerce_to_typed_slot, at binding boundaries; a dict of another key type is read as boxed (as before) |
| `for q in rows: q.append(x)` over a list of lists made by a comprehension (`rows = [[] for i in range(n)]`, also `[[0] for ...]` and `[{} for ...]`) changes a copy: a false proof (`assert rows[1] == []` proven), present at 43e67a737c5. The container inference marks a comprehension's slot unknown unless its element is an arithmetic of range variables, so the list-of-lists rule (tagged elements, each the list's reference) does not apply, and the converter's nested-empty-list rebuild makes the inner lists by value; a list display of lists is right | PLR 3.1, 8.3 | soundness | CLOSED 2026-12-09: the container inference gives a list comprehension whose element is a list or dict display those categories (a new object per iteration), so its slot holds tagged references; the binding boxes each element of the comprehension's result into an allocation of its own (`comprehension-list-of-lists-references`). On the way, two false proofs this exposed were closed first: + on tagged lists, and a tagged list's append taken by a class's (`tagged-sequence-arithmetic`, `tagged-receiver-method-by-tag`). Measured: 1p1lo_tight without the analysis 11373 to 6411 instructions, symex 125 to 62 s, solver 296 to 160 s (428 to 227 s); mut_false 209 to 122 s; with the analysis 1p1lo_tight symex 119 to 87 s but solver 147 to 193 s (270 to 285 s), mut_false 163 to 137 s. OPEN: a comprehension whose element is a name of a list (`[a for i in r]`, the same object n times) stays a copy |
| goto-symex records SHARED_WRITE events for every write to a global or address-taken object in a single-threaded program (19% of the 1p1lo_tight steps, symex 111 to 103 s without them) | — | performance, CBMC core | OPEN: record only when the program can start a thread; a core change, to ask about |
| CBMC's `--symex-coverage-report` aborts on the 1p1lo_tight harness (with or without the type analysis) | — | tool | OPEN: a CBMC core issue, not the front end's; the per-line symex counts it would give are what the performance work needs |
| get, pop, setdefault and del convert their key to the key slot type instead of comparing: `d.get(1)` of str keys and `e.get(1.0)` of int keys report the model bound (CPython: None and the value) | 6.10.1 | imprecision (fail-closed since `bcb14e38d18`) | OPEN: passing the key unconverted (a `dict_lookup_probe` that keeps a tagged or other-numeric key for scalar slots) is correct on 14 probes; it changes the library's Counter._count, where the key is tagged but inside `isinstance` branches, and 1p1lo_tight's solver time went from 295 to 350 s (mut_false 127 to 93 s). With the type analysis (16.3) the key in those branches is known to be an int or a str and needs neither the conversion's bound nor the comparison by tag |
| A dict store `d[k] = v` repeats the value expression at each of the 16 slots of its scan and at the append; `d[k] = d.get(k, 0) + 1` repeats the get's scan 17 times | 7.2 | performance | OPEN: evaluating the value once into a temporary before the scan (correct by PLR 7.2, the value is evaluated first) shrinks 1p1lo_tight by 13 % of its variables, mut_false's solver time goes from 127 to 85 s, but 1p1lo_tight's from 300 to 339 s (measured three times under the same load, within 1 %); set aside |
| The functional TypedDict syntax `DF = TypedDict("DF", {"N": list[str]})` fails verification ("no body for callee TypedDict") | typing | imprecision (fail-closed) | OPEN |
| A TypedDict annotation on a parameter does not type the reads of its keys: `d: DF` gives the same program as an unannotated `d`, the values held as tagged values | typing | performance | OPEN: the per-key types are what the type analysis (16.3) would give to unannotated dicts too |
| A list, dict or set key stored into a dict whose key slot is numeric reports the model bound, not TypeError | 3.2 | imprecision (fail-closed) | OPEN: the slot's tag-guarded bound comes first; checking hashability there too cost a harness its solver time doubling (a satisfiable formula), so the check is skipped for numeric slots |
| An instance of a class defining `__eq__` without `__hash__`, held as a tagged value inside a boxed tuple, does not make the tuple unhashable | 3.3.1 | **false proof** (by construction; not probed) | CLOSED 2026-12-10: one class-aware check, tagged_unhashable (tags, a tuple's flag, and the class tags of classes defining `__eq__` without `__hash__`), decides both unhashable_condition and the elements of a tuple's box flag (`unhashable-tagged-keys-and-tuples`) |
| `dict(pairs)` checks the pairs' key type statically: a tagged unhashable key raises nothing | 3.2 | **false proof** (by construction; not probed) | CLOSED 2026-12-10: dict_of_pairs checks each pair's key with unhashable_condition (`unhashable-tagged-keys-and-tuples`). OPEN, imprecise (found on the way): `hash()` of a boxed tuple differs from the same typed tuple's (`hash(v[2]) == hash((1, "a"))` fails); dict() of a list of tuples a function returns misses its keys (`dict(mk(2))[1]` raises KeyError) |
| A raising pending check does not guard the later pending checks of the same statement: a model bound after a TypeError of the same statement is still asserted on the raising path; and `raise_if(false)` produces a check that is not a skip, which sends an assignment in a try block down the call-split path (`method-unknown-container` lost its dict literal tracking until `raise_if_unhashable` skipped false conditions) | 7 | imprecision (fail-closed) | OPEN: convert_statement_body could guard each pending check after a raising one; `emit_conditional_exception` could drop false conditions (both change harness programs) |
| **Module statements converted against placeholder signatures**: a function body converted again after the module's statements (it reads a global 1c could not resolve) changed its return type, but the statements and the functions calling it kept the placeholder (`get(1) != [1]` verified) | 4.2.2 | **false proof** (present at 43e67a737c5) | CLOSED (2026-12-05, `a0a11b74429`): the statements' callee signatures are recorded ("<module>"); stale callers and the statements are converted again after the post-module re-conversions; `module-calls-see-final-signatures` |
| **Lists shared by holders the aliasing patterns did not list**: a function's local stored into a module name (`G = l; l.append(1)`), a nested function returning an enclosing local, a list stored into another object's attribute | 3.1 | **false proofs** (present at 43e67a737c5) | CLOSED (2026-12-05, `44aa3b9135d`): a list class with two holders (names, fields, attributes, returns; a parameter only with a field or return) is held by pointer; no harness program changed; `list-with-two-holders-is-shared` |
| `count`/`index` of a tagged str gave some value | 4.7.1 | false alarm (present at 43e67a737c5) | CLOSED (2026-12-05) for count and index (dispatched on the STR tag); `tagged-receiver-count-index`. OPEN: the other str methods of a tagged receiver; under `--python-smt-strings` Z3 answers unknown for count/index (VERIFICATION ERROR, was a false alarm) |
| **A dict value of another type than the dict's was recorded as the stored expression** (`dict_runtime_value_overrides`) and evaluated again at each read: `d["k"] = n; n = "b"` made `d["k"]` "b"; a store through an alias of the dict (`e = d; e["k"] = ...`) or `d.update(...)` left it stale | 3.1, 7.2 | **false proofs** (present at 43e67a737c5) | CLOSED (2026-12-04, `9a9e9234890`): nothing is recorded; a dict the inference sees holding values of two types is a dict of tagged values from its first binding (`container_pv_dicts`); harness formulas unchanged; `dict-store-is-the-stored-value`. The map's reader in `convert_subscript` and its erasures are dead code now (to remove) |
| `out = out + [row]` builds a list whose elements the comparison does not read precisely | 6.7 | false alarm (pre-existing) | OPEN |
| **Ordering of two tagged values read both int payloads**: `a < b` with a and b tagged (unannotated parameters with calls of several types) compared `a.__int_val < b.__int_val`, so `2.25 < 2.5` was False and `"a" < "b"` was False | 6.10.1 | **false proofs** (`not lt(2.25, 2.5)`, `not lt("a", "b")` verified; present at 43e67a737c5) | CLOSED (2026-12-02): such a comparison goes to `python_order_compare`'s runtime-typed case (ints and bools by value, int against float exactly, strs lexicographically, None or number against str a TypeError); `tagged-ordering-by-runtime-type` |
| Under `--python-unbounded-ints`, int/float ordering goes through a double: `True <= 1.0` fails, `2**53 + 1 > 2.0**53` fails (both false alarms, at HEAD `9afacef7722` too), and the tagged form of the latter runs over 120 s in z3 | 6.10.1 | **false proof** (regression since 43e67a737c5); cost | CLOSED 2026-12-18 (front-end false proof): integer_float_relation compares the int with the float's integer part and fraction, read from its bits, without converting the int to a float (`int-float-comparison-unbounded-ints` and twin, now CORE; `float-to-int-unbounded-ints`). The SMT back end itself converts an integer beyond 64 bits to a float wrongly under --z3 (core; `float-of-large-int-unbounded-ints-knownbug`, row below). Cost: z3 decides the fully symbolic comparison program in 15 s (it timed out at 300 s before); cvc5 times out on the bit-based relation when both operands are symbolic (row below) |
| `unwrap_value(v, T)` with a tagged T returned the int payload of v (its default branch) | 3.2 | pattern (d) | CLOSED (2026-12-03, `14894dc366f`): the identity; instrumented, no conversion of the suite, the harnesses or pyhard reaches it after the ordering fix |
| **An annotation converted the value**: an int or bool passed for `x: float`, a bool for `x: int`, `v: float = 0`, `return True` from `-> int`, and unannotated functions whose return type was guessed float because a parameter was a float: `x == 2**53 + 1` was False inside the function, `str(x)` printed the converted type, `isinstance(x, int)` was False | 3.2 | **false proofs** since one of the commits between 43e67a737c5 and 81e658b1f80 (both before this work) made int/float comparisons exact; imprecision before | CLOSED (2026-12-03, `02f9b5f98ba`): any scalar of another type than the annotation's makes a parameter (pass 0.28), a name (`annotated_categories`) or a return (`tagged_return_functions`) tagged; unannotated functions returning only scalars get their type (`inferred_scalar_returns`); `annotation-does-not-convert-value` |
| **A runtime-typed value ordered against a number or a str** read the value as a double: no TypeError for a str against 3, a tagged int above 2**53 rounded | 6.10.1 | **false proofs** (present at 43e67a737c5) | CLOSED (2026-12-03, `fe644123166`): the same runtime-typed comparison as two tagged values, operands bound once; `tagged-ordering-against-scalar` |
| **math.sqrt of a non-constant argument was vacuous**: the model assumed `r * r == x`, which no double satisfies for most x (7 among them), so every later assertion verified | – (library) | **vacuous proofs** (present at 43e67a737c5); the decorator path (`from math import sqrt`) had no such axiom, so the two call paths differed (pattern (e)) | CLOSED (2026-12-03, `ce1fe63271d`): `math_sqrt`, used by both paths, follows CBMC's C library sqrt (nearest of two consecutive doubles, exact fma comparisons); `math-sqrt-correctly-rounded` |
| The math functions of a non-constant argument are only partly constrained: range, sign, limits and errors, no values (`sin(0.5) > 0.47`, `exp(2.0) > 7`, `atan2(y, x)` quadrant, `pow(x, 2.0) == x * x` are not proven; 25 of 210 one-argument and 156 of 473 two-argument symbolic battery cases in `/tmp/x50/mb` lose an assertion). The solver's floatbv_mod is not fmod (float_utilst::rem computes x - (x/y)*y): CBMC proves `fmod(0.5, 8.0) != 0.5` for C (core defect, also at 43e67a737c5; reproducer `/tmp/x50/fm/fmod.c` for the user to report), so the Python fmod and remainder of symbolic arguments use their facts (sign of x, |r| < |y|, r = x for |x| < |y|) instead | – (library) | imprecision (false alarms) | LOGGED 2026-12-18 as KNOWNBUG (float value correctness): `math-symbolic-argument-values-knownbug`, `math-remainder-symbolic-value-knownbug`, `math-fmod-symbolic-inexact-knownbug`. fmod and float % are now exact where x - trunc(x / y) * y is computed without rounding (fmod_value; `math-fmod-symbolic-value` is CORE now); the inexact case waits for the CBMC fmod fixes, after which fmod_value can return floatbv_mod_exprt (one place) |
| `math.degrees(x)` is computed as `x * 180 / pi` and `math.radians(x)` as `x * pi / 180`; CPython multiplies by the constants `180 / pi` and `pi / 180` (mathmodule.c radToDeg, degToRad), which rounds differently for about a quarter of arguments: `math.degrees(0.1) != 5.729577951308233` and `math.radians(0.84) != 0.014660765716752368` are proven, constant and symbolic (also at 43e67a737c5) | – (library) | **false proofs** | CLOSED 2026-12-18 (front-end false proof): lower_math_function multiplies by the rounded constants in every form (`math-degrees-rounding`, `math-radians-rounding` and twins, now CORE) |
| `math.fsum` is not exactly rounded: `math.fsum([0.1] * 10) == 1.0` is not proven (nor its negation) | – (library) | imprecision | CLOSED 2026-12-18 for constant lists (math_fsum_of: Shewchuk's partials as math_fsum, with its OverflowError and ValueError; `math-sequence-functions-constant`). OPEN: `fsum` of a symbolic list or `[0.1] * 10` (not folded: some value), `math-fsum-exact-knownbug` |
| `from math import f` of a name the math module lacks raises no ImportError (`from math import fmax`: k stays 0 in `try/except ImportError`); the bare forms `fsum`, `prod`, `dist`, `frexp`, `sumprod` (not in the library model) give some value | 5.4 (import), library | spurious failures; imprecision | OPEN (the model had fdim, fmax, fmin, tgamma, which CPython's math lacks: removed 2026-12-18; `math.fmax` raises AttributeError) |
| `sum()` typed the result by the element type: an empty float list gave 0.0 (CPython: the int start), `sum([1, 2], 0.5)` truncated the start to 3, `sum([True, True])` a bool, a bool start was compensated | builtins sum | **false proofs** (also at 43e67a737c5) | CLOSED 2026-12-18: builtin_sum_impl's types (int path for int and bool items, float path from a float start or the first float item, the int start of an empty float list as a tagged value, a bool start by the generic path), constant int sums folded with the 64-bit model bound (`sum-result-types`; battery `/tmp/x52/sb` 450 cases: 214 false proofs at 43e67a737c5, 142 before, 0 after). OPEN: `sum(lists, [])` raises TypeError (CPython concatenates: spurious); a tagged sum with a bool start is compensated (CPython adds plainly) |
| A walrus in a generator expression or a comprehension does not bind the name in the enclosing scope (PEP 572): after `any((n := v) > 1 for v in [0, 2, 3])`, `n == 2` is false and its negation proven; in a list comprehension both fail | 6.12 | **false proof** (also at 43e67a737c5) | CLOSED 2026-12-23: each element binds the comprehension's own variables by assignment (comprehension_var_redirect), so a walrus in it writes the enclosing name (`comprehension-element-effects`, `any-all-short-circuit`) |
| A symbolic float converted to an int beyond 2^63 (floor, ceil, trunc, int, round) wraps in the 64-bit model without a model bound; a constant one reports its bound | 64-bit int model | documented bound (as symbolic int overflow, emit_int_overflow_guard) | OPEN, same policy as symbolic int arithmetic; --python-unbounded-ints is exact |
| cvc5 times out on integer_float_relation and double_rounded_to_integer when the float is symbolic (bit-vector to integer conversions with a 10-step power chain); z3 decides them | SMT back ends | cost (cvc5 only) | OPEN: measure, or a per-solver encoding |
| CBMC core, SMT back end without FPA (--z3): an integer converted to a float goes through a 64-bit bit-vector (float(2**70) is 0.0: **false proof**), and floatbv_round_to_integral is not supported (invariant violation) | – (core: smt2_conv) | **false proof**; crash | LOGGED as KNOWNBUG, Python: `float-of-large-int-unbounded-ints-knownbug` (and `-fail-knownbug`); C (2026-12-18): `regression/cbmc/smt2-integer-to-float-beyond-64-bits` and `smt2-round-to-integral-without-fpa`, each with a `-fail` twin. The front end no longer emits round_to_integral (bits-based rounding in float_to_python_int) nor converts ints to floats in comparisons |
| CBMC core, fmod and remainder: the propositional back end converts floatbv_mod with float_utilst::rem, x - (x/y)*y, which is not fmod (`fmod(0.5, 8.0) != 0.5` proven: **false proof**); the SMT back end has no conversion for floatbv_mod (invariant violation, with and without FPA); the library's remainder model calls `__CPROVER_round_to_integrald(rounding_mode, div)` with its arguments swapped, so the rounding is of an int, which the propositional back end ignores (remainder(7.5, 2.0) unconstrained, "warning: ignoring floatbv_round_to_integral") | – (core: boolbv_floatbv_mod_rem.cpp, smt2_conv, ansi-c/library/math.c) | **false proof**; crash; imprecision | LOGGED 2026-12-18 as KNOWNBUG: `regression/cbmc/Float-fmod-value`, `Float-remainder-value`, each with a `-fail` twin (the fmod one is a false proof). The user's open PRs address fmod. The Python front end avoids floatbv_mod (fmod_value) and C's remainder (math_two_arguments) |
| **Builtins of runtime-typed values**: `sum` of tagged elements read each int payload (a float counted 0); `min`/`max` converted ints to double (`max(1, 0.5)` was 1.0, `max(2**53 + 1, 0.5)` 2**53) and compared tagged values and strs by an ignored struct relation (`max("a", "b")` a verification error); `round` of a tagged value was some int | builtins | **false proofs** (sum present at 43e67a737c5; min/max at HEAD `e6b3650a4c5`) | CLOSED (2026-12-03, `f5f42fc169f`): `tagged_builtin_dispatch` lowers round, repr, hex, oct, bin, chr and format once per runtime type of a tagged argument (through `preconverted_values`) and selects by the tag; min/max order by `python_order_compare`; sum adds by `tagged_arithmetic`; `builtins-of-tagged-values` |
| `chr(True)` and `chr` of a tagged value aborted the converter (`from_integer` of a bool) | builtins | crash (at HEAD `e6b3650a4c5`) | CLOSED (2026-12-03): a bool is the int 0 or 1 for chr, hex, oct, bin and round; `builtins-int-argument-chr` |
| `hex`, `oct`, `bin`, `repr` of a symbolic value (typed too), an f-string of a tagged float, `float.is_integer` of a tagged value, `round(x, ndigits)` of a symbolic float are unconstrained | builtins | false alarms | OPEN; float.hex, is_integer, as_integer_ratio are modelled since 2026-12-18 (lower_float_method; a symbolic hex is some string); round(x, ndigits) and f-string precision of a symbolic float LOGGED as KNOWNBUG (`round-float-ndigits-symbolic-knownbug`, `fstring-float-precision-symbolic-knownbug`) |
| The static initialisation order of imported module objects (`python::dataclasses`, `python::collections`) changes between builds without a semantic change, so GOTO programs differ between builds of the same source behaviour (progdiff shows one changed function in five harness programs) | tooling | reproducibility (no verdict change) | OPEN: find the unordered iteration (symbol order of the module objects) and sort it |
| `sorted(xs, key=f)` with a user function key does not call f (its effects are lost: a log f appends to stays empty, the negation of `log == [3, 1]` is proven) | builtins sorted | **false proof** | CLOSED 2026-12-23: sorted, min and max call any key once per element (python_converter_keyed.cpp: apply_callable, keys_of_elements, sorted_by_key, extreme_by_key; `key-functions-called-per-element`; battery `/tmp/x53/kb` 426 cases: 104 false proofs at 43e67a737c5 and before, 0 after, 36 imprecise) |
| Key functions, residue: sorted of a list whose length is not known at conversion time with tagged keys is some permutation (the keys are computed, with their effects and exceptions); a key that raises for some elements (`key=second` of ints) is not decided (36 of 426 battery cases imprecise); a key of two or more iterables of min/max (`max(a, b, key=f)`) gives some value | builtins sorted, min, max | imprecision | OPEN |
| A module function referenced as a value (a key, a callback, a dict of functions) has its parameters' inference and scalar annotations distrusted, since it is called where the call-site inference does not see: its parameters are tagged (cost; a stored callable's call coerces its arguments) | 3.1 (annotations), cost | cost | OPEN: infer from the apply sites the converter itself creates |
| `[(f(v), f(-v)) for v in [1]] == [(1, -1)]` and `[f(v) for v in range(f(3))]` are not decided (both the assertion and its negation fail) | 6.2.4 | imprecision | OPEN |
| The try statement's tracking of values: each handler started from the state before the try statement (a store of the try body before the raise was not seen there), the else clause was converted with the last handler's state, and a store into a container in the else or finally clause was kept for the code after it | 8.4 | **false proofs** (also at 43e67a737c5) | CLOSED 2026-12-23: handlers start from the state before the try statement without what the try body may change, the else clause continues the success arm, the finally clause is converted from the merged state without what any arm may change partway, and the code after it from the merged state without what the finally clause changes (`try-statement-tracking`) |
| Built-ins with effects (setattr, delattr, print, next, open, input, exec and the like) were treated as pure by has_effectful_call, so a keyword argument of a built-in the lowering does not model (`print(..., end=str(setattr(o, "a", 7)))`) was not evaluated | 6.3.4 | **false proof** | CLOSED 2026-12-23: only a list of pure built-ins without a key= is effect-free (`block-changes-in-every-construct`). OPEN: a pure built-in of an instance may call its dunders (str(), len()), which are not counted as effects |
| PLR 8.8: the statements of a class body other than definitions and class attributes were dropped (`registry.append(C)` in a class body never ran) | 8.8 | **false proofs** (also at 43e67a737c5) | CLOSED 2026-12-23 for statements that change something outside the class (class_body_effects, `class-body-runs-at-definition`); OPEN: a class-body statement that binds or reads the class's own names (`for i in range(3): ...`), and a class attribute whose value calls a function of the program, are reported as not encoded; class bodies of imported user modules are not run |
| PLR 8.7: decorators of the program were not applied: a decorator returning its argument was never called (effects lost), a factory (`@times(3)`) or a decorator returning something else was ignored (`c(1) != 6` proven) | 8.7 | **false proofs** (also at 43e67a737c5) | CLOSED 2026-12-23: decorator_kind and decorator_effects (python_converter_decorators.cpp): an identity decorator is called with the function at the definition, a nested-wrapper decorator keeps the wrapper lowering for functions, any other decorator of the program is reported as not encoded (`decorators-applied-at-definition`, `decorator-factory-not-encoded`). OPEN: decorator factories and other decorators need function values (fat closures) to be followed; a wrapper decorator of a method is not encoded; decorators from imported user modules are treated as library decorators (not checked) |
| PLR 4.2.2: a call reads the name's binding when it runs. A module function whose name is bound to something else too (`f = g`, `f = lambda: 5`, `global f` and a binding in a function) was called through its definition from function bodies, and from module code when a function rebinds it (`user() != 2` proven) | 4.2.2 | **false proofs** (also at 43e67a737c5) | CLOSED 2026-12-23 by failing closed: such a call is reported as not encoded (collect_rebound_function_names, `rebound-function-name-not-encoded`). OPEN: a binding state per rebound name (an index of the def, the lambdas and the functions bound to it, set at each binding) would let calls dispatch on it |
| An attribute of an imported module assigned by the program (`math.floor = lambda x: 7`) is not seen by calls of it: `user() != 7` is proven | 4.2.2, 5.4 | **false proof** (also at 43e67a737c5) | CLOSED 2026-12-26 by failing closed: a call of an attribute of an imported module that the program assigns, deletes or setattr()s is reported as not encoded (patched_module_attributes, `module-attribute-assigned-not-encoded`). OPEN: follow the binding (the module attribute as a value the call dispatches on); reads of such an attribute that is not called |
| Binary operators of two built-in types: the lowering decided validity by a list of incompatible pairs, so `[1] \| [2]`, `{1} + {2}`, `"s" \| "t"`, `(1,) - (2,)`, `3 \| (2,)`, `3 @ 4` computed some value; a pair the list called ambiguous gave a nondet value that never raised | 3.3.8, 6.7-6.9 | **false proofs** (battery of 792 binary programs: 59 before, 325 at 43e67a737c5) | CLOSED 2026-12-24: builtin_binop_defined, the pairs CPython's number and sequence methods define, for operands whose built-in type builtin_operand_kind knows; any other pair raises TypeError; an ambiguous pair may raise (`binary-operators-builtin-table`). OPEN: a list-typed value of unknown kind (a list, a set held in a list, bytes) is not decided; `dict \| dict` is a nondet dict |
| Tuple `+` and `*` of operands that were not constant displays gave a nondet tuple of the left operand's type (its length) | 6.7 | **false proof** (not at 43e67a737c5) | CLOSED 2026-12-24: the operands' members (`tuple-concatenation-by-members`); a count known at run time only is not encoded (the tuple's type fixes its length) |
| Shift and bitwise operators of tagged values read the int payload whatever the tag (`"s" \| 3` a number, a bool's payload) | 6.8, 6.9 | **false proofs** | CLOSED 2026-12-24: by runtime type in tagged_arithmetic, `&`/`\|`/`^` of two bools a bool, results of one type unboxed (`tagged-bitwise-operators`); two tagged sets or dicts are not encoded |
| frozenset() was a nondet int (`isinstance(frozenset(), int)` held; `in`, `len`, `==` wrong) and the other known-nondet built-ins (tuple, list, dict, iter, next, type, object, ...) gave an int | 3.2 | **false proofs** (also at 43e67a737c5) | CLOSED 2026-12-24 for frozenset: set()'s value of the kind frozenset (isinstance, AttributeError for the changing methods; `frozenset-is-a-set`); the others give a value of any type. OPEN: the frozenset kind is lost through parameters, containers and returns, and `fs \| s` is a set; `isinstance` of a list-typed value of unknown kind says list (a set of strs held in a list is a set only where container_kinds knows it) |
| Augmented assignment had its own lowerings per type: an `__iadd__` returning NotImplemented was the value, `xs += (2,)` / `xs += "t"` concatenated the operand's members as a list's, `s \|= t` and `d \|= e` missed aliases, `3 *= [2]` and `(1,) += (2,)` gave wrong values, `d \|= 5` did not raise | 7.2.1, 3.3.8 | **false proofs** (battery of 792 augmented programs: 128 before, 570 at 43e67a737c5) | CLOSED 2026-12-24: aug_assign_by_kind (an instance or tagged target by the in-place protocol, iop_name; an immutable built-in as `x = x op y`; a list by extend, in-place repetition; a set or dict by its update methods); battery: 0 false proofs, 76 imprecise (`augmented-assignment-in-place-protocol`). 2026-12-26: `t[i] op= v` of a tuple raises TypeError after the operation (`tuple-item-augmented-assignment`), an item that may be mutable is reported as not encoded (`tuple-item-mutable-augmented-not-encoded`). OPEN: other subscript targets keep the old lowerings; `dict \|= pairs` and `set op= value of unknown type` are not encoded |
| list.extend ignored iterables other than a list and a constant str (a tuple, a dict, a tagged value) and did not raise for a number | Library list | **false proofs** (also at 43e67a737c5) | CLOSED 2026-12-24 (`list-extend-any-iterable`); a str element into a list of numbers is the model bound. OPEN: a str known at run time only and a set of small ints are not encoded |
| A plain assignment to a nonlocal variable held in a heap cell (`c = c + 1`) stored into a local of the nested function; reads went through the cell | 4.2.2 | **false proofs** (also at 43e67a737c5) | CLOSED 2026-12-24 (`nonlocal-cell-plain-assignment`) |
| A set of small ints (the bitmap value) was copied by `ys = xs`: a change through ys did not reach xs | 3.1 | **false proofs** (also at 43e67a737c5) | CLOSED 2026-12-24 for names (an alias by pointer, `set-alias-shares-object`). 2026-12-26: a set stored into a list element or an attribute is still a copy; a change of it there is reported as not encoded (the fail-closed floor below). OPEN: hold sets by pointer in the escaped heap classes as lists and dicts are (precision) |
| Dispatch of a tagged operand over every class with the operator's methods follows infeasible paths: a method whose body applies the operator to a tagged field recurses without bound unless --unwind bounds it; unannotated `__init__` parameters are tagged | performance | cost (no verdict change) | OPEN: bound the classes by what the operand may hold (the field's assigned values) |
| One of the timed harness programs takes about 12% longer (236-243 s to 266-267 s) since the shifts of tagged operands decide the bool view and raise TypeError for other types | performance | cost | OPEN: give a boxed bool its int payload so the int view reads one field |
| Lists, dicts and sets reached through a field, an attribute, a container element, a tuple member or a return were copied where the class inference did not hold their class by pointer: an attribute the class does not declare (`o.s = xs` of a class without the field), sets of any kind, dicts with non-str keys stored as elements, a dict stored into a dict or a tuple, a name bound by `for y in [x]`, and a return of a module-level object | 3.1 | **false proofs** (battery of 170 alias programs, 5 container kinds by 10 channels: 60 before, 114 at 43e67a737c5) | CLOSED 2026-12-26: an undeclared attribute is a holder of tagged values (the list or str-keyed dict is held by pointer and boxed by it; a tagged value read back into a pointer slot is that pointer), an escaped dict needs str keys to be held by pointer, and a fail-closed floor in infer_container_element_classes reports a change in place of an object whose class is shared through a field, an element or a lasting return and not held by pointer (`container-stored-in-dynamic-attribute`, `set-element-copy-not-encoded`); battery 0 false proofs, 89 imprecise (most of them the floor's not-encoded). 2026-12-26: the floor reports a change at its statement too (lowerings convert copies of calls), does not count a returned parameter (bound as an alias of the argument), and does not report a change made before every store of an object shared only as an element, in the same scope and within the store's loop after a new binding there (`container-changed-before-stored`). OPEN: hold sets, and dicts with non-str keys, by pointer (precision); the floor's places come from the main module's body (an imported user module's changes are not checked); the order test does not cover fields and returns |
| `x op= y` of an unknown-kind list-typed target with a set operator fell to bit operations on the list's struct | 7.2.1 | **false proof** (alias of a set of strs: `y = x; y \|= {"z"}`) | CLOSED 2026-12-26: the container kind follows a name alias to its target; the remaining unknown kinds are reported as not encoded |
| Comparisons of built-in types: `in` of a number, of a str with a non-str needle, of a set or dict with an unhashable needle did not raise TypeError; tagged operands of different container kinds were ordered without TypeError; `{1: 2} < {1: 2}` did not raise; `True == (1,)` was not False; a tagged dict's membership of a non-str needle was false and a tagged str's of a tagged needle was false | 6.10.1, 6.10.2 | **false proofs** (battery of 3600 comparison programs, 15 operand kinds squared, 8 operators, typed and tagged: 658 before, 1312 at 43e67a737c5) | CLOSED 2026-12-28: builtin_comparison_type_error, one table over the operands' built-in or runtime types; `==` of different kinds is False; a set needle in a set is a frozenset lookup; the tagged dict branch gives some answer for a needle it cannot compare, the tagged str branch reads a tagged needle's str (`comparison-builtin-table`, `comparison-tagged-table`); battery 0 false proofs, 224 imprecise. OPEN: a str-needle lookup in a tagged dict with non-str keys reads the str-keyed layout; ordering of instances whose classes define no ordering method; element-wise list/tuple ordering with incomparable elements |
| Built-ins iterating their argument: None and tagged numbers had a len() and were iterable (None's TypeError only under --python-check-iter-none, as a property, not a raised exception); min/max/sum/sorted of a typed str or dict read no characters or keys (`min("")` gave no ValueError, `sum("ab")` no TypeError); min/max of tagged elements read them as ints (`min(["b", "a"])` of a tagged list was an int); `sum([])` of a list of strs raised TypeError | 3.2, 3.3.7, Library builtins | **false proofs** (battery of 570 programs, 19 values by 15 built-ins and truth operators, typed and tagged: 35 before, 118 at 43e67a737c5) | CLOSED 2026-12-28: iterable_view gives a dict's keys and a constant str's characters to the list-reading built-ins, None raises TypeError there and in for loops by default, a tagged len() of a number or None raises, min/max reduce tagged elements with python_order_compare, sum of an empty non-number sequence is 0 (`builtins-iterate-strs-dicts-none`); a tagged str, dict or set is reported as not encoded there (`builtin-tagged-str-iteration-not-encoded`; its some-list view timed out on the string solver). OPEN: a typed str known at run time only (characters of a symbolic str); views of tagged strs, dicts and sets; `sum(lists, [])` still raises a spurious TypeError; None in a typed str or list slot (the marker) is not detected |
| Subscriptions by kind: a set was subscripted (`s[0]` read the bitmap), a tagged list or tuple took a str key, a slice of a tagged dict gave some value, a tagged str's index beyond its length raised nothing, an int key of a tagged dict gave some value without KeyError; `enumerate` of a set read it as a list; `list(s)` of a set held in a list was the set itself (its set kind) | 6.3.2, 3.2 | **false proofs** (battery of 260 programs, 13 values by 10 subscriptions and iterations, typed and tagged: 23 before, 62 at 43e67a737c5) | CLOSED 2026-12-28 (`subscript-by-kind`): the TypeError, KeyError and IndexError rules by the value's and key's types, a tagged dict's int key may raise KeyError (its key layout is not known), a bitmap set's elements in increasing order for the list-reading built-ins, list() of a set held in a list a new list; battery 0 false proofs, 43 imprecise. OPEN: a tagged dict's int key is looked up nowhere (some value or a KeyError); characters of a tagged str |
| The truth protocol: `__bool__` returning a non-bool and `__len__` returning a negative int raised nothing (typed and tagged instances, comprehension filters); `bool(x)` called `__bool__` with a result typed bool whatever the method returned (a symex crash for a tagged result) and ignored `__len__` and the MRO | 3.3.1, 4.1 | **false proofs** (battery of 224 programs, 14 values by 8 truth tests, typed and tagged: 32 before, 37 at 43e67a737c5) | CLOSED 2026-12-29: instance_truth (__bool__ then __len__ along the MRO, with their result rules) for typed instances; tagged instances keep the classification and raise by the static return type of `__bool__` and a negative constant `__len__`; a comprehension filter's truth checks go with the filter (`truth-protocol-results`). OPEN: a tagged instance's `__bool__`/`__len__` is not called (its effects, a tagged non-bool result): a dispatch over every class recursed without bound through infeasible paths |
| Unpacking: a list known at run time only was assumed to have the targets' length (paths cut, `except ValueError` false-proven), a starred target took fewer items than the other targets and None or a number without TypeError, a symbolic str's length was not checked, a dict and a set of small ints did not unpack their keys and elements, a for loop's target list bound some value for an element of another length or kind; unpacking a non-iterable was an uncatchable type-error property | 7.2, 8.3, 8.4 | **false proofs** (battery of 132 programs, 11 values by 6 unpacking forms, typed and tagged: 27 before, 40 at 43e67a737c5) | CLOSED 2026-12-29 (`unpacking-by-kind`): ValueError by length, TypeError for non-iterables (a raise where a handler catches it), keys and elements, for-loop targets assigned the element as an assignment would; tagged dicts and sets are reported as not encoded. Also catchable now: a `re` method's non-str subject and a str indexed by a non-int. 2026-12-29 checked: the other type-error properties are behind options (annotation and TypedDict checks) or raise where a handler catches the error; was OPEN: other type-error properties that ignore handlers (`grep set_property_class(\"type-error\")`) |
| Call binding: a callee with *args skipped the missing-argument and multiple-values checks, `**{...}` displays hid their keys from the checks (missing keyword-only, positional-only by name); *args was a list to isinstance, `==` and tuple displays (`f(1, 2) == (1, (2,))` false) | 6.3.4, 8.7 | **false proofs** (battery of 72 call programs, 6 signatures by 12 calls: 22 before, 4 at 43e67a737c5, where the others were imprecise) | CLOSED 2026-12-29 (`call-binding-varargs-spread`): the checks for *args callees, the keys of a display spread, *args of kind tuple (tuple_vararg_params: isinstance, `==` with a tuple, boxed as a tuple in a tuple display). OPEN: operators on *args (`r + (3,)`, `r * 2`) see a list; a rebound *args parameter loses the kind |
| The attributes of a caught exception the model does not keep (`__context__`, `__traceback__`, `__suppress_context__`, `__notes__`) were definite values: `isinstance(e.__context__, KeyError)` was false | 7.8 | **false proof** (battery of 93 exception programs: 1 before, 0 at 43e67a737c5) | CLOSED 2026-12-29 by failing closed (`exception-context-not-encoded`). OPEN: keep the context of an exception raised while handling another |
| A class attribute read through an instance or `cls` used the storage of the static class's owner: a method of A is converted before its subclasses exist, so `B().get()` and `B.c()` read A's `x` where B overrides it | 3.3.2, 9.4 | **false proofs** (also at 43e67a737c5; class battery of 20 programs: 1 before) | CLOSED 2026-12-29 (`class-attribute-of-subclass`): a placeholder bound after every class is known (resolve_class_storage_reads), by the object's class tag along each subclass's MRO; an override of another type gives some value. OPEN: an override of another type is not representable in the static class's slot (some value). (Checked: tagged attribute reads, the binary and truth protocols and method calls in functions and methods defined before the class they dispatch to are precise; the class-storage read was the one that did not dispatch by class at all.) |
| `del xs[i]` used the raw index (a negative one removed nothing, an index out of range raised nothing) and `del xs[i:j]` treated the slice as an index | 7.5, 6.3.2 | **false proofs** (also at 43e67a737c5; method battery of 30 programs: 1 before) | CLOSED 2026-12-29 (`list-del-items-and-slices`): the normalised index with IndexError, a slice removed as `xs[i:j] = []`; an extended slice is reported as not encoded |
| `gen.send(v)` into a started generator whose yield is used as a value (`x = yield 1`): the eager generator model computed the yields with None there, so the values after the send were wrong (`r != 10` proven) | 6.2.9, PEP 342 | **false proof** (also at 43e67a737c5; generator battery of 20 programs: 1 before) | CLOSED 2026-12-29 by failing closed: such a send is reported as not encoded when a generator of the program uses a yield's value (`generator-send-value-not-encoded`; `gen-send-prime-nofp` now expects that report and still no TypeError). OPEN: generator frames that resume with the sent value (task 7) |
| A list of lambdas called through its elements (`fs = [lambda: i for i in range(3)]; [f() for f in fs]`) stops symbolic execution with "assignment to 'symbol' not handled" (no verdict), also at 43e67a737c5 | 4.2.2, 6.14 | crash (no verdict) | CLOSED 2026-12-29 by failing closed: an assignment to a code-typed symbol is reported as not encoded (fail_closed_function_value_stores, `function-value-in-variable-not-encoded`). OPEN: function values in variables and containers need the CLOSURE value of the fat-closure plan |
| `str.format` folded its own way: the spec of a str argument and every conversion were ignored (`"{:>5}".format("a")` was "a"), `{0[1]}` read the list, `"{}".format([1, 2])` a number | library str.format, Format String Syntax | **false proofs** (also at 43e67a737c5; string battery of 20 programs: 1, 3 at 43e67a737c5) | CLOSED 2026-12-30 (`str-format-replacement-fields`): convert_str_format lowers a constant template as the f-string with a field `{arg!conv:spec}` per replacement field (the accessors applied to the argument), the arguments evaluated once each in order; malformed templates raise ValueError, missing arguments IndexError or KeyError. OPEN: a non-constant spec (`{:{w}}`), grouping (`{:,}`), float presentations with a width (`{:>6.2f}`), an instance's attribute (`{0.v}`) and `*args`/`**kwargs` give some str; format_map is not lowered |
| f-strings: the conversion (a number in the AST) was read as absent, so `!r` and `!a` were dropped; fields after one the model does not track were not evaluated (their exceptions lost); a non-ASCII str was formatted by bytes | 2.4.3 | **false proofs** (also at 43e67a737c5) | CLOSED 2026-12-30 (`fstring-conversions-and-fields`): format_conversion (str, repr, ascii of strs, ints, bools, None, float constants; repr() and ascii() use it), every field evaluated once up front, code-point widths. OPEN: the repr of a non-ASCII str, of containers and of instances is some str; a symbolic str that may hold non-ASCII characters formatted with a width or precision is some str under refined strings (their lengths count bytes); %-formatting (convert_percent_format) is a separate lowering |
| `is` of built-in values was value equality after a cast: `1 is True`, `0 is False`, `2.0 is 2` held, and two equal ints or strs computed apart (`int("1000")`, `"ab".upper().lower()`) were one object | 6.10.3, 3.1 | **false proofs** (also at 43e67a737c5) | CLOSED 2026-12-30 (`identity-of-builtin-values`): scalar_identity: two types are two objects, the bools are two objects, the same expression is one object, CPython's one object per int in [-5, 256] and object() sentinels; other equal values give some value. OPEN: `y = x; y is x` of strs and large ints is some value (the model has no identity of immutable values through bindings); `intrinsic-is-scalar-knownbug` (two distinct large ints) stays open |
| A dict view bound to a name (`k = d.keys()`) was a copy: changes of d after it were not seen (`len(k)` stayed 1) | library dict views | **false proof** (also at 43e67a737c5; dict and iteration battery of 20 programs: 3 before) | CLOSED 2026-12-30 by failing closed (`dict-view-kept-change-not-encoded`): a view kept beyond its expression (bound, stored, returned, passed on, wrapped in an iterator) makes the changes of its dict reported (the floor of infer_container_element_classes); a view used up at once is exact. OPEN: live views (the view refers to its dict and is read at use), which would make the kept views exact |
| Sets: a set comprehension of small ints stored its element count in the bitmap's offset (`{x for x in [1, 1]}` held 2); a set held as a list was boxed with the list tag (`isinstance(t[0], set)` False, `(s,) == ({1},)` False) and lost its set kind once stored in a list (rebuild_list_as_pv dropped the marks) | 3.2, 6.2.6 | **false proofs** (also at 43e67a737c5) | CLOSED 2026-12-30 (`set-kind-kept-when-boxed`, `set-of-strs-boxed-not-encoded`): offset 0; a set of ints in [0, 64) at run time boxed as a bitmap set, another set boxed is not encoded; the marks kept by the rebuild; len() of a boxed set counts its bits. OPEN: a SET-tagged value of a set held as a list (task 7, sets on the heap) so that sets of strs can be boxed; two boxed sets compare by identity or some value; the offset field of the bitmap is always 0 |
| `map(str, xs)`, `map(int, xs)` and other callables that are not program functions gave some list of the iterable's element type (`list(map(str, [1, 2])) != ["1", "2"]`) | library map, filter | **false proofs** (also at 43e67a737c5) | CLOSED 2026-12-30 (`map-filter-pure-callables`): a pure built-in, a lambda calling none, or None (filter) with one iterable is the list comprehension; other callables give values of any type. OPEN: map and filter of program functions are eager, so the order of their calls and a consumer's effects (`for x in map(f, xs)`) differs when both have effects; several iterables give some list |
| Slicing a runtime-typed list by runtime-typed bounds (`f(xs)[f(1):f(3)]` with a polymorphic f) raises a spurious exception; round(), a subscript and an f-string of runtime-typed values are unknown | 6.3.2, 6.3.3 | spurious failure; imprecision | OPEN |
| A built-in call with one effectful positional argument is lowered as before, the argument converted where the lowering reads it (some lowerings read the call node itself: `tuple(h(xs))` of a temporary was unknown); a call with a display or comprehension argument holding a call is not pre-evaluated (its lowering decomposes the display) | 6.3.4 | residual order risk | OPEN: the lowerings that inspect an argument's AST (16.2 note (j)) |
| **Type objects are held as ints** (class ids near 2^62: `type(x)`, a class name, a variable holding either): they compare by identity correctly, but a type object is not a value kind of its own: `isinstance(type(c), type)`, `type(c)()` (instantiation through a type object), `type(d).__mro__`, a type object stored in a container next to ints, hash/str of a type in a tagged slot, are unknown or treated as ints | 3.1, 3.2 (type objects) | imprecision; an int equal to a class id would compare equal to the class (only ints near 2^62) | OPEN: a TYPE tag of python_value with the class id as payload (16.2 note (h)) |
| **The conversion depended on the order in which strings were interned**: two passes over all converted bodies (`finalise_slot_types`, the exception sequencing) iterated the symbol table, an `unordered_map` hashed by interning number, and create numbered temporaries; the sibling-alias havocs iterated an `irep_idt`-keyed map | – | nondeterminism across unrelated changes: interning 5000 unrelated strings changed mut_false's program (2 lines, which conversion's temporaries a library method kept), formula 4.94 M vs 5.18 M variables, MiniSat 129 s vs 63 s | CLOSED (2026-12-03): the three iterations go in name order (`sort_by_name`); with 5000 extra strings no harness program and no regression/python program changes. A survey of the other loops over `irep_idt`-keyed containers found none that emit code in that order |
| Lists whose elements have no single known category (an element of unknown category, mixed categories without a store into an existing object) keep one representation per slot: copies remain at the boundaries between their slots | 3.1 | the false proofs above, for such lists | PLANNED: hold every list of a class with a field, name and parameter by pointer regardless of element type, giving the class `list[python_value]` elements when the category is not known (cost to measure) |
| `str(xs)` of a list (`str([0]) == "[0]"`) is not modelled precisely | 6.9 (`repr` of a list) | false alarm (pre-existing) | OPEN |
| **Bare `dict` parameters**: `def ident(d: dict) -> dict` copies a `dict[str, int]` argument; `both(a, a)` sees two dicts; a dict stored into a field is a copy | 3.1 | **false proofs** | CLOSED (2026-12-02): the element inference also collects key categories; a dict parameter whose dicts have keys of one category and values of one category gets that type, and dicts shared through fields are held by pointer like lists (tagged values when the values have two types); `dict-param-key-value-types-from-aliases`, `dict-shared-through-fields` |
| A dict whose keys get a second type through an alias (`d[3] = "s"` into a dict with str keys) | 3.2 | the model bound `value of another type in a slot of a scalar type` (sound, imprecise) | OPEN: widen the keys as the values are widened (the dict by-reference plan notes the cost of tagged keys) |
| **Facts about a container passed by reference to a method were not all forgotten**: the method-call path erased the literal contents but not the keys known present, so `"b" in m` folded to False after `c.put(m, "b", 2)` | 3.1 | **false proof** (`"b" not in m`) | CLOSED (2026-12-02): `forget_container_value`, one list of the facts a mutation through another reference falsifies, used by the free-function, method and write-back paths and by the by-reference argument lowering; `container-facts-after-method-mutation` |
| Other sites still erase their own subsets of the value facts (the extraction-alias write-backs, the augmented assignment, the rebinding of a name) | – | defect class (pattern (b)) | PLANNED: a registry of value facts, each with its rules for a rebinding, a mutation through another reference, a branch join and a loop |
| **Local aliases through a conditional expression**: `x = l if c else []` bound a copy (a mutation through `x` missed `l`) | 3.1, 6.13 | **false proof** (`len(a) == 1` verified) | CLOSED (2026-12-02): a name bound to a conditional expression with an arm that is a slot is held by pointer (the pointer of the arm taken; a display arm allocates); `list-alias-conditional-expression` |
| **Local aliases through a tuple target, and of a name holding a pointer**: `b, c = a, 1` built a tuple of copies; `m = l` with l a list or dict parameter (or a name of a class held by pointer) copied the object | 3.1, 7.2 | **false proofs** (present at 43e67a737c5) | CLOSED (2026-12-03): a name bound to a name holding a pointer copies the pointer; an element-wise tuple assignment whose elements read no target and have no side effect is converted as one assignment per target; `alias-of-reference-and-tuple-targets` |
| `for x, y in [(a, b)]:` bound x to a copy of a: a tuple stored its list elements by value (`t = (a, 1); t[0].append(2)`, `x, y = t`, `[(a, 1)]`, `for w in (a,)`, `return (l, 1)`) | 3.1, 7.2 | **false proofs** (present at 43e67a737c5) | CLOSED (2026-12-03): a tuple display is a holder of its elements in the element inference (bound to a slot, returned, an element of a display, a loop's iterable or an argument: an anonymous holder of kind tuple); a list stored in one is held by pointer at every slot of its class and `convert_tuple` stores the pointer (`escaped_heap_object`); `tuple-holds-shared-list`. A dict stored in a tuple stays a copy (as for list holders) |
| A tuple boxed as a tagged value (TUPLE tag, `__class_ptr` to a struct whose type is not recorded) could not be read: `t[0]`, `t == (5, 1)`, `x, y = t`, truthiness and iteration gave some value (`ps.append((a, 1)); ps[0][0]`, a tuple passed to a `t: tuple` parameter, `t = f(5)` with `-> tuple`) | 6.10, 7.2 | false alarms (present at 43e67a737c5) | CLOSED (2026-12-04): every tuple is boxed in one layout, a list[python_value] in the list slot (`box_tuple`); subscripts, `len`, truthiness, membership, iteration, unpacking (assignments and for loops, ValueError on another length, TypeError for a number or None), comparison with a display and between tuples of different element types, and a read into a typed tuple slot (`unbox_tuple`) decode it. This replaced `returned_tuple_type` and its signature field. Cost: `Counter._count` (library) now reads a tagged key into its `dict[tuple[int, int], int]` precisely (it was some tuple): mut_false 4423604 -> 5065915 variables, 1p1lo_tight 5754741 -> 6079749 (solver 299 -> 319 s); verdicts unchanged; `boxed-tuple-is-readable` |
| Builtins over an iterable decoded only a list struct: `sum`, `sorted`, `any`, `all`, `set`, `enumerate`, `zip` of a tuple and most builtins of a tagged list or tuple gave some value; `sum(h(5))` of a tagged int did not raise TypeError | 6.3.4 | false alarms and a **false proof** (present at 43e67a737c5) | CLOSED (2026-12-04, `b22a4ca9d5a`): `iterable_view` gives the handlers a list where the call's iterated arguments are converted (a tuple; a tagged list or tuple through the list slot; some list for another iterable; TypeError for a number); `builtins-read-any-sequence`. OPEN: `tuple()`, `enumerate` and `zip` of a tagged list or tuple still give some value (their handlers fold only constant lists) |
| **`set()` of an argument it did not expand was the empty set** (`set((3, 1, 2)) != {1, 2, 3}` verified), and a set of small ints (a bitmap) and a set held in a list had no `==` (`set(xs) != {1, 3}` verified for tagged xs) | 3.2, 4.10 | **false proofs** (present at 43e67a737c5) | CLOSED (2026-12-04, `9b3663f2f0a`): such a set is some set; `bitmap_set_equals_list_set`; `set-equality-across-representations`. Pattern (e): two representations of a set, each operation choosing by the operands' types |
| **A list of tagged values compared with a list of lists or tuples was unequal** (the never-equal path of the element-type bridge): `out != [[], [0], [0, 1]]` verified for lists appended in a loop | 6.10.1 | **false proofs** (present at 43e67a737c5) | CLOSED (2026-12-04, `7bfbf52a9ce`): the elements are compared as tagged values; `list-of-tagged-values-equals-display` |
| Comprehensions with a tuple target (`[k for k, v in d.items()]`, over `enumerate`, `zip`, a list of tuples), over a tuple, or with a comprehension as element were not encoded, left the target names unbound, or gave some list | 6.2.4 | false alarms (present at 43e67a737c5) | CLOSED (2026-12-04, `9d11dea264d`) outside `--python-smt-containers`: `comprehension_as_loop` converts them as the for statements that build them, targets renamed into the comprehension's scope; `comprehension-as-loop`. Not for a generator expression whose element calls something (it may be consumed lazily) nor in a class body |
| A for statement's target other than a name or a tuple of names (`for (a, b), c in ps`, `for self.x in xs`, `for xs[0] in ys`) was skipped (names kept their old values) or the loop was not encoded | 7.2, 8.3 | **false proofs** (present at 43e67a737c5) | CLOSED (2026-12-04, `c433405ccf8`): bound by an assignment from a fresh loop variable; `for-target-is-assigned` |
| `a, *b, c = t` of a tuple was not encoded | 7.2 | false alarm (present at 43e67a737c5) | CLOSED (2026-12-04, `53783871694`): unpacked as the list of its elements (`tuple_as_list`); `starred-unpack-of-tuple` |
| **A for loop over a tuple that is not a display or a tracked tuple (a parameter, a call's result) ran its body at most once** (the unsupported-iterable lowering) | 8.3 | **false proof** (present at 43e67a737c5) | CLOSED (2026-12-04, `97d1fecb758`): iterated as its list; the unsupported-iterable lowering runs the body any number of times; `for-over-any-tuple` |
| A comprehension over a tuple-typed parameter or a call returning a tuple was not encoded (or, over a parameter, ran at most once) | 6.2.4 | false alarm and **false proof** (present at 43e67a737c5) | CLOSED (2026-12-04, `3a529637236`): a comprehension whose lowering gives nothing is converted as its loops; `comprehension-fallback-is-loop`. OPEN: a comprehension over `range()` of a non-constant bound keeps its previous lowering (a nested one is some list), since its loop would need an unwinding bound |
| `for i, (a, b) in enumerate(ps):` (a nested target) was reported as not encoded | 7.2, 8.3 | false alarm (present at 43e67a737c5) | CLOSED (2026-12-04, `c433405ccf8`, the for target assigned) |
| **`x, y = f(5)` with f returning a tagged value (`-> tuple`) did not call f**: the targets were bound from the tuple display of f's return statement (`function_returned_literal`), which reads f's parameters outside the call, so f's side effects and assertions were skipped | 7.2 | **false proof** (present at 43e67a737c5) | CLOSED (2026-12-03): the value is evaluated into a temporary first; when f has one return statement building a tuple of type T, the targets are read through the box (`returned_tuple_type`; T is part of the signature a caller is converted against, so a caller converted against an older T is converted again), otherwise they get some value; `unpack-tagged-call-result`, `limit-tuple-return` (was KNOWNBUG) |
| **`==` of two tagged lists, tuples, dicts, sets, instances or complex numbers compared their int payloads** (0 for each): `f(5) == f(7)` of two returned tuples verified | 6.10.1 | **false proof** (introduced by `ec0c41b2db4`, which compared tagged values with `value_equal`) | CLOSED (2026-12-03): `value_equal` has a case per tag: the same object is equal (an instance only when neither class defines `__eq__`), otherwise the result is open; closures by identity; `tagged-equality-of-containers`. Costs h1 0.7 % more variables (keys compared while h1 builds a `collections.Counter` of tagged values) |
| Two distinct tagged lists or tuples with equal elements are not proved equal, nor two with different elements unequal (`g([1]) == g([1])` with g's parameter tagged; `f(5) != f(7)` of returned tuples) | 6.10.1 | false alarms (as at 43e67a737c5; `ec0c41b2db4` made any two equal) | OPEN. A list or tuple built at the comparison (a display) is compared element by element (2026-12-04). For two whose tags are known only at run time, comparing all elements in `value_equal` made h1's formula 88 % larger (638842 -> 1203506 variables; the keys compared while h1 builds a `collections.Counter` of tagged values), comparing the first two 12 %, and the same comparison as a statement guarded by the tags gained nothing (the tags are symbolic in symex too). Pattern (a): the elements' types are not known |
| **`==` and `!=` of instances without `__eq__` compared their fields**: two objects with equal fields were equal | 3.3.1, 6.10.1 | **false proof** (present at 43e67a737c5) | CLOSED (2026-12-03): identity of `is` (`default_instance_equality`, `instance_identity`); `instance-equality-is-identity`. `custom-dunders` asserted `Plain(5) == Plain(5)`, which fails in CPython; corrected |
| `def f(x): return x` called with an instance returned 0: the return type of an unannotated function returning a value the inference does not recognise was a guessed int, and later returns were converted to the first one's type (`f(C()) != f(C())` verified for a class without fields; a str returned after a list became a list) | 3.2, 6.3.4 | **false proof** and false alarms (present at 43e67a737c5) | CLOSED (2026-12-04): a guessed type is a placeholder decided by the first returned value converted; a later value no slot of that type holds makes the result tagged (`widened_return_functions`) and the definition is converted again (`self_stale_roots`); `unannotated-return-is-the-returned-value` |
| Identity through a tagged result or parameter: `ident(a) is a` with `a` a module-level instance, `same(E()) != same(E())` when `same` also receives instances of another class (its parameter is tagged) | 3.1, 6.10.3 | false alarms (present at 43e67a737c5) | OPEN: an instance held by value is boxed by copy (`wrap_value`), so two boxes of one object differ and identity through boxes is open; the instance reference semantics plan (instances held by pointer) removes the copies |
| mut_false's solver time (57 s at `81e658b1f80`, 130 s at HEAD) | – | cost | CLOSED as measurement noise (2026-12-03): the verdict is FAILED, so MiniSat searches for a model, and the time varies with the formula's shape. With five variants of the harness that append unused module assignments, `81e658b1f80` took 59-131 s (mean 89) and HEAD 93-133 s (mean 112). Harness comparisons of such verdicts need several perturbed variants |
| **Functions of imported user modules are not seen by the element inference** (they are converted at import, before it runs): their bare-list parameters keep the copy; one harness passes lists to such functions, and the write-back tag check adds 1.7% variables there | 3.1 | cost; the residual copy semantics above | PLANNED: run the inference over the main and imported modules before any of them is converted. Imports are converted when the main module's import statement is processed (`process_imported_module`), before pass 0.28 and the inference, so the inference has to move ahead of import processing and run over every module's AST (without the call-site parameter inference of pass 0.28, which comes later) |
| `"s" * x` with x an int parameter compares unequal to `"s"` for x = 1 | 6.7 | false alarm (pre-existing at `43e67a737c5`) | OPEN |
| The write-back of a by-reference copy runs after the whole statement: a read of the caller's list later in the same statement (`f(a) + len(a)`) sees the elements before the call | 6.3.4 (evaluation order) | wrong value (pre-existing) | OPEN; disappears for lists the narrowing passes by pointer |
| `object()` identities are ints from a reserved range (`python_object_identity_base()`, -2**62 + 16 + site) | 3.1: an object is not an int; `object() == n` is False for every int n | in-band: `object()` compares equal to the int of the same value, and `isinstance(object(), int)` is true; one call site executed repeatedly (in a loop, or in a function called twice) gives one identity, so `mk() is not mk()` fails | PLANNED: `object` as an ordinary class (like the built-in exception classes since `2e93e63c816`): `object()` allocates an instance; `is` compares pointers, `==` defaults to identity |
| `__exit__(self, exc_type, exc_val, exc_tb)` receives nondet arguments | 8.5: the exception's type, value and traceback, or three `None` on a normal exit | any `__exit__` that inspects its arguments is imprecise; `contextlib.suppress` returns a nondet bool, so `with suppress(ValueError): raise ValueError()` reports an uncaught exception (sound: both outcomes are explored, so this is a false alarm, not a false proof) | PLANNED: pass the active exception's class object (exception classes are ordinary classes) and `__exception_value`, or `None` when no exception is active; then `suppress.__exit__` is `exc_type is not None and issubclass(exc_type, self._exceptions)` |
| Generator body runs at creation (eager list model) | 6.2.9: the body runs when the generator is asked for an element | wrong verdict on state read between creation and consumption (item 07, pinned `gen-body-not-run-at-creation-knownbug`) | PARTIAL: `for v in G(...)` is fused (G's body inlined at the loop, with PEP 479; CORE `gen-for-body-*`, `gen-for-stopiteration-pep479`); all 6 `for` statements over a generator call in the pre-existing suite are fused; the user harnesses have no generators. PLANNED: a frame/resume lowering for `g = G(...)`, `next()`, comprehensions and generators passed around (spike `spike/resumable-gen`: each resume re-enters the generator's loops, 7.5x the symex steps of the eager model on a filtering generator), which also covers `try`/`with` around a yield; PEP 479 there too (the eager model does not convert StopIteration) |

Found while testing the fused generator loops (2026-11-30, all present at
`43e67a737c5` already):

| Item | PLR | Current behaviour | Status / plan |
|---|---|---|---|
| A tuple appended to a list was read back as some value: `xs = []; xs.append((1, 2)); xs[0] == (1, 2)` failed, and so did `==` of such a list with a display | 5.3, 6.10.1 | false alarm (the element was boxed through `__class_ptr`, and the subscript and `==` did not unbox it) | CLOSED (2026-12-04) by the one box layout for tuples (`box_tuple`, `56802957b98`) |
| UnboundLocalError is a property (`python-unbound-local`), not an exception: `except NameError` does not catch it | 4.2.2, 8.4: UnboundLocalError is a subclass of NameError and catchable | false alarm when a program catches it (rare) | NO PLAN YET: raise it as an exception of class UnboundLocalError, keeping the property only for uncaught ones |
| A recursive generator (`for v in countdown(n - 1): yield v`) gives wrong elements under the eager model | 6.2.9 | wrong verdict (the fused lowering does not inline recursively) | PLANNED with the frame/resume lowering (row 5 above) |

Found 2026-11-30 (evening), all present at `43e67a737c5`; the user
harnesses contain none of these shapes:

| Item | PLR | Current behaviour | Status / plan |
|---|---|---|---|
| **int and float joined by conversion.** A float stored into a slot that holds ints was truncated: `x = 1; x = 2.5` gave 2, `t = 0; t += 0.5` gave 0, `x = 1 if c else 2.5` gave 2, `xs = [1]; xs.append(1.5)` stored 1; a bool joined with an int lost its type | 6.1, 3.2: int, float and bool are distinct types | **false proofs** (pre-existing) | CLOSED (2026-11-30): a conditional expression with branches of two numeric types is tagged; a name bound to two of int, float, bool (constants, `/`, calls of functions with known return types, parameters, loops over typed lists) is tagged (`collect_tagged_rebound_names`); the element inference treats int, float and bool as distinct; an augmented assignment computes `x op v` by the operator's lowering before storing; a float that still reaches an int or bool slot reports the model bound (`coerce_to_typed_slot`), as does a float argument for an int-annotated parameter (annotation distrust). An int stored into a float slot (`x: float = 0`, `def f() -> float: return 2`) became a float: closed 2026-12-03 (`02f9b5f98ba`, below) (CORE `numeric-join-keeps-type`) |
| **Arithmetic on tagged values read the int field whatever the tag** (`x + 4` with x a tagged float) | 6.1, 6.7 | **false proofs**: 45 of 147 negated probes verified (`/tmp/x14/ar`) | CLOSED (2026-11-30): `tagged_arithmetic`, one choke point for + - * / // % ** with a tagged operand: the scalar lowering per view (int, which includes bool, and float), selected by the tags, its checks guarded by the view; 0 of the 147 negated probes verify (CORE `tagged-arithmetic-dispatch`) |
| **`**` with a symbolic or float exponent.** `2 ** n` with n > 16 was 1.0; `x ** 0.5` a constant; `2 ** 3` with a symbolic exponent a float | 6.5 | **false proofs** (pre-existing) | CLOSED (2026-11-30) for the false proofs: `symbolic_power` computes an int exponent by square-and-multiply over 6 bits (exact; |b| <= 1 for any exponent; e >= 64 the overflow bound) with a tagged result (int for e >= 0, float for e < 0), and a float power as some double, exact where IEEE 754 fixes it (exponent 0 or 1, base 0 or 1, 1/2^k), with model bounds for complex results and for magnitudes beyond [2^-15, 2^15] or |e| > 64 (CORE `power-symbolic-operands`). OPEN: (a) the value of a float power is unconstrained otherwise (a sound over-approximation; `0.5 ** 2 == 0.25` is not proved; LOGGED 2026-12-18 as `float-power-symbolic-value-knownbug`: `x ** y` of symbolic 4.0 and 0.5, 3.0 and 2.0; the latter was proven at 43e67a737c5, where the negation of the former was proven too); (b) CLOSED 2026-12-03: `**` with a constant int exponent and a float base was lowered by repeated multiplication, which differs from CPython's pow in the last bit for 26-60 % of operands with exponents 3-5 (glibc 2.39), a false proof (`x ** 9 != <pow result>` verified for `x = -4.898619485211566`); it now goes to `symbolic_power`, which brackets a constant exponent 2..64 between the products rounded downward and upward at every step (model assumption: pow within one ULP, glibc documents 0.54); `float-power-constant-exponent`. A negative constant exponent of a float base is still unconstrained (imprecision) |
| `v in (a, b)` with a tagged `v` aborted the converter (invariant `can_cast_type<array_typet>`): the membership unwrap read a tuple's second component as an element array | 6.10.2 | crash (pre-existing at `43e67a737c5`), found on a 700-line analysis script | CLOSED (2026-11-30): a tuple's common component type is used, or none (CORE `membership-tagged-in-tuple`) |
| **Self-referencing struct assignment in symex (CBMC core).** `t = (struct S){t.b, t.a}` gave {2, 2}: `assign_symbol`'s whole-struct shortcut assigns components one by one | – (C semantics) | **false proof** in C and in every front end (pre-existing since a1deabec382, 2019) | CLOSED (2026-11-30, `783ddf17db5`, CORE `regression/cbmc/struct-literal-reads-assigned-object`); a defect report for upstream CBMC can use that test |
| **SMT2: negative constant Int cast to a bit-vector (CBMC core)** printed as `(_ bv-1 64)` | – | solver error with `--z3`/`--smt2` (pre-existing): `x = -1; float(x)` under `--python-unbounded-ints --z3` | CLOSED (2026-11-30, `b9f150ea402`, CORE `regression/cbmc/smt2-negative-integer-constant-cast`) |
| **`==` of two tagged values compared their bits**: under `--python-unbounded-ints` two equal ints (different handles) were unequal | 6.10.1 | false alarms (pre-existing) | CLOSED (2026-11-30): `value_equal` (CORE `tagged-arithmetic-dispatch`, `unbounded-ints-float-boundary`) |
| **A tagged slot versioned on a str binding**: `_ = getenv(...); _ = sep` created a typed str version, so a later float was stored into a bool version | 3.1 | a model bound or truncation (pre-existing) | CLOSED (2026-11-30): a str or number stored into a tagged slot is wrapped |
| **A tagged index read the int field whatever the tag**: `xs[i]` with `i = True` indexed element 0, a float index raised no TypeError, `s[i]` reported a type error, `t[i]` on a tuple aborted the converter | 6.3.2 | **false proofs**, a false alarm and a crash (pre-existing) | CLOSED (2026-11-30): `tagged_int_value` (int or bool value, TypeError otherwise) for every sequence subscript and subscript store (CORE `tagged-index`). A symbolic tuple index stays some value of the tuple's element types (imprecision) |
| `str(x)` of a tagged float was some string; `str()` of a bool folded to a constant printed "1" | 6.1 | false alarm; false proof for the bool | CLOSED (2026-12-03, `f5f42fc169f`): `python_value_to_str` has a FLOAT case (`string_of_float`, shared with `str()` of a float); a bool prints True/False |
| Tag-dispatched arithmetic on an unannotated parameter whose arguments are always ints: one harness function (`(w & m) >> (k + 1)`) now carries a float view and a TypeError check for `k + 1`; MiniSat time of that harness 86 s -> 134 s at a 2% smaller formula (2026-11-30, `pairs_m8.tsv`) | – | cost only | PLANNED: infer the parameter's type from its arguments when they are results of a function whose converted return type is int (today only constants, int-typed names and arithmetic-returning functions are used); annotating the parameter removes the cost |
| Two always-true checks in the library's `Counter._count` (`value of another type in a slot of a scalar type` under `isinstance(x, int)`) add 56 VCCs to a harness | – | cost only | PLANNED: fold the guard when the stored value's tag is decided by an enclosing isinstance |

### 16.2 Structural patterns

Measured on `cbmc-on-esbmc-python` at `8fdad1af00b` (`src/python`).

**(a) A slot's type is the type of its first binding, patched afterwards.**
The type of a local, field, parameter, return or element is fixed when the
converter first sees a value for it; later bindings of other types are
reconciled by re-versioning the symbol (8 sites using `version_counters`),
by pre-scans that override the type (empty-list element types, nested
empty-list inner types, empty-dict types, annotation distrust
`violated_annotation_params`, unannotated-parameter inference
`inferred_param_types`, `none_rebound_names`, Pass-0 global types) and by
coercions at every boundary (263 `safe_typecast` calls; 211 calls of the
`coerce_to_typed_slot` / `unwrap_value` / `wrap_value` / `coerce_element`
choke points). Items 01 and 03 and the slot-punning cluster of section 0
are faces of this: a binding the first-seen type cannot hold. The
whole-group fix is one inference pass before conversion: a type per slot,
joined over every binding of the slot (all assignments, call arguments,
returns, field stores and element stores, through aliases), with None and
mixed types joining to `python_value`. The converter then reads slot types
from it instead of deciding them on the fly. Credible because each of the
existing pre-scans is a partial instance of it; the risk is precision (a
join that widens a hot slot to `python_value` costs symex steps, 3-6x on
the `list[object]` probes of item 01) and the conversion order (callee
bodies are converted before some call sites are seen). First step: the
container element case (16.1, rows 1-2), measured on the harnesses before
any wider use.

Progress (2026-12-01): the container element inference decides the type of
list parameters whose annotation does not fix one (16.1, the bare `list`
rows). This needed it to follow every binding form PLR 4.2.2 and 6.3.4
allow (free names in functions, nested functions, lambdas, keyword and
starred arguments, tuple and for targets), which also closed three false
proofs of the widening it already did. The copies that remain between list
representations (fields, method returns, dict parameters, imported
modules, boxed lists) are the same group: each is a boundary between two
slots of one alias class that the converter typed separately. The
remaining steps give every member of a class the class's type and hold
lists by pointer across the boundary. On 2026-12-02 the classes with a field
or a returned parameter were moved to pointers at every slot (the
reference model instances already use), which closed the field and
method-return channels; classes without one category of elements still
copy (16.1).

**(g) Each body is converted once, against the definitions that exist
then (2026-12-02).** The converter converts definitions in a fixed order
(classes, function signatures, function bodies, module statements) and
a call is lowered against the callee's symbol as it is at that moment. A
method converted before any function, a call before its callee's
definition, a callee whose return type changes during its own
conversion: each is the same defect, a body converted against a
signature that changed afterwards. Whole-group fix: record the
signatures each body depended on and convert again the bodies whose
dependencies changed, until nothing changes (landed; 16.1). The cleaner
form computes every signature before any body (the planned signature
function); the recorded dependencies then check it.

**(b), an instance (2026-12-02).** Ten sites erase "the facts about this
container" by hand, each a different subset of the eight value-fact maps;
the method-call path missed the keys known present (a false proof, 16.1).
`forget_container_value` now lists them once for a mutation through
another reference.

**(e) and (d), more instances (2026-12-03).** `math.sqrt` had two call
paths with different models (one vacuous); `min`/`max` have at least six
lowerings (constant list, constant tuple, constant strings, runtime
reduction, variadic, two-argument fallback), each with its own numeric
promotion. For builtins, `tagged_builtin_dispatch` is a choke point of the
`tagged_arithmetic` kind: it converts the arguments once and lowers the
builtin per runtime type through `preconverted_values`, so a builtin's
typed lowering serves its tagged arguments too; seven builtins use it.
Extending it to every builtin that reads a number or a str is the
whole-group step for the builtins.

**(g), the module's statements (2026-12-05, later).** The re-conversion
of stale bodies covered functions and methods; the main module's
statements were converted once, and the definitions converted after
them (bodies reading globals unresolved in 1c) were not followed by
another round of stale callers. Both are now repeated until no recorded
callee signature changed (three rounds at most). With this, every body
of the main module is converted against the final signatures; the
remaining order dependence is in imported modules' statements (converted
at import) and in special-method dispatch sites, which do not record the
callee's signature.

**The converse: checks only the tagged representation has (2026-12-08).**
Narrowing tagged values to their types (16.3, stage 1) showed checks
that exist for one representation only: the call-argument TypeError for
an annotated scalar parameter and the catchable TypeError of iterating a
non-iterable were emitted for tagged values, not for typed ones. Each
check should be decided by the value's Python type, statically for a
typed value and by the tag for a tagged one, at one place; the two fixed
(`54d39d86ca4`, `a3fb8995844`) follow `unhashable_condition`. Running the
suite with annotations for every test is the search for the rest: each
difference between a narrowed and an unnarrowed program is a check of
this kind, or a converter model that differs from CPython (the
constructor defaults).

**A check written for static types misses tagged values (2026-12-06).**
The by-reference work makes more values tagged (elements of lists,
components of tuples, results of unannotated functions), and each
check that decides by `x.type()` then stops deciding: hashability (nine
sites), bytes(), the membership equality guard, the str slot
conversion, nested unpacking. Each was fixed at a choke point that
reads the tag (`unhashable_condition`, `coerce_element`,
`python_eq_is_structural(t, true)`), not per caller; the nested
unpacking was replaced by the desugaring that reuses the one-level
paths. The remaining instances found are rows of 16.1 (dict(pairs),
lookups that convert instead of comparing). A value that is tagged
should be read through one decoder per question (is it hashable, what
is its sequence, does it equal this): the decoders now exist for the
first and the last; the sequence decoder (`iterable_view`) covers the
iterating builtins but not bytes() or the other single-argument
builtins.

Two costs learned: reading a tagged tuple's elements through its box
pointer makes symex dereference a pointer with many targets at each
check (a harness's solver time doubled), so facts about an immutable
value are recorded in the box when it is made; and code added to the
statement block after expressions were converted runs after the
statement's pending checks, so temporaries made in the block must
have their dependent checks moved after them.

**(a), containers inside containers (2026-12-05, later).** After the
holder rule, the by-value representation remains for lists the
inference does not follow and for the elements of containers held by
value. `e0cb4723da8` makes the lists and dicts held by a list references
whatever their names; dicts holding lists read through methods are
references since `ea5d2f11858`. A dict holding lists read only by
subscript, and a tuple holding a list, are references through the
holder rules (named elements) or still copies (displays stored directly);
none of the four harnesses' programs changed under these rules.

**(a), the heap rule was a list of aliasing patterns (2026-12-05).** A
list class was held by pointer when the element inference recognised a
pattern by which two live holders share it: a field and a name, parameter
or return; a return and a parameter; a return and a module name (added by
`8b5499ae455`); an element of a list, dict or tuple; a conditional alias.
Every pattern missing from the list was a false proof (by-value copies
miss mutations), as each one added this month was. `44aa3b9135d`
replaces the patterns with the principle: two holders (names, fields,
attributes, returns) make a class held by pointer, a parameter counting
only with a field or a return (it is the caller's object, passed by its
address). Measured against the harness programs: holding every followed
list by pointer cost 1p1lo_tight 14 % variables; counting parameters as
holders changed one function of two harnesses (a module list passed to a
function) and 7.5 % time; the rule as committed changes no harness
program. Still by value: lists of classes the pass does not follow
(unknown), the remaining unsound default of this group.

**Measurement: names change formulas (2026-12-05).** A second instance:
`91ba1c29b24` changed no harness program, but 1p1lo_tight's formula grew
5.4 % (5931775 -> 6253909 variables) and its time 400 -> 464 s, mut_false's
5.6 %, from the renumbering of temporaries (253 sites name temporaries
from global counters, so a change anywhere renumbers later ones). Cost
checks now compare harness programs with temporaries normalised. Open:
why CBMC's formula depends on symbol names (a candidate: the order of
string-refinement or array-theory work, by symbol interning order); a
naming discipline (temporaries numbered per function) would at least
confine the renumbering to the function a change touches.

**(e), equality (2026-12-05).** Element equality was implemented in at
least six places with different answers: struct equality (tuples, dicts,
and list slots beyond the length), `container_slot_equal` (membership,
index, count, set construction, key lookup), the list bridges of
`convert_compare`, `python_order_equal`, `python_value_structural_eq` and
`value_equal`. `container_slot_equal` is now the recursive definition and
tuples and dicts compare through it; the list paths of `convert_compare`
and the tagged-value comparisons remain separate (to be routed through it,
measuring the formula cost at each step, since a full element-wise
comparison of two tagged sequences costs 88 % on h1).

**A desugaring layer as an architectural direction.** Three fixes of this
round were the PLR's own definitions applied literally: a for target is
assigned (8.3), a comprehension is its loops (6.2.4), a boxed tuple is read
as the list of its elements. Rewriting such constructs into a smaller core
before conversion (or at conversion, as these do) makes every later fix to
the core apply to them; candidates are augmented assignment, `with`
(already lowered), unpacking assignments with starred targets, and
`dict.setdefault`/`get` (handled here by holding the values by reference).

**Measurement caveat (2026-12-04).** The harness formulas depend on the
names of temporaries: the commit `97d1fecb758` changed no harness program
but the numbering of its temporaries (string-comparison and character
temporaries created in another order), and the formulas of 1p1lo_tight
(6190928 -> 5931775 variables, 428 -> 405 s) and mut_false (-5 %) changed
with it. A formula difference between two builds is attributed to a
change only after the programs are compared with temporaries normalised;
the earlier attributions in this section (the Counter key read, the dict
holders, h1's comparisons) were made that way.

**(e), iteration (2026-12-04, later).** Iteration was implemented four
times: by the for statement (every iterable and target), by the
comprehension lowerings (a name over a list, range, dict or tagged
value), by each builtin handler (mostly lists), and by the closed forms of
`--python-smt-containers`. The builtins now receive one view of their
argument (`iterable_view`), and the comprehensions the specialised
lowerings do not take are converted as their for statements. Next step for
the group: the loop lowering as the default for every comprehension, the
specialised lowerings kept only as fast paths whose results are compared
on the suite and harnesses, and the builtin handlers rewritten over the
view. The same audit found two other duplicated representations giving
wrong answers where they meet: sets (bitmap and list-backed) and the
element-type bridge of list comparison.

**(b), an instance removed (2026-12-04).** `dict_runtime_value_overrides`
held the stored expression per constant key, so its value depended on the
symbols the expression read at the time of each later read, and every
mutation path of the dict had to erase it (stores to the dict itself did;
aliases and `update` did not). It existed to work around pattern (a), a
dict typed by its first store; typing such dicts from the element
inference made it unnecessary. Any value fact that stores an expression
over other symbols has this defect unless it is a snapshot (a temporary
assigned at the fact's creation); the registry of pattern (b) should
require that.

**(a) and (g), return types (2026-12-04).** An unannotated function's
return type was the inference's guess, refined by the first returned value
into a few types only, and later returns were converted to it: a case of
pattern (a). The guess is now a placeholder decided by the first returned
value, and a later value of another kind makes the result tagged, with the
definition converted again (`self_stale_roots` makes a type change in the
middle of a body's conversion safe, which the converter avoided until now).
The same mechanism could decide other slots whose types are guessed before
conversion (parameters inferred from call sites, the unannotated fixpoint
of sub-pass 1b.4) from the values the converted program binds to them.

**(b), (d) and (g), more instances (2026-12-03, later).** `value_equal`
read `__int_val` for six of its eleven tags: the false proof above. The
unpacking of a tagged call result had its own source for the value,
`function_returned_literal`, a fact about the callee's local names used at
the caller, beside the call itself (pattern (b)); it is replaced by a read
of the call's result. Return types are computed at five sites (free
functions and methods in `python_converter_defs.cpp`, imported module
functions, the unannotated fixpoint of sub-pass 1b.4 and the Pass 0.28
scalar returns), each with its own rules; a bare `tuple` annotation erases
the result to a tagged value at two of them. `returned_tuple_type`, a field
of the callee signature, is a stopgap of the one signature function of
pattern (g). The unreadable boxed tuple (16.1) is pattern (d) for
containers: a payload whose layout the tag does not determine.

**(e), more instances (2026-12-02).** The statement-level append and
insert emitters duplicated `try_list_method` (each had to be fixed for the
receiver evaluation), `is` and `is not` each had the list identity logic
(now one function), and a function's return type is decided in four
places (16.1).

**(b) Facts about a symbol's current value live in hand-maintained maps.**
Of 81 symbol-keyed members of `python_convertert`, 9 hold value facts that
are snapshotted at a branch, merged at the join, cleared for names a loop
assigns and cleared on a rebind (`string_constants`, `list_literals`,
`dict_literals`, `tuple_literals`, `float_constants`, `container_kinds`,
`alias_targets`, the SoA bindings, and since `8fdad1af00b`
`none_constants`); others that also describe a value (`list_min_lengths`,
`dict_guaranteed_keys`, `string_min_lengths`, `complex_literals`,
`extracted_container_alias`, `aliased_mutable_lists`, ...) are invalidated
at their own sites. A new fact map that misses one of the four events is a
false proof: `none_constants` missed the join and the loop until
`8fdad1af00b`. Probes of branch and loop rebinding for six of the others
found no wrong verdict (`/tmp/arch/p`), so this is a defect class, not a
known bug. Whole-group fix: one registry of value facts (a fact kind
declares its merge rule; snapshot, merge, loop and rebind invalidation
iterate the registry), so a fact kind cannot be added without them.
Credible and mechanical; its value is preventing the next instance.

**(b), the control-flow events (2026-12-15).** The registry proposed
above fixes which maps each event touches; the events themselves are
implemented per construct. `if`, `match` and `try` snapshot and join;
each of the twelve lowerings of `for` and the one of `while` decided on
its own whether to forget the facts about what the body changes before
the body, and none did after the loop. 26 loop programs gave 17 false
proofs at 43e67a737c5 (user report 17 among them): the general `for`
lowering and the set lowering kept the facts before the body, no loop
forgot them after it (zero iterations, a break), the else clause and the
`while` test saw the pre-loop facts, stores into a container did not
count as changes, and a `with` whose `__exit__` suppresses an exception
kept the facts of the body's end. Closed by one rule per event
(`e06a7b190d6`: forget_after_loop, the convert_for wrapper with
for_loop_unrolled_exactly; the with fix after it), but the class is the
same as (b): a new construct, or a new early exit, has to know the rule.
Whole-group direction: compute the value facts by the abstract
interpretation of 16.3 (which joins at every control-flow merge and
widens at loops by construction) instead of during conversion, so that
the converter reads facts at a program point and implements no joins.
Not started; it needs the analysis to track constant strings and
container literals, which it does not yet.

**(d), a native string in a container is an int (2026-12-15).** Under
`--python-smt-strings` a str held in a list, dict or tagged value is a
handle: a signedbv of 64 bits marked by the irep comment
`#python_string_handle`, which type equality ignores. 251 tests of
`ID_signedbv` in `src/python` see an int; 55 sites test for the handle.
Five orderings (sorted's fold and sort, list.sort through
python_order_compare, min/max's literal fold and reduction) ordered the
ids as ints, and a list typed `list[int]` first kept that type when its
string elements were inferred (the types compare equal), so its elements
were compared as ints: 7 false proofs among 35 string-container facts
(`sorting-strings-native`). Each site is fixed; the class remains for
every other `ID_signedbv` test. Whole-group candidate: a distinct type for
the handle (a struct tag around the bv64, or a bv of its own width), so
that an int test cannot match it, at the cost of the type-mismatch
ripples the comment flag was chosen to avoid (the note at
python_string_handle_type). Not started; measure first how many of the
251 tests a handle reaches.

**(e), attribute presence (2026-12-15).** "Does this object have this
attribute" was answered at six sites with six partial tables: hasattr
(builtin_protocol_attr, a struct-component lookup), callable, the read of
a numeric constant (a list of 13 names), of a str or set
(builtin_has_attribute, CPython 3.12's dir()), slots_read_forbidden,
plain_missing_attr_read; getattr was not modelled. 249 of 1680 cases gave
the wrong answer. attribute_presence is the one query now, three-valued
(present, absent, unknown) and fed by the parsing interpreter's dir().
The reads of class instances still use slots_read_forbidden and
plain_missing_attr_read (same answers in the definite cases); folding
them into the query is the next instance of this pattern, together with
the presence flags of 16.1.

**(e), method dispatch (2026-12-16).** A method call on a tagged receiver
had five partial dispatchers, each with its own list of method names and
its own idea of which runtime types to try (a split between an instance
and a container when a class defined the name, an unwrap for names one
container owns, a by-tag dispatch for names several containers share, a
str branch, the boxed-dict reads), plus a split of the statement form of
append and insert. dispatch_method_by_tag replaces them: for each runtime
type that has the method (dir() of the type, the `_builtin_attrs`
payload), the typed view of the receiver goes through the typed receivers'
call, so a tagged receiver and a typed one of the same runtime type share
one lowering. The same change exposed a second implementation of
**kwargs binding (the tagged path bound an empty dict, the typed one did
not) and a None-returning-method rule that each lowering answered
differently (builtin_method_result now). The argument binding of method
calls is still duplicated between the typed path and convert_user_call
(the call-binding row of user report 16).

**(e), method resolution by class (2026-12-16, later).** Which class's
method a call runs was decided at each call site from the receiver's
static type: only the explicit-call path looked at subclasses (direct
ones), the special-method sites (truthiness, comparisons, `in`, `len`,
subscripts, the binary operators) each looked up the static class's own
method, and super() looked at the next class only. Two mechanisms now
cover every site: dispatch_method_by_tag for tagged receivers and
dispatch_overridden_methods (a dispatcher per overridden method, which
every unmarked call goes through) for typed ones, with one resolution
(method_owner_groups) along class_mro. What remains per site is finding
the method of the static class along the MRO (the inherited-special-
method row of 16.1), which is one lookup to share as well.

**(e), per-call variables and the two body converters (2026-12-17).**
Whether a variable exists per call was decided where the function was
converted: convert_function_def declared its user locals, the method
path declared nothing, and the temporaries the lowerings create were not
declared anywhere, so the property "a recursive call does not overwrite
its caller's variables" held for one kind of variable in one kind of
function. A pass over the converted bodies (declare_function_locals)
decides it once for every symbol by the same rule (scope, single body,
no address taken). The duplicated body conversion (functions and
methods) is the larger instance of the same pattern; see the 16.1 row.

**(c) Each AST walker decides on its own whether to enter nested scopes.**
Of 38 recursive JSON walkers, 20 enter the bodies of nested functions,
classes, lambdas and comprehensions without a stop. A scan that collects
facts about one scope (its returns, its assigned names, its yields) then
sees the nested scope's: `infer_return_type_from_body` counted a nested
function's returns as the enclosing one's (fixed in `8fdad1af00b`). Probes
of the freshness and pointer-field return scans with nested defs found no
wrong verdict. Whole-group fix: one scope-aware traversal (visit the
statements and expressions of one scope; nested scopes are reported, not
entered) used by every per-scope scan. Credible; low risk; it removes the
per-walker stop lists.

**(d) Reading a tagged value's payload without its tag.** A tagged value
(python_value) is read as an int, float or bool in many places. The false
proofs closed on 2026-11-30 evening were all of this shape: arithmetic
(45 of 147 probes), stores into typed slots, indices, `float(x)`,
`==` of two tagged values (bitwise). After the fixes the reads go through
choke points (`tagged_arithmetic`, `tagged_int_value`,
`coerce_to_typed_slot` with its tag guard, `value_equal`,
`pv_numeric_equal`, `unwrap_value`), but 19 direct payload reads remain
outside them (`python_value_int/float/bool` in `try_builtin_call`,
`convert_compare`, `python_value_to_str`), and `unwrap_value` itself reads
the int field of a FLOAT for an int target. Three more instances were found on 2026-12-01: the write-back of a
by-reference copy read `__int_val` whatever the tag, a BOOL's `__int_val`
was never set (True read through an int slot was 0), and a boxed list
passed to a list parameter of a method was addressed through `__int_val`
(of a function, through `__class_ptr`). Whole-group fix: make the
payload accessors private to the choke points; every other site asks for
a typed view (`as_int`, `as_float`, `as_index`, `as_bool_value`) that
states what happens for each runtime type (convert, raise TypeError, or
report a model bound).

**(e) Two implementations of one operation.** The negative-index store
through a boxed list (`3bf0fcf6bfa`), the int/float augmented assignment,
the rebinding of a scalar local (`unwrap_value` instead of the slot
coercion) and the `==` of two tagged values each had a second
implementation beside a correct one. The fix each time was to route both
through one function. A survey of duplicated lowerings (stores into list
elements, comparisons, arithmetic) is the next step.

**(f) CBMC core.** Two defects below the front end were found by these
probes: the symex whole-struct shortcut (a false proof for every front
end since 2019) and an SMT2 literal. Python programs exercise symex
patterns (self-referencing struct assignments, Int-to-float casts) that the
C regression suite does not; the Python probes are worth running against
core changes.

Order: (a) for container elements first (it unblocks 16.1 rows 1-2 and 03),
(d) next (it removes the remaining payload reads), (c) as a refactoring
when a walker is next touched, (b) before the next new fact map.

---

(h) **One identity for type objects.** `type()` returned a static tag
(0 for a tagged value, a set, an instance, complex) and a class name in
a comparison with it became 0, so `type(d) is C` was true for a subclass
instance and `type(xs[0]) is int` false for a tagged int (false proofs).
runtime_class_id (the exact class at run time) and type_object_id (a
`type(e)` call or a class or built-in type name) now give one class id
for both, used by comparisons, `__name__` and str(). The remaining gap
is the representation: type objects are ints, not a kind of value, so
the operations of a type object itself (isinstance with `type`, calling
it, `__mro__`) are unknown. A TYPE tag carrying the class id would make
type objects first-class values (the same step as the frozenset and
BYTES tags of task 7).

(i) **Hand-written partial AST walkers.** Pre-passes find what they need
with their own recursive walkers, each visiting the node kinds its author
thought of. The call-site parameter inference walked statements, calls,
binary and boolean operators, comparisons, subscripts and conditionals,
but no displays, comprehensions, f-strings, lambdas, keyword arguments or
starred elements, and its binding rule saw only one-name assignments,
augmented assignments and for and with targets: false proofs for every
call site and binding it missed. It now visits every node with its scope
(python_converter_module.cpp: each_node, scopes, name_key). The other
walkers (about 80 `std::function` traversals) have the same shape; a
shared scoped visitor would close the group.
2026-12-23: block_writes (python_converter.cpp) reads what a statement or
expression may change from every node (names bound, containers mutated,
calls); forget_block_writes is now the one invalidation of loops and of
the try statement, and collect_function_global_mutations walks every
node with a complete list of mutating methods. A battery of 363 programs
(twelve state changes, each in statement and expression contexts,
checked against CPython) had 53 false proofs at 43e67a737c5, 29 before
this change and 21 after it (class bodies and decorators), 0 once class
bodies and decorators run at their definition.

(j) **Operands read by a lowering.** A lowering that reads its operands
as it needs them (a built-in's keyword, the index of a subscript in each
case it tries, an f-string field in each formatting form) evaluated an
operand zero, one or several times. preevaluated_operandst evaluates the
effectful operands once, in source order, into temporaries the lowering
reads (PLR 6.15); evaluate_argumentst, the lazy registry of method
arguments, evaluates at first use. Lowerings that inspect an argument's
AST instead of converting it keep a residual risk.

(k) **Iteration variables bound by substitution.** Several lowerings of
comprehensions and of any/all bound the iteration variable by replacing
it in the converted element expression with each element's value. That
misses whatever the conversion emitted as statements beside the value
(a call's temporary, a walrus's assignment, a string solver
application): a call in the element ran with an unassigned variable and
its effects were lost (false proofs). The unrolled list comprehension and
the any/all lowerings now assign each element's values to element-local
symbols the name is redirected to (comprehension_var_redirect), as a
key function's lambda parameter is (apply_callable). The closed-form and
quantified encodings keep substitution, gated on an element whose
conversion emits no statements (quantifier_safe_term).

(l) **Calls bound to definitions at conversion time.** A call `f(x)` of a
name is bound to the def statement of f when it is converted, and a
def or class statement is converted as a declaration. Python binds both
when the code runs (PLR 4.2.2, 8.7, 8.8): a class body is code run at
its definition, a decorator is a call whose result is bound to the name,
and a name may be rebound (`f = g`, `global f`, a module attribute
assigned). Each of these was a false proof. Running class bodies and
identity decorators at their definition closes the cases whose result
is the function itself; the others (a decorator factory, a rebound
function name, a patched library attribute, a dict of functions) are
reported as not encoded or remain open, since they need a function to
be a value (the CLOSURE variant of the fat-closure plan) with calls
dispatching on it.

(m) **One rule per operator, one lowering per statement kind.** The
binary operators of built-in types decided validity by a list of
incompatible pairs, and each augmented assignment had its own lowering
per operand type: every pair or type the lists missed computed some
value (two batteries of 792 programs: 59 and 128 false proofs). The
binary operators now consult one table of the pairs CPython defines
(builtin_binop_defined) for operands whose type the representation
gives; an augmented assignment is the in-place protocol
(aug_assign_by_kind): an instance's `__iop__` with NotImplemented falling
back to the binary protocol, a built-in mutable type's method that
changes it in place, and otherwise `x = x op y` through the binary
operators. The comparisons consult one table as well
(builtin_comparison_type_error, 2026-12-28: 658 false proofs of 3600
comparison programs before it), and so do the iterating built-ins and the
subscriptions by kind (iterable_view, convert_subscript_of: 35 of 570
and 23 of 260 programs). What remains are representations that do
not say the type: a list that may hold a set or bytes, a frozenset kind
kept only per variable, a set of small ints held by value in containers
and fields.

(n) **One may-alias analysis for mutable containers.** A list, dict or
set has identity (PLR 3.1); the converter holds containers by value and
puts a class of slots on the heap only where
infer_container_element_classes finds it shared (two places, a field with
a name, an element of another container). Every channel the pass left
out was a separate false proof: undeclared attributes, sets, non-str-keyed
dicts as elements, tuple members, for targets over displays, returns of
lasting objects. The pass is now also the floor: its union-find of
places, extended by element reads (`y = c[i]`, `for y in c`, `c.get`) and
display bindings, decides which changes in place may be unseen through
another place, and those are reported as not encoded unless the class is
held by pointer. Precision is then a matter of putting more classes on
the heap (sets next), not of finding more channels.

(o) **The kind of a value is lost where it is carried beside the value.**
The converter knows a list-typed value is a set, a frozenset or a tuple
by an irep mark on the expression (`#python_set_semantic`,
`#python_frozenset`) or by a side map keyed by symbol (container_kinds,
set_semantic_symbols, tuple_vararg_params). Every cast, rebuild,
temporary and boxing that does not copy the mark loses the kind, and
each loss was a separate false proof: a set stored in a list became a
list (rebuild_list_as_pv), a boxed set was LIST-tagged (wrap_value and
the escaped by-address boxing), a frozenset passed as a parameter or
returned is a set. Copying marks at each site is the current fix. The
structural fix is to make the kind part of the type: a set held as a
list has its own struct tag (and a SET-tag payload), a tuple held as a
list too, so a cast or a rebuild cannot change the kind and every
consumer must handle it. Related: class-hierarchy reads bound late
(resolve_class_storage_reads, dispatch_overridden_methods) are the same
idea for facts known only after conversion. Likewise one lowering per
formatting construct: f-strings, str.format, format(), repr() and
ascii() now share format_conversion and format_value_spec;
%-formatting is the remaining separate path.

### 16.3 A type analysis before conversion (proposal, 2026-12-07)

**Measurement.** In the converted harness programs, 3375 of 11373
instructions (29.7 %) of 1p1lo_tight test or read a value's runtime type
tag (`__tag`); mut_false 3375 of 10361 (32.6 %), h1 2266 of 7754
(29.2 %), def none. In 1p1lo_tight, 3011 of the 3375 come from one
unannotated dict parameter: 1699 from reads of its values (each
`d["key"][i]` dispatches over every possible type of the value) and 1312
from method calls on the elements read (receivers dispatched the same
way). The dict is a display with four constant str keys whose values are
`list[str]` (three) and `list[int]` (one); its only call site passes it.
Its values are tagged because they have two types; the type of each key's
value is known.

**Proposal.** An abstract interpretation of the Python program, run
before conversion, that gives each expression and each slot (name,
attribute, parameter, return, container element, dict key) a set of
possible types: int, float, bool, str, None, list[T], tuple[T...], dicts
as records (constant str keys, a type per key) or dict[K, V], instances
of each class, functions, and "any" for what it cannot follow (library
code without a model, setattr, globals(), eval, star imports). It is
flow-sensitive within a function (assignments, `isinstance`, `is None`,
`type(x) is`), joins over branches and loop iterations to a fixpoint, and
is interprocedural by joining the argument types of every call site into
the parameters and computing return types, to a fixpoint over the call
graph. Mutation is followed through the alias classes the element
inference already computes (an `append` adds its argument's type to the
list's class; a store adds to the key's or the element type). Every set
is an over-approximation: a set that excludes a type is a proof that the
type does not occur.

**Uses, in stages.**
1. Pruning, with the representation unchanged: where the converter
   dispatches on a tag (`value_equal`, `unwrap_value`, subscripts and
   method calls on a tagged receiver, `coerce_to_typed_slot`'s bound,
   `unhashable_condition`, `iterable_view`), it emits only the cases of the
   possible types, and a check whose condition the set makes false is not
   emitted (the hashability and bound checks in Counter._count's
   `isinstance` branches). Sound by construction if the sets are.
2. Checks written for static types (16.2) ask the analysis, not
   `x.type()`.
3. Representation: a slot whose set is one type gets that type, a record
   dict a struct or per-key typed storage. This replaces the placeholder
   and widened returns, stale callers and module rounds (pattern g),
   which exist because types are discovered during conversion, and the
   element inference over alias classes, which is a part of it.

**Validation.** The prototype runs over the regression suite and the
harnesses; its soundness is tested against CPython by running each suite
program with every predicted set asserted at its expression (an AST
rewrite), and its use is measured by the share of tag instructions it
removes. Gate for stage 1: no predicted set violated by CPython on the
suite, and harness programs that differ only by removed cases.

**Risks.** The analysis's own soundness (aliasing, mutation through
references and through closures, generators, exceptions, dynamic
attributes); "any" must reach everything it can flow to. Maintenance:
a second model of Python's semantics next to the converter's; the
converter's existing inferences should be replaced, not kept beside it.

**Prototype (2026-12-08): `scripts/python_type_analysis/`.**
`tyan.py` is the analysis (about 2100 lines): sets of type atoms,
containers by allocation site with a flow-insensitive heap (dicts with
constant str keys as records), flow-insensitive variables per scope with
`isinstance` / `is None` / truthiness narrowing of a local the guarded
branch does not assign, context-insensitive calls (arguments joined into
parameters, returns joined), decorators applied (PLR 8.7), dataclass
constructors, generators, `super()`, and escape: a value reaching code
the analysis does not follow (an unknown call, an exception, an unknown
decorator, a dunder invoked implicitly) gets its contents, fields and
the parameters of its functions set to "any". Operations that always
raise on builtin scalars (`None + 1`, `None[0]`) give no value. The
front end's nondet builtins are modelled (`nondet_int` is an int).
`check.py` runs a program in CPython with every analysed load and call
wrapped in a check that its value is one the analysis predicted (nondet
builtins give random values, `__CPROVER_assume` ends a run when false).
`measure.py` relates the converted program's type-tag instructions, by
source line, to the analysis' precision on that line.

Results:
- Soundness check over the regression suite (1789 programs, 3 runs
  each): 71263 checks at 19945 of 26818 sites (74 %; the others did not
  run), no violation. 22 adversarial probes (aliasing through calls,
  nonlocal and global rebinding, exceptions carrying lists, mutable
  defaults, record dicts with a non-constant `setdefault`, subclass
  fields, generator `send`, `*args`/`**kwargs` forwarding, class
  attributes rebound from outside, bound methods kept and called,
  walrus in comprehensions, cyclic dicts, `copy`): no violation. The
  harnesses with 300 random runs: no violation; 182 to 224 of about 550
  sites run (the assumptions end most runs early), including the hot
  lines below. The check found nine analysis bugs along the way (data
  attributes of builtin values, decorators not applied, classes with
  attribute hooks or `__get__`, unknown bases, class-body names,
  properties on the class, complex powers), each fixed.
- Precision: 81 % of the suite's 26944 analysed expressions have one kind
  of value (and one kind of element for containers); 13 % contain "any".
- The harnesses: of the 3317 tag instructions on 1p1lo_tight's (and
  mut_false's) own lines, 2879 (87 %) are on lines where every analysed
  expression has one kind; another 183 are on the parameter line of the
  function holding the record dict parameter. The hot line (2608 tag
  instructions) has all 10 of its expressions precise: the parameter is
  a record {3 keys: list[str], 1 key: list[int]}. h1 (its code is in a
  module it star-imports; analysed with the module concatenated): 2057
  of 2266 (91 %).
- This share is an upper estimate of what stage 1 removes: the
  instructions on a precise line are not all type dispatch.

**Stage 1 (2026-12-08, `45e05c18b67`).** `--python-type-annotations
FILE` (experimental) gives the converter the prototype's types, attached
to the AST nodes as "_ty". A load or call of one scalar kind converted to
a tagged value becomes that kind's payload (`narrow_by_type_analysis`, in
`convert_expression`); a tagged subscript base or method receiver of
kind list becomes the list it refers to (`view_by_type_analysis`). Each
asserts the tag (property class `python-type-analysis`): the annotations
are checked, not trusted. Results with annotations:
- 1p1lo_tight: 11373 to 4717 instructions, type-tag instructions 3375 to
  261, 6514716 to 2713127 variables, 412 to 268 s (solver 287 to 153 s);
  mut_false 249 to 163 s (solver 125 to 47 s); h1 7754 to 3143
  instructions, 86 to 87 s (its time is symex). Verdicts unchanged; no
  `python-type-analysis` property fails.
- The regression suite with annotations made for every test passes; the
  run found three converter bugs (16.1: constructor and method defaults,
  a typed argument into an annotated parameter, iterating a typed int).
- Symex time (about 110 s on 1p1lo_tight and mut_false, 80 s on h1) did
  not change: it is the next cost, and not type dispatch.

**The C++ analysis (2026-12-08).** `src/python/python_type_analysis.cpp`
ports tyan.py (atoms as strings, the same heap, scopes, calls, escape and
narrowing; class decorators, dataclass included, make a class opaque, a
coarsening of the prototype's dataclass constructor). `--python-type-analysis`
runs it on the main module and on each imported user module (not on the
library's models: a narrowing in the decimal model changed its result,
decimal-p3, not investigated); a module other than the main one is
analysed alone, so its module-level definitions escape and its globals
may hold anything. Checks:
- the programs of the suite with the C++ analysis and with the
  prototype's annotations of main.py are identical for every test that
  imports nothing (the 37 that differ import modules the prototype did
  not annotate, or rename local classes);
- the suite passes with `--python-type-analysis` for every test, no
  `python-type-analysis` property fails, pyhard 0 of 133 failed;
- harnesses with `--python-type-analysis`: 1p1lo_tight 4794
  instructions (283 tag), 412 to 247 s (solver 287 to 134 s); mut_false
  173 s (solver 61 s); h1 unchanged (7754 instructions, 90 s): its code
  is in a star-imported module, analysed alone, whose functions take
  anything. The prototype analysed them together (2057 of 2266 tag
  instructions on precise lines).

**The program (2026-12-08, later).** With `--python-type-analysis`, the
main module and the user modules it imports (absolutely, transitively)
are resolved when it is parsed and analysed as one program
(`python_type_analysis_program`): `import m` and `m.f` follow m's
globals, `from m import x` and `from m import *` join m's bindings into
the importer's (a star import's names, or `__all__`'s, are the
importer's locals), `m.x = v` joins into m's x. A module the converter
imports later (not found then, or imported relatively) is still analysed
alone, its exports escaping. The C++ analysis also binds @dataclass
constructors now, as the prototype did. h1: 7754 to 3143 instructions
(the prototype's figure), 86 to 83 s; 1p1lo_tight 246 s, mut_false 172
s; no `python-type-analysis` property fails; the suite with the
analysis on every test passes.

**The library (2026-12-09).** The decimal-p3 difference came from the
first C++ version, which analysed an imported module as if only its own
calls existed (its functions' parameters then had only the model's
internal argument types): with a module analysed alone letting its
definitions escape, the suite passes with the library's models analysed
too, and they are now (harness programs unchanged by it: the consumers
do not narrow Counter's code, whose keys are int or bool there).

**Stage 3, parameters (2026-12-09).** An unannotated parameter the
analysis gives one scalar kind (int, float, bool, str; every argument of
every call and every value the body binds it to) is of that type
(the analysis annotates parameters too); binding a tagged argument
asserts its tag. Measured on the harnesses (tagged parameters the
analysis types: 1p1lo_tight 2 int and 2 str of 37, h1 4 int and 1 str):
1p1lo_tight 4717 to 4711 instructions, 2713127 to 2668625 variables,
time within noise (246 to 255 s); h1 512526 to 452042 variables, 84 s;
mut_false 151 s. Small, as the counts said: what remains tagged in the
hot code is the dict parameter whose values are lists of two element
kinds (a record: three keys of list[str], one of list[int]), which needs
a typed record representation (per-key storage for a dict with constant
str keys whose uses are all constant-key reads): OPEN, the next
performance step. Also OPEN: typing locals and fields the same way, and
the parameters of library functions (37 tagged parameters in
1p1lo_tight are the models'; analysed alone, their kinds are "any").

**Typed records (2026-12-09, landed, first version).** With
`--python-type-analysis`, a dict display the analysis makes a record is a
struct with one field per key (`python_record$...`, the field's
pretty name the key): python_type_analysis's `record_shapes` decides per
display (constant str keys, each key one kind: int, float, bool, str, or
a list of one scalar element kind held by a name; every use a
constant-key read of one of its keys, a binding to a name, `len`, or a
positional argument of a user function whose parameter is unannotated
and holds only it; the display itself in such a context) and annotates
the display, the names and the parameters ("_rec"). The converter builds
the struct (convert_record_display; a tagged value's tag asserted), reads
a field for `d["k"]`, folds `len(d)`, and types such a parameter by the
record (by value: nothing stores into a record, and a list field is a
tagged value holding the list's pointer, as a dict value is, so the list
is the object stored, PLR 3.1). Container inference leaves the classes of
records alone. Measured: 1p1lo_tight 4711 to 4477 instructions, h1 3133
to 2498 (tag 266 to 165), times unchanged (1p1lo_tight 247 to 280 s
over runs, mut_false 164 to 179 s, h1 76 to 84 s): the dict lookups were
not what the time is spent on. OPEN: list fields as typed lists (the
lists' elements are tagged because the container inference does not
follow stores through the dict; the analysis does), stores of existing
keys, records returned or stored in containers.

**Where the solver time goes now (2026-12-13, 1p1lo_tight with the
analysis, 180-190 s: symex about 50 s, solver about 125 s).** The
SHARED_WRITE events are gone (PR #9635, cherry-picked; steps after
slicing 67661 to 14475). The solver time is the string refinement loop:
eight full MiniSAT solves (seven SAT, rejected by the string axioms and
refined, the last UNSAT), of 2.29M to 2.59M variables and 5.9M to 6.8M
clauses each; `--write-solver-stats-to` attributes only about 1M clauses
to SSA steps (the rest is the string and array encodings added in the
solver), line 108 (`rows[k].pop(0)` of a list behind a tagged reference)
the largest at 186K. So typed inner lists (2 leaves per element instead
of 8) would save a few percent: not the next step. The public replica
`packet-lanes/two-rows-fixed` has the same shape (8 refinement
iterations, 8 s); the native SMT strings backend (`--python-smt-strings`
with z3 or cvc5) times out on it (600 s): OPEN for the strings plan; the
refined backend under `--z3` without it reports spurious failures (string
operations are uninterpreted; the driver warns). Assert messages are not
in the formula (dropping the harness's seven gives the same formula).
OPEN, the lever: fewer refinement iterations for the harness's strings
(fixed-length nondet hex words, `int(w, 16)`, constant-offset slices and
concatenations, comparisons with constants), for instance lowering
operations on strings of constant length to character arrays without
the refinement intrinsics; a strings-plan item.

**The analysis's slowdown on 1p1lo_tight (2026-12-10).** After lists
made by a comprehension of lists became references, 1p1lo_tight with the
analysis was slower than without it (285 against 227 s). Switching the
consumers off one at a time (environment switches, reverted) located it:
without the receiver view the first formula had 2305603 variables
against 2755984, symex 58 against 84 s, and the hot append line 451
steps against 5002. The statement form of append split the call on the
receiver's tag before the analysis's view; the instance branch then saw
the viewed list, which its dispatch does not model, and havocked the
whole list (every list the symbolic index may select), under a guard
symex cannot decide. convert_expr_stmt now views the receiver first, as
try_method_call does: a receiver the analysis proves a list is not
split. 1p1lo_tight with the analysis 285 to 180 s (symex 87 to 58,
solver 193 to 118), mut_false 137 to 99 s, h1 88 to 83 s; without it
unchanged (233 s). Architectural note: the view and the tag split are
two decisions about one receiver made in two places (the statement and
the expression forms of a method call); OPEN: one entry that decides a
receiver's representation once (view, unwrap, split) for both.

**Where symex time goes (2026-12-09, 1p1lo_tight with the analysis).**
`--program-only`: 65534 steps after slicing, 50982 of them SHARED_WRITE
events, which goto-symex records for every write to a global or
address-taken object even in a program that starts no thread
(goto_symex_statet::record_events starts true). Not recording them
(experiment, an environment switch in goto_symex_state.cpp, reverted):
269745 to 218779 steps, symex 111 to 103 s, verdicts unchanged: a CBMC
core change (record events only when the program has a START_THREAD),
OPEN, to ask about. The steps by source line: the hot loop's `pop(0)` of
a list of lists (`rows[k].pop(0)`, 9264 steps) and an append of an
instance to a list (10758 steps), both writes at a symbolic index into
field-sensitive arrays of wide elements (a tagged value has 8 leaves; a
list of 10 lists of 10 of them is 800). `--no-array-field-sensitivity`:
symex 108 to 28 s, but the solver ran out of memory in the propositional
reduction (24 GiB). The lever is narrower elements: the inner lists hold
strs only (the analysis proves it), a str element is 2 leaves.

**Design: typed records (2026-12-09, not started).** The dict
parameter of 1p1lo_tight's hot function, a display with four constant
str keys whose values are lists of two element kinds, is held as a dict
of tagged values: each list is rebuilt element by element into the
tagged layout (or boxed by pointer when it has two holders), and every
read goes through the box. A record representation (a struct with one
typed field per key) would remove that. Constraints, each from the PLR:
- Eligibility, decided by the analysis per allocation site: a dict
  display whose keys are all constant strs, not escaped, and every use of
  which is a constant-key read `d["k"]` of a key it has, a binding to a
  name, or an argument to a user function whose parameter is used the
  same way. Any other use (a store of a new key, `len`, `in`, iteration,
  a method, `==`, returning it, storing it in a container) makes the site
  a dict.
- Aliasing (PLR 3.1): a dict's values are the objects stored, so a field
  holding a list must refer to that list (a pointer, the holder rule's
  representation), not copy it: a list appended to after the dict is
  built must show the append through the record. A record passed to a
  function is the same object, so a store `d["k"] = v` in the callee must
  be seen by the caller (records passed by reference, or stores
  ineligible in a first version).
- Order: parameter types are decided before the module's statements are
  converted, so the record's type comes from the analysis (each key's
  kinds one level deep: list[str], list[int]) and the holder rule, not
  from the converted display.
- Checked, not trusted: the construction coerces each value to its
  field's type with the tag asserted where a value is tagged.
Expected: the 1699 tag instructions of the hot line's dict reads (16.3's
measurement, before narrowing) are already gone; what the record saves
is the rebuilt copies at construction and the box per read, and the
SSA symbols of a dict of tagged values (16 keys, 16 values of seven
fields) that symex carries through every call.

**Where the time goes now (2026-12-09).** With the analysis,
1p1lo_tight's type-tag instructions are 261 of 4717 and its time is
symex (about 105 s) and the solver (135 to 145 s). A perf profile of the
symex phase (199 Hz, 115 s): `irept::operator==` 18 %, sharing-tree
reference counting and detach 9 %, `irept::find`/`get` 9 %, malloc/free
7 %, and SSA identifier strings (`build_ssa_identifier_rec`, ostream
inserts, string hashing) about 10 %. These are CBMC's symex costs per
SSA symbol and expression: field sensitivity expands each python_value
(seven fields) and each list[python_value] (16 elements of seven fields)
into separate symbols. The front end's levers are fewer tagged values
and smaller ones: stage 3 (typed representations where the analysis
gives one kind), a python_value without the fields a value's kinds do
not use, and fewer temporaries. OPEN.

Next: the other consumers (`len`, iteration, `in`, the hashability and
slot checks, per-key dict views; a set of two kinds, int or bool, could
narrow a numeric slot's bound) and stage 3.

**Fuzzing (2026-12-08).** `scripts/python_type_analysis/fuzz_oracle.sh`
runs three oracles on generated programs that CPython runs: the
analysis' predictions against CPython (check.py), CBMC with and without
the annotations (a different verdict or a failing `python-type-analysis`
property is an unsound annotation or a one-representation check), and
CBMC's verdict against CPython (only Python assertions failing on a
program CPython runs to the end). The programs come from the existing
generator (`scripts/python-fuzz/gen_random_python.py`, semantic mode,
`--unrestricted`; hypothesmith's syntax mode makes programs CPython
mostly cannot run, useful for robustness only). On 1900 programs (seeds
7, 11, 21 to 23): no analysis violation, no verdict difference with
annotations, no refuted annotation; CBMC disagreed with CPython on three
programs, two bugs: match literal and singleton patterns (fixed,
`6dc0439dd1f`) and two local classes of one name (16.1, open). The 47
hypothesmith programs analysed without an error. The other failures were
unwinding assertions (`--unwind 5`).

The generator's programs are small and mostly monomorphic: they test
the converter more than the analysis. A generator aimed at the analysis
would mix types through containers, aliases and calls (the shapes of
16.1's false proofs), or mutate the suite's programs (constants of
another type, an alias, a mutation through a call).

Limits of the prototype: one module (star imports make the module
"any"; local imports were concatenated by hand); context-insensitive;
the converter's library models (Counter, deque) are not used, their
results are "any"; dynamic checking covers executed sites only.

Integration: the converter receives its AST as JSON from
`src/python/python_ast_server.py`, which already adds computed facts
(`_all_bound_names`). The analysis can run there and annotate the
expression nodes with their type sets, so stage 1 needs no second
implementation in C++: the converter's dispatch choke points read the
annotation when present.

## ESBMC-suite refresh worklist (2026-07-22, updated clone)

The upstream suite grew 2832 -> 4079 runnable tests (many adversarial,
converted from ESBMC's own bug reports). Standing after the fold-shape
round (`6cef6e1ae8`): **3538 PASS / 417 DIFF / 107 FAIL / 5 TOERR /
0 CRASH**. PLR is the correctness guideline, NOT the suite's
expectations: every danger-direction DIFF (test expects FAILED, we prove
SUCCESSFUL) was run under CPython; the ~5 where CPython exits clean or
the harness needs ESBMC intrinsics (`counter_most_common`, `import esbmc`,
`__ESBMC_unreachable`, `nondet_float` harness) are EXPECTATION ARTIFACTS
-- we are right per PLR and they stay DIFF by design.

CLOSED so far: the ignored-argument fold family (fold_covers_call_shape),
the min/max nil-tail vacuity, dict.fromkeys' empty-expr crash; then the
2026-07-22 pm danger round (`389a0b3011`, `29d0cf35b7`, `86453feb36`) --
`continue`-in-for (all four variants -> code_fort; was vacuous
truncation), `for u,v in d` tuple-key unpack, conditional mutable
aliasing (`m = l or [...]` / `(m := l)` -> extraction-alias havoc),
tuple-target subscript swap, int-receiver AttributeError (access +
call), and the float-repr / center / negative-slice value folds
(py_float_repr matches CPython bit-for-bit). IMPORTANT triage
correction: the sweep runs at --unwind 10, so some danger DIFFs are
loop-unwinding TRUNCATION, not soundness bugs -- always re-check a
danger candidate at --unwind 32 before treating it as a false proof
(this dropped the genuine count 66 -> 45 -> ~33).

REMAINING danger-direction items (~33 genuine at --unwind 32,
CPython-confirmed; grouped by root, largest first -- each needs a fix or a pinned
KNOWNBUG):
1. **str formatting value bugs** (7): `str(1.0)` / f-string float repr
   (shortest-repr, whole-number, precision-loss, negative-whole forms),
   `center()` odd padding (left-heavy vs right-heavy), negative-step
   slices `s[5:0:-1]`.
2. **Aliasing channels** (3): `m = l or [9]` (boolop result aliases l),
   `(m := l)` walrus alias, swap-through-subscript evaluation order
   `a[0], a[1] = a[1], a[0]` (github_4792).
3. **Exception semantics** (5): AttributeError on int-receiver method
   call/access (github_5904 x2), StopIteration from an exhausted
   range iterator via explicit `__iter__`/`next` (range_iter_protocol),
   threading unlock-unheld RuntimeError (github_4581), `__file__`
   binding (github_4662).
4. **Iteration/control semantics** (4): `for u, v in d` over tuple KEYS
   (dict_tuple_key_for_iter -- iterates keys, not items),
   for/range/continue accumulation (for_range_continue), generator
   next-in-while (generator_next_in_while), truncated-loop
   reachability (esbmc-unreachable-truncated-loop).
5. **Module value bugs** (5): cmath polar/rect signed-zero semantics
   (x3), Decimal("0") truthiness (decimal7), float1. threading
   Lock.release-unheld CLOSED (`05458f24a3`). Decimal("0") truthiness
   is DEEPER than a stub __bool__: the `Decimal("5")` construction fold
   does not fire for the `from decimal import Decimal` shape (the
   binding gets the class object, __class_tag 11), so a stub __bool__
   reads a nondet _int and regresses TRUTHY-Decimal precision -- needs
   the construction fold + a precise truthiness dispatch first (a
   Decimal-model pass; reverted the __bool__ probe). range explicit-
   iterator StopIteration (`iter(list)` returns the list identity with
   NO consumption cursor, so `next()` past end does not raise) needs the
   generator-cursor machinery extended to explicit list iterators
   (bounded, cross-cutting iter/next/assign).
6. **github_* legacy cluster** -- RE-TRIAGED 2026-07-23 (CPython +
   unwind-32). SPLIT: (a) EXPECTATION ARTIFACTS, PLR-correct (CPython
   exits clean, or esbmc-harness/modstub imports): github_2993_2,
   4356_counter_most_common, 4807, 5658 (clean runs); github_4629(_unwind)
   (`import esbmc`), 4984 (`from modstub import C`). Not our bugs.
   (b) GENUINE, deep-rooted: github_3001 (missing method on a pv-CLASS
   UNION receiver -- `f=create(0)` returns Foo|Bar Any, `f.bar()` is
   AttributeError only on the Foo arm; needs provenance-refined
   missing-method obligation that OBLIGATES arms whose owner lacks the
   method, extending the per-instance-provenance dispatch); github_3836
   (recursion + empty-list IndexError -- unwind/recursion depth);
   github_4747 (class-attr default assertion). These are the
   per-instance-provenance / recursion families -- recorded, not point
   fixes.
Also: 7 TIMEOUTs unmined. **The 107 FAILs were characterised
(2026-07-22) and are NOT a precision worklist**: 79 expect ESBMC's exact
error-message strings (`ERROR: TypeError: ...`), ~25 expect ESBMC's
`Properties: N verified` / coverage output, and the remainder (e.g.
github_3642_7 -- a buggy method in an UNCALLED function) are ESBMC's
static whole-function analysis of unreachable code. In every sampled
case CBMC is PLR-correct (we detect the real error / the dead code
genuinely does not run); the mismatch is tool-output alignment, not a
semantic gap. No action -- matching another tool's wording is outside
the PLR-correctness mandate.

**None-ordering (PLR §6.10.1) -- two faces, both CLOSED 2026-07-23; a
third, the PARAMETER boundary, remains.**
- **SYMBOL face CLOSED (`f9d9fa0e6a`):** `x = None; x < 0` raises
  TypeError. A None-valued symbol carries the pv-NONE struct in its
  ASSIGN, not in its symbol `value`, so `orderable_category_of` saw only
  the symbol (category 0). Fixed with the `none_constants` symbol set,
  populated at the shared `note_mutable_extraction` chokepoint (both
  plain- and ann-assign) and cleared on ANY rebind
  (`invalidate_reassigned_symbol`); `orderable_category_of` maps a member
  to category 7 (None). FP-clean (branch-merge / rebind / `==` / `is`
  guarded). CORE: `none-symbol-ordering-fail/-ok`.
- **pv-OPERAND face CLOSED (`ca247b69cf`):** when None reaches an ordering
  comparison AS a python_value (e.g. a value returned via a fall-through /
  `return None` into a widened `int | None` slot, used directly in
  `r < 0`), the pv-numeric path read its `__int_val` (the None SENTINEL)
  and compared numerically. A runtime TypeError obligation guarded on the
  operand's NONE tag now fires there -- catchable (§8.4), FALSE when not
  None (no FP). CORE: `pv-none-ordering-fail/-ok`.
- **PARAMETER-boundary face -- CLOSED (the missing-return_* cluster):**
  there is no None sentinel any more. A function or method that may return
  None (fall-through, bare `return`, `return None`) has a `python_value`
  result slot, also when annotated `-> int`; locals and globals rebound
  between None and a scalar, and scalar-annotated parameters with a None
  default, are tagged too; a None reaching a numeric slot reports the model
  bound `None in a slot of a numeric type`. See the architecture doc's
  None marker convention. CORE: `none-fallthrough-returns-none`,
  `none-fallthrough-ordering-typeerror`, `none-rebound-scalar-slot`,
  `none-default-scalar-param`.
- **Typed container elements -- RESIDUAL:** `xs.append(None)` into a
  `list[int]`, `d[k] = None` and `d.setdefault(k)` into a numeric-valued
  dict report the model bound. Element-type widening needs a whole-program
  element-type inference over alias classes (the list/dict reference
  semantics work needs the same inference: a mutation through a parameter
  is a store into the caller's object).

---

## Tracking conventions

When picking up an item: update its **Status** line (add the in-progress
commit ref), land a focused regression test, re-run the three suites and
the ESBMC sweep, and on completion either mark the residual closed or move
the item out of this doc (history stays in git). If an item splits, add the
refined sub-items with their own fix shapes.
