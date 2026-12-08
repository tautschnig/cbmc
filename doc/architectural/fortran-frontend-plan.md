# Fortran Front-End for CBMC — Specifications, Prior Work, and Plan

Status: **Step 0 done** (normative reference and setting policy
confirmed by the user, 2026-12-05; see §5). **Parser evaluation done**
(§6.1); the user chose a native parser (§5). **Native parser**: parses
14,615 of the 14,724 corpus files that Flang parses, including all of
the FORTRAN 77 libraries (§7); no conversion to GOTO programs yet.
Work happens in the worktree `/home/ubuntu/cbmc-fortran`, branch
`fortran-frontend`, based on `develop` at `afd934b212`.

This document records which language reference the Fortran front-end
cites (the role ECMA-262 played for TypeScript, the Python Language
Reference for Python, and the Lua 5.5 manual for Lua), what academic
and tooling work exists, and a first list of modelling problems. The
generic guidance in `building-a-new-frontend.md` and
`cbmc-frontend-architecture.md` applies; in particular, the per-spec
soundness review needs a reference with stable, citable clause
numbers.

Local copies of all material are in `~/fortran-specs/` (outside the
repository; `README.md` there records provenance and checksums).

---

## 1. The standards landscape

Unlike Lua, Fortran has an ISO standard, ISO/IEC 1539-1, revised
about every five to ten years. Each revision is close to a superset of
the previous one: the incompatibilities with each earlier standard are
listed in one place (F2023 4.3.3–4.3.8), and removed features are
listed in Annex B.

| Revision | Standard | Main additions | Where it still matters |
|----------|----------|----------------|------------------------|
| FORTRAN 66 | ANSI X3.9-1966 | first standard | very old code |
| FORTRAN 77 | ANSI X3.9-1978, ISO 1539:1980 | CHARACTER, block IF, OPEN/CLOSE | large legacy corpus, usually with MIL-STD-1753 extensions (DO WHILE, END DO, IMPLICIT NONE, INCLUDE) |
| Fortran 90 | ISO/IEC 1539:1991 | free source form, modules, array syntax, ALLOCATABLE, POINTER, derived types, RECURSIVE | most "modern" code bases started here |
| Fortran 95 | ISO/IEC 1539-1:1997 | PURE, ELEMENTAL, FORALL | |
| Fortran 2003 | ISO/IEC 1539-1:2004 | type extension and polymorphism, C interoperability, IEEE modules, stream I/O | |
| Fortran 2008 | ISO/IEC 1539-1:2010 | coarrays, DO CONCURRENT, submodules, BLOCK | |
| Fortran 2018 | ISO/IEC 1539-1:2018 | teams, events, collectives, assumed rank, further C interoperability | |
| Fortran 2023 | ISO/IEC 1539-1:2023, Cor 1:2026 | conditional expressions (10.1.2.3), enumeration types (7.6.2), TYPEOF/CLASSOF, SIMPLE procedures, DO CONCURRENT REDUCE, degree trigonometry, longer statements (J. Reid, WG5 N2212) | current standard |
| Fortran 2028 | in development | templates (new clause 16), further work items (WG5 N2261) | committee draft N2258 is not public; J3/26-007r1 working draft is |

Deleted features (F2023 B.1, B.2) are features the standard no longer
describes (F2023 4.4.2). A processor may still accept them as
additional forms (4.2p4), but it must be able to detect and report
their use (4.2p1 item (3)). All eight predate Fortran 90:

| Deleted feature | Deleted in | Defined in FORTRAN 77 |
|-----------------|------------|-----------------------|
| real and double precision DO variables | F95 (B.1 (1)) | 11.10 |
| branch to END IF from outside its block | F95 (B.1 (2)) | 11.6–11.9 |
| PAUSE statement | F95 (B.1 (3)) | 11.13 |
| ASSIGN, assigned GO TO, assigned format | F95 (B.1 (4)) | 10.3, 11.3, 12.4 |
| H edit descriptor | F95 (B.1 (5)) | 13.5.2 |
| vertical format control | F2003 (B.1 (6)) | 12.9.5.2.3 |
| arithmetic IF | F2018 (B.2 (1)) | 11.4 |
| nonblock DO (shared and action-statement termination) | F2018 (B.2 (2)) | 11.10 |

Obsolescent features (F2023 B.3, still part of the language) include
fixed source form, COMMON, EQUIVALENCE, BLOCK DATA, ENTRY, statement
functions, computed GO TO, alternate return, label DO and FORALL.
Legacy code uses all of them, so they must be supported.

---

## 2. Normative references (recommended citation targets)

### 2.1 Primary: Fortran 2023 (decided)

- **ISO/IEC 1539-1:2023** (Edition 5), with **Technical Corrigendum 1
  (ISO/IEC 1539-1:2023/Cor 1:2026)**. The ISO text is sold by ISO; we
  cite it through the committee's free **interpretation document
  J3/24-007** (18 Dec 2023, 688 pages; local
  `~/fortran-specs/24-007.pdf`), which WG5 and J3 use as their
  working reference with numbered paragraphs. Corrigendum 1 edits are
  in WG5 N2244 (annotated with the interpretations F23/003–F23/018 in
  N2244-annotated).
- **Unverified assumption**: J3/24-007 has the same clause numbering as
  the published ISO text. The ISO preview pages could not be fetched
  (HTTP 403), so this has not been checked.
- Clause index: `~/fortran-specs/24-007-clauses-full.txt` lists 1248
  headings with line references into the extracted text, including all
  218 intrinsic procedures (16.9.1–16.9.218) and the Annex subclauses.
- The parts we expect to cite most:
  - 4.2 Conformance; 4.3 Compatibility; 4.4 deleted and obsolescent
    features.
  - 5 Fortran concepts (program units, execution sequence, 5.3.7
    termination).
  - 6 Lexical tokens and source form (6.3.2 free, 6.3.3 fixed form).
  - 7 Types (7.4.3 numeric types and kinds, 7.4.4 character, 7.5
    derived types, 7.6 enumerations).
  - 8 Attributes (8.5.3 ALLOCATABLE, 8.5.10 INTENT, 8.5.14 POINTER,
    8.5.16 SAVE; 8.10 storage association: EQUIVALENCE and COMMON).
  - 9 Use of data objects (9.5.3.3 array element order, 9.7
    allocation).
  - 10 Expressions and assignment (10.1.5 intrinsic operations,
    10.1.7 evaluation of operands, 10.1.8 integrity of parentheses,
    10.2.3 WHERE).
  - 11 Execution control (11.1.7 DO, 11.1.7.5 DO CONCURRENT, 11.4
    STOP and ERROR STOP, 11.7 image execution control).
  - 12–13 Input/output (late priority).
  - 15 Procedures (15.5.2 argument association, 15.5.2.12 sequence
    association, 15.5.2.14 restrictions on entities associated with
    dummy arguments, 15.7 pure, 15.9 elemental).
  - 16 Intrinsic procedures and modules (16.3 bit model, 16.4 numeric
    models, 16.9 the 218 intrinsics).
  - 17 IEEE arithmetic; 18 interoperability with C.
  - 19 Scope, association, and definition (19.6 definition and
    undefinition of variables).
  - Annex A (A.1 unspecified items, A.2 processor dependencies) and
    Annex B (deleted and obsolescent features).
- **Citation convention**: `F2023 10.1.5.2.4p1` (clause,
  then numbered paragraph), `F2023 R1119` for syntax rules and
  `F2023 C1121` for constraints (the document has 502 syntax rules and
  644 constraints). The revision prefix is mandatory: the Fortran 2028
  working draft inserts a new clause 16 (templates), so clauses 16–19
  of Fortran 2023 become 17–20.
- **Licence**: the document is copyright material of ISO/IEC and
  INCITS, unlike the MIT-licensed Lua manual. Code comments and commit
  messages should cite clause numbers and paraphrase; quote only short
  phrases.
- **Why Fortran 2023**: it is the current standard, it has a published
  corrigendum, its full working text is freely available, and pinning
  the newest version is what we did for Go, POSIX and Lua. Because the
  revisions are nearly upward-compatible, one primary reference covers
  all code except the deleted features (§2.2).

### 2.2 Secondary: FORTRAN 77 for deleted features

F2023 does not describe the deleted features (B.1 refers to ISO/IEC
1539:1991 for their rules). All of them exist in FORTRAN 77, whose
full text is available from the WG5 archive (local
`~/fortran-specs/Fortran77.html`, plain text in `Fortran77.txt`).
Citations use `F77 11.4`. MIL-STD-1753 (local copy) defines the DoD
extensions that most FORTRAN 77 code assumes; they all became standard
in Fortran 90, so they need no separate citation.

### 2.3 Processor dependencies and reference compilers

F2023 A.2 lists 153 processor dependencies (for example the means of
selecting the source form, kind values, and many I/O details) and A.1
the unspecified items. As with `luaconf.h` for Lua and
implementation-defined behaviour for C, each one that we model needs a
decision: front-end configuration, nondeterminism, or a property
check. Where a compiler's behaviour is used as a tie-breaker, cite the
compiler and version (gfortran, LLVM Flang, Intel ifx). No Fortran
compiler is installed on this host (`gfortran`, `flang`, `lfortran`
are all absent); installing one needs approval (§5).

### 2.4 Forward look: Fortran 2028 working draft

J3/26-007r1 (3 Mar 2026, 790 pages, local copy) shows where the
language is going (templates, asynchronous collectives, default kinds,
scoped enumerators). It is not a target. A standard preprocessor is a
Fortran 202Y work item (J3/25-114); until then, `.F`/`.F90`
preprocessing is a compiler convention outside the standard.

### 2.5 Conformance and test corpora

- **NIST FORTRAN 77 Compiler Validation System (FCVS 2.1)**, a public
  conformance suite; a Fortran 95-compatible copy is in
  `llvm-test-suite/Fortran/UnitTests/fcvs21_f95` and in
  github.com/gklimowicz/FCVS_95. It plays the role the official test
  suite played for Lua.
- The gfortran test suite (`gcc/testsuite/gfortran.dg`) and the LLVM
  Flang tests: large, per-feature, with expected diagnostics.
- The CIVL Fortran benchmarks (§3.1): 22 programs from the SMACK suite,
  13 CIVL programs and 4 equivalence pairs, with expected verdicts
  (vsl.cis.udel.edu/tacas2022).
- DataRaceBench Fortran (github.com/llnl/dataracebench) for OpenMP,
  when that is in scope.

### 2.6 Language levels, source forms and dialects (policy, decided)

Following the C front-end (`--c99`, compiler mode, `--os`) and the Lua
front-end (`configt::luat`), four independent settings:

1. **Language level** (`--f77` … `--f2023`, default Fortran 2023):
   which deleted features are accepted and which of the F2023 4.3
   incompatibilities apply. Because the revisions are nearly
   upward-compatible, this mainly affects acceptance, not the meaning
   of programs that every level accepts. **FORTRAN 77 is a required
   target** (user decision): `--f77` accepts the deleted features of
   §1 with their F77 semantics, fixed source form, and the MIL-STD-1753
   extensions that FORTRAN 77 code commonly assumes.
2. **Source form**: free or fixed, chosen per file. The standard
   leaves the means of selection to the processor (A.2, 6.3);
   compilers use the file suffix (`.f`, `.for` fixed; `.f90` and
   later suffixes free).
3. **Dialect** (later): vendor extensions such as `REAL*8`, DEC
   STRUCTURE/RECORD, Cray pointers, and gfortran's legacy modes, as a
   separate setting like the C compiler mode.
4. **Parallel models** (later): coarrays are in the standard (11.7,
   16.9 collectives); OpenMP and OpenACC are directives in comments;
   MPI is a library to model.

---

## 3. Prior academic and tooling work

Downloaded papers are in `~/fortran-specs/papers/`; bibliographic
details are in the README there.

### 3.1 Verification of Fortran programs

- **CIVL** (Wu, Hückelheim, Hovland, Siegel, TACAS 2022) is the
  closest prior work: a Fortran front-end for the CIVL symbolic
  executor and model checker, parsed with an ANTLR grammar derived
  from the Open Fortran Project and converted to CIVL-C. Its supported
  subset is small (main programs, subroutines, functions; about 20
  statement kinds; seven intrinsics). Lessons that apply to us:
  - Translation must be **defect-preserving** (its §3). The authors
    show that both f2c and the Flang compiler can remove defects that
    are present in the source, because a compiler may choose one of
    several permitted translations or assume the absence of
    prohibited behaviour. This argues for converting from a
    source-level AST, as the Python and TypeScript front-ends do,
    rather than from LLVM IR or C produced by another tool.
  - Short-circuit evaluation is disabled by default, since the
    standard does not require it (F2023 10.1.7). A footnote proposes
    nondeterministic choice per logical expression as the
    conservative model.
  - INTENT(OUT) dummy arguments start with an "undefined" value so
    that reads before writes are reported.
  - Arrays are modelled as data plus a view (bounds, strides), which
    supports sections and reshaping without copying.
  - Some attribute rules (POINTER/TARGET for pointer assignment,
    RECURSIVE for recursion) are checked statically before
    translation.
- **SMACK** (Garzella, Baranowski, He, Rakamarić, VMCAI 2020) added
  six languages, including Fortran via Flang, to an LLVM-IR verifier.
  The Fortran support is a prototype on micro-benchmarks; CIVL reports
  wrong results or exceptions from SMACK on some of its Fortran
  examples.
- **F-IKOS** (Zou, Chen, Fan, Huang, Yin, QuASoQ 2024) analyses
  Fortran with abstract interpretation by compiling with Flang to LLVM
  IR and extending NASA's IKOS with sound floating-point domains. It
  targets division by zero, overflow and similar numerical run-time
  errors.
- **ESBMC** lists C, C++, CUDA, CHERI, Kotlin, Python, Rust and
  Solidity in its README; we found no Fortran front-end.

### 3.2 Formal semantics

We found no mechanised (Coq, Isabelle, K) semantics of Fortran 90 or
later; this is a negative search result, not proof of absence.
Related older work:

- The Eli project's *FORTRAN 77 Semantic Analysis*
  (eli-project.sourceforge.net) encodes the static semantics of
  FORTRAN 77 as attribute relations whose structure follows the
  standard.
- Blazy and Facon (TAPSOFT 1995) specified a Fortran program
  specializer with natural-semantics inference rules (plus VDM
  operators) in the Centaur environment, proved it sound against a
  dynamic semantics written in the same style, and derived a Prolog
  prototype. The dynamic semantics covers a small structured subset
  (assignments, alternatives, loops); the authors note that no
  official formal semantics exists for any imperative language to
  prove their rules against. They later used the tool for program
  comprehension (ACM Computing Surveys 1998).

### 3.3 Static analysis and lightweight verification

- **CamFort** (Orchard, Contrastin, Danish, Rice): units-of-measure
  checking (CiSE 2016; incremental annotation, arXiv:2406.02174) and
  stencil specifications for array computations (OOPSLA 2017). Its
  parser library **fortran-src** (Haskell; FORTRAN 66 to Fortran 95,
  partial Fortran 2003; JOSS 2025) is a parser candidate (§3.5).
- **PIPS** (Nguyen, Irigoin): alias verification against the
  dummy-argument aliasing rules (J.UCS 2003), noting that many real
  programs violate them, and array bound checking with array regions
  (TOPLAS 2005). The TOPLAS paper reports two findings that matter for
  our checks:
  - Legacy code uses the Fortran 66 idiom of declaring a dummy array
    with last bound 1 (`A(1)`) to mean "any size". A literal bounds
    check flags every such access, which is not useful; they report
    bound violations of this kind in PerfectClub (mdg, spc77, trfd)
    and Riceps (linpackd). We will need an option that treats such a
    declaration like assumed size (`A(*)`) and checks against the
    actual argument's storage instead.
  - Accesses through assumed-size dummies (`A(*)`) cannot be checked
    against the dummy's declaration at all; they need the size of the
    actual argument, i.e. a check of actual/formal size consistency
    across the call (sequence association, F2023 15.5.2.12).
- **Vanderbauwhede** (J. Supercomputing 2022): automated refactoring
  that makes legacy FORTRAN 77 type safe (COMMON, EQUIVALENCE, implicit
  typing), validated on the NIST FCVS.
- **ISO/IEC DIS 24772-8** (WG23 N1593, 2026): vulnerability
  descriptions for Fortran, usable as a catalogue of properties to
  check (local copy).

### 3.4 Language history and design

- J. Backus, *The History of FORTRAN I, II, and III*, HOPL I.
- J. Reid, B. Long, J. Steidel, *History of Coarrays and SPMD
  Parallelism in Fortran*, HOPL IV 2020. Relevant for a later
  coarray model: execution on each image is split into *segments* by
  image control statements; segments on different images are ordered
  only through those statements, and data changed in one segment must
  not be accessed in an unordered segment of another image. That rule
  is the coarray analogue of a data race and the property we would
  check.
- J. Reid, *The new features of Fortran 2023*, WG5 N2212.
- M. Metcalf, J. Reid, M. Cohen, R. Bader, *Modern Fortran Explained:
  Incorporating Fortran 2023*, 6th edition, Oxford University Press
  (not obtained; a secondary reference for reading the standard).

### 3.5 Parser candidates (evaluated in §6.1)

| Candidate | Language | Coverage claimed by the project | Notes |
|-----------|----------|---------------------------------|-------|
| LLVM Flang | C++ | FORTRAN 77 to Fortran 2008 except PDTs with length parameters and most coarray features; Fortran 2018 except mostly multi-image features; Fortran 2023 partial (flang.llvm.org, *Fortran Standards Support*) | full semantic analysis; parse-tree dumps |
| LFortran | C++ | a subset, with full Fortran 2018 as the goal (docs.lfortran.org) | AST and a semantically checked representation (ASR) |
| fparser2 (STFC) | Python | Fortran 2003, some 2008 (project README) | used by PSyclone; pure Python |
| fortran-src | Haskell | FORTRAN 66 to Fortran 95, partial 2003 (JOSS 2025) | used by CamFort |
| OFP grammar | ANTLR | not checked | used by CIVL (Wu et al. 2022) |
| gfortran | C | not checked | no machine-readable AST that we know of |

---

## 4. Key semantic modelling problems (first cut)

- **Prohibited numeric operations** (F2023 10.1.5.2.4p1): an operation
  whose result is not defined by the processor's arithmetic is
  prohibited, and so is raising a negative real to a real power.
  Integer overflow and integer division by zero therefore make a
  program non-conforming, as undefined behaviour does in C; these
  become property checks.
- **Freedom of evaluation**: operands need not be evaluated
  (10.1.7), and the processor may evaluate any mathematically
  equivalent expression (10.1.5.2.4p2) subject to parentheses
  (10.1.8). A sound model must cover both short-circuit and full
  evaluation (CIVL §3.3) and must not assume one rounding order where
  reassociation is allowed.
- **Argument aliasing** (15.5.2.14): restrictions on defining an
  entity through a dummy argument while it is also accessible another
  way. Violations are common in real code (Nguyen and Irigoin) and
  should be reported as properties.
- **Definition status** (19.6.5, 19.6.6; 8.5.10 INTENT): variables
  become undefined on many events, and INTENT(OUT) dummies are
  undefined on entry. This needs undefined-value tracking.
- **Arrays**: column-major element order (9.5.3.3), sections with
  strides, assumed-shape and assumed-size dummies, sequence
  association (15.5.2.12), automatic arrays, ALLOCATABLE and POINTER,
  and array-valued intrinsics (16.9).
- **Storage association** (8.10): COMMON and EQUIVALENCE overlay
  storage across types; CBMC's byte-level memory model fits this.
- **Numeric model**: kinds (7.4.3), the numeric and bit models (16.3,
  16.4), IEEE modules (17); real and complex arithmetic maps to CBMC's
  floating-point support.
- **Characters**: fixed lengths with blank padding and truncation,
  deferred and automatic lengths.
- **Processor dependencies** (A.2, 153 items) to classify as
  configuration, nondeterminism or properties (§2.3).
- **Later**: I/O (clauses 12–13), coarrays and DO CONCURRENT
  semantics, OpenMP directives, C interoperability.

---

## 5. Decisions (taken with the user, 2026-12-05)

1. **Reference**: Fortran 2023 with Corrigendum 1, cited through
   J3/24-007, with FORTRAN 77 for deleted features (§2.1, §2.2).
   Accepted, on the condition that older revisions, FORTRAN 77 in
   particular, are supported as well (§2.6 item 1).
2. **Settings**: the four-setting policy of §2.6 with Fortran 2023 as
   the default language level. Accepted as proposed.
3. **First target code**: open. It will depend on which code samples
   we can obtain; §6.2 makes a proposal from the corpus.
4. **Tools**: installing compilers, parsers and other tools on this
   host is approved.
5. **Papers**: the three missing papers were supplied by the user and
   are summarised in §3. Still open: the ISO text, to verify the
   numbering assumption in §2.1.
6. **Parser route** (§6.3 item 1): a native parser, option (a).
   Accepted. The parser is hand-written recursive descent in C++, like
   CBMC's C++ parser (`src/cpp/parse.cpp`), not bison-generated (user
   decision, 2026-12-05). Flang serves as the test oracle (§7).
7. **First target code** (§6.3 item 2): the FORTRAN 77 libraries of
   §6.2, taken as accepted together with option (a), which names them
   as the first measurement target.

---

## 6. Parser evaluation and next steps

### 6.1 Parser evaluation (spike results)

The scripts are in `scripts/fortran-frontend-spikes/`. Its `README.md`
lists the tool versions and the commands that reproduce every number
below, and `fetch_corpus.sh` there pins the corpus revisions and
checksums.

**Corpus.** 15,062 files (5,628 fixed form, 9,434 free form):

- conformance and legacy libraries: FCVS (192 files), SLATEC (735) and
  its checks (406), MINPACK (23), QUADPACK (70), LAPACK (3,713);
- modern projects: minpack-mod, json-fortran, fpm, stdlib (424 files;
  the `.fypp` templates are skipped), DataRaceBench (168), the CIVL
  TACAS 2022 benchmarks (53);
- the gfortran test suite `gfortran.dg` (8,977).

Outside `gfortran.dg`, 5,098 of the 6,085 files are fixed form. Files
with an upper-case suffix are preprocessed with `gfortran-14 -E -cpp
-P` first, because only gfortran and Flang preprocess by themselves.

**Oracle.** `gfortran-14 -fsyntax-only -std=legacy`, one file at a
time, accepts 11,917 files. This is weaker than the reference
compilers were for Lua. A per-file run rejects every file that uses a
module defined in another file, which is why only 279 of the 946
modern-project files are in the accepted set. Many `gfortran.dg` files
contain deliberate errors. We therefore report only how many
gfortran-accepted files each candidate also accepts.

**Results** (files accepted / files gfortran accepts):

| Tool (mode) | Legacy libraries (5,130) | Modern projects (279) | `gfortran.dg` (6,508) | All (11,917) | Median s/file |
|---|---:|---:|---:|---:|---:|
| gfortran 14.2 (oracle) | | | | | 0.02 |
| Flang 20.1.2, parse only | 100.0% | 100.0% | 99.8% | 99.9% | 0.06 |
| Flang 20.1.2, semantics | 100.0% | 99.3% | 97.5% | 98.6% | 0.08 |
| Flang libraries, stand-alone helper | 100.0% | 99.3% | 97.4% | 98.6% | 0.03 |
| LFortran 0.69.0, AST | 99.1% | 100.0% | 97.6% | 98.3% | 0.02 |
| LFortran 0.69.0, ASR | 99.0% | 96.8% | 90.6% | 94.4% | 0.03 |
| fparser 0.2.5 (fparser2) | 99.0% | 98.9% | 91.4% | 94.9% | 0.29 |

fortran-src (Haskell) and the OFP grammar (ANTLR) from §3.5 were not
run: neither a Haskell tool chain nor ANTLR is installed here, and
fortran-src's own coverage claim stops at partial Fortran 2003.

Whole projects compiled in module-dependency order
(`project_sema.py`): json-fortran and minpack-mod (9 files) pass with
gfortran 9/9, Flang 9/9 and LFortran 7/9. fpm (57 files) needs
external modules such as `regex_module`, so its 4/57 for every tool is
inconclusive.

**Failure modes and fidelity.**

- *Flang.* All 13 parse failures on accepted files and 162 of the 164
  semantic failures are in `gfortran.dg`; the other 2 are DataRaceBench
  files. They were not classified further. Flang
  provides a parse tree with source provenance and, after semantics,
  symbols with their declared types, including implicitly typed ones.
  Its *typed expressions* are constant-folded:
  `flang-20 -fc1 -fdebug-unparse` prints `K = HUGE(K) + 1` as
  `k=-2147483648_4`, with only the warning "INTEGER(4) addition
  overflowed", and `i+2*3` as `i+6_4`. That removes exactly the
  defects we want to report (F2023 10.1.5.2.4p1; CIVL §3, §3.1 above).
  The parse tree itself is unfolded (`-fdebug-unparse-no-sema` keeps
  `DO 10 i=1,10`). Any Flang-based route must therefore convert from
  the parse tree and the symbols, not from typed expressions.
- *Flang resource use.* Semantic analysis builds large constants in
  full. `pr49540-1.f90` (`data b /10000000 * 0.0/`) took 17 s and
  176 MiB; `string_1.f90` (character entities with lengths near 2^31
  and 2^32) reached 4.1 GiB resident; `c_f_strpointer-3.f90` aborts
  under a 4 GiB address-space limit and took 33 s in the batch run.
  gfortran needs at most 14 MiB and 0.01 s for each of the three. Our
  first batch run of the helper with 16 parallel jobs was killed by its
  16 GiB scope limit for this reason. A Flang-based front end needs its
  own memory and time limits.
- *LFortran.* Rejects Hollerith actual arguments, as in QUADPACK's
  `call xerror(26habnormal return from dqag ,26,ier,lvl)`; this causes
  all 27 of its failures on the netlib libraries. Hollerith constants
  are a FORTRAN 66 feature that FORTRAN 77 removed (F77 A2(3)) but
  that compilers still accept. LFortran also rejects sequence
  association ("Passing a scalar argument to an array dummy argument is
  not allowed" in minpack-mod's `minpack.f90`; F2023 15.5.2.12 permits
  it) and rejects `7 / 0` with "semantic error: Division by zero",
  where a verifier must report a run-time property instead. 35 ASR
  failures on accepted files print no message; re-running two of them,
  `pr91945.f90` and `adjustl_1.f90`, ends in a segmentation fault.
  The ASR keeps both the unfolded expression and its folded value, but
  its JSON is invalid for infinities (`"r": inf`).
- *fparser.* Parse tree only: no implicit typing, kind resolution or
  name resolution. Fixed form needs `strict=True`, because the relaxed
  mode reads columns 73–80 as code; FCVS then reaches 89.1%. 24 files
  raise an internal `IndexError`. Its median of 0.29 s per file is 4
  to 15 times that of the other tools.

**Footprint and licences.**

| Route | Build-time dependency | Run-time dependency | Licence |
|---|---|---|---|
| Flang stand-alone helper (`flang-standalone/`) | `libflang-20-dev` (669 MiB installed) and `llvm-20-dev` (370 MiB) | `libLLVM.so.20.1` (`libllvm20`, 137 MiB), 17 intrinsic module files (296 KiB), the 40 MiB helper | Apache-2.0 with LLVM exception |
| Flang plugin (`flang-plugin/`) | the same headers | the `flang-20` driver (87 MiB) of exactly the release the plugin was built for | same |
| LFortran | none | conda environment, 1.4 GiB | BSD-3-Clause |
| fparser | none | Python, 20 MiB venv | BSD-3-Clause |

The stand-alone helper links Flang's parser, semantics and evaluation
libraries and does not need the `flang` driver. It agrees with the
driver's accept/reject result on 15,000 of 15,062 files. Of the
others, 54 are accepted only by the helper: most use the UNSIGNED
extension, which the driver enables only with `-funsigned` and the
spike's default feature set enables, and several are PDT tests that
the driver reports as "not yet implemented". 6 are accepted only by
the driver (IEEE tests; the spike copies only part of the driver's
target setup), and 2 abort under the 4 GiB limit (above). Flang offers
no stable C++ interface, so both Flang routes are built against one
LLVM major release and must be ported when that release changes.

**A native parser** (requested by the user; the route taken by the C,
C++ and Lua front ends). Sizes for comparison, in lines (`wc -l`):

| Implementation | Parser and lexer | Semantic analysis |
|---|---:|---:|
| CBMC `ansi-c/` | 5,612 (`parser.y` 3,827, `scanner.l` 1,785) | 11,676 (`c_typecheck_*.cpp`) |
| CBMC `cpp/` | 8,440 (`parse.cpp`, hand-written) | 13,544 (`cpp_typecheck*`) |
| LFortran 0.69.0 | 6,408 (`parser.yy` 2,912, `tokenizer.re` 1,060, `fixedform_tokenizer.cpp` 2,436) | 55,778 |
| Flang 20.1.2 | 27,179 (`lib/Parser` 17,304, `include/flang/Parser` 9,875) | 77,474 (`lib/Semantics` 53,359, `lib/Evaluate` 24,115) |

What makes Fortran harder to parse than C:

- *Source form.* In fixed form, columns 1–5 hold labels, column 6
  marks continuation, text after column 72 is ignored (F2023 6.3.3),
  and blanks are insignificant outside character context
  (6.3.3.1p2). The classic consequence is that `DO 10 I = 1.10`
  assigns to a variable `DO10I`. Flang normalises the text in a
  prescanner before parsing; LFortran has a separate 2,436-line
  fixed-form tokenizer.
- *No reserved words* (5.5.2p1). Classifying a statement needs
  lookahead over the whole statement (`IF (A) = B` is an assignment).
  LFortran's bison grammar uses GLR mode and declares 189
  shift/reduce and 189 reduce/reduce conflicts (`%expect 189`,
  `%expect-rr 189`); Flang uses backtracking parser combinators.
  CBMC's C++ parser is a precedent for a hand-written backtracking
  parser in-tree.
- *Hollerith constants*, FORMAT specifications (13.3), INCLUDE lines
  (6.4), and C preprocessing of `.F`/`.F90` files (a compiler
  convention, §2.4).

Semantic analysis dominates the cost, as it did for Go (Go plan §4.2).
For modern Fortran it covers implicit typing (8.7), host and use
association (19.5) with module information across compilation units,
generic resolution (15.5.5.2), derived types including PDTs, and
constant expressions for kinds and bounds (10.1.12). It is much
smaller for FORTRAN 77, which has no modules, generics, derived types,
pointers or allocatable arrays. Two differences from Go weaken the
case for an external checker: Fortran has no source-level standard
library to process, and CBMC must model the semantics of the 218
intrinsic procedures (16.9) on every route, since Flang supplies only
their types. A native front end also avoids the constant-folding risk
by construction, and it adds no build or run-time dependency.

### 6.2 First target code (proposal)

The corpus favours FORTRAN 77 in fixed form: the six legacy
collections are 5,130 of the 5,409 files outside `gfortran.dg` that
gfortran accepts on their own, and every parser handles them. Modern
projects mostly need a module-aware build or the fypp preprocessor
first.
Proposed order:

1. **FCVS** (192 self-checking programs) as the conformance suite,
   in the role the official test suite played for Lua. All 192 write
   their results with `WRITE` or `PRINT`, so a minimal model of output
   statements (evaluate the arguments, discard the output) is needed
   from the start.
2. **MINPACK** (23 files) and **QUADPACK** (70, with Hollerith
   arguments) as the first real libraries, then **SLATEC** and
   **LAPACK** (`COMPLEX*16`, `DOUBLE COMPLEX` and `INTEGER*4` make 900
   of its files legacy-only; §2.6 item 3).
3. The **CIVL benchmarks** (53 files, mostly free form, with expected
   verdicts) as the first verification benchmarks, once Fortran 90
   free form and modules work.

### 6.3 Decisions needed

1. **Parser route.** Whatever the route, the converter should consume
   an in-memory Fortran AST (`src/fortran/fortran_parse_tree.h`)
   rather than a tool's output format, so that a native and an
   external parser can produce the same tree (Go plan §4.3). Options:
   - *(a) Native first.* Start a native parser for FORTRAN 77 fixed
     form, measured against `flang-20 -fc1 -fdebug-unparse-no-sema`
     on the 5,130 legacy files, as Lua's parser was measured against
     `luac`. Extend it to free form and Fortran 90 and later
     incrementally. Decide about an external checker for modern
     semantics once that data exists, keeping the Flang helper spike
     as the fallback and as a test oracle.
   - *(b) Flang helper first* (the Go route): build the stand-alone
     helper when `libflang-20-dev` is present, convert from its parse
     tree and symbols, and keep a native parser as a later option.
   - LFortran and fparser are not recommended as primary parsers, for
     the reasons in §6.1.

   Recommendation: (a). It matches the proposed first target, adds no
   dependency, preserves defects by construction, and fits CBMC's C
   and C++ front ends. The main risk is the effort of modern Fortran
   semantics, which (a) postpones to a decision point with data.
2. **First target code**: the order in §6.2.

Both were decided on 2026-12-05 (§5 items 6 and 7): option (a), with a
hand-written recursive-descent parser; §7 describes it.

---

## 7. Native parser

### 7.1 Design

The parser is in `src/fortran/` and has no dependency outside CBMC.

- **Source form** (`fortran_source.{h,cpp}`): splits fixed-form or
  free-form source into statements (F2023 6.3) and replaces INCLUDE
  lines by the included statements (6.4). The form follows the file
  suffix, as compilers do. Outside character context it lower-cases
  letters and, in fixed form, removes blanks (6.3.3.1p2); in free form
  it reduces each run of blanks to one. Character literals and
  Hollerith constants keep their characters, including the blanks up
  to column 72 when a fixed-form literal is continued. Hollerith
  constants are recognised here, with the rules Flang's prescanner uses
  (`flang/lib/Parser/prescan.cpp`): not after a name (`DO 10 H = ...`)
  and not after a `*` unless the statement has a `/` (`CHARACTER*2 H`
  versus `DATA C/N*2H  /`). Compiler directives (`CDIR$`, `!DIR$`) are
  comments.
- **C preprocessing** (`fortran_preprocess.{h,cpp}`): files with an
  upper-case suffix (`.F`, `.F90`, ...) or `.fpp`, as with compilers,
  and, as with Flang, files with a line starting with `#`, go through
  the C preprocessor CBMC is configured to use (gcc or clang) in
  traditional mode, which is what gfortran's `-cpp` does: `//` and
  apostrophes are left alone. The C preprocessor's own macros are
  removed (`-undef`); instead, gfortran's predefined macros are defined
  (`__GFORTRAN__`, `__GNUC__` of gfortran 14.2.0, `__GFC_REAL_16__` and
  the other kind macros, `__SIZEOF_POINTER__` and the other size and
  byte-order macros), with values from CBMC's target configuration, so
  that code that selects compiler-specific paths sees one compiler,
  the one whose extensions the front end accepts. Flang's macros
  (`__flang__`) are not defined, nor is `__CPROVER__`, as with goto-cc;
  `-D__CPROVER__` restores it. CBMC's architecture macros for C
  (`__x86_64__`, ...) are not defined, since gfortran does not define
  them; `-D`, `-U` and `-I` apply as for C. With the excluded macros
  (`__PIC__`, `__PIE__`, `__BIGGEST_ALIGNMENT__` and the date and
  file macros) left out, the macro names, and the values of the size
  macros and `_LP64`, equal those of `gfortran-14 -cpp -E -dM` with
  `-m64` (CBMC's default on x86_64) and with `-m32` (`--32`). The
  prescanner reads the line markers of the output, so positions refer
  to the original files and to headers included with `#include`.
- **Parser** (`fortran_parser*.cpp`): recursive descent over the
  normalised characters of one statement, like CBMC's C++ parser.
  Because keywords are not reserved (5.5.2p1) and fixed form has no
  significant blanks, statements cannot be tokenised before they are
  classified. The parser tries the statement forms that the leading
  letters allow and backtracks on a mismatch. A statement that parses
  as an assignment is one, so `DO 10 I = 1.10` assigns to `DO10I`.
  Keywords may run into names in fixed form (`INTEGERX`) but not in
  free form, and the optional blanks of 6.3.2.2 (`GO TO`, `END IF`)
  are accepted in both. The parser checks the statement order of R504,
  R505 and R509.
- **Parse tree** (`fortran_parse_tree.{h,cpp}`): program units with
  their statements in source order, and a nested view of the same
  statements by construct. Like a compiler's parse tree before
  semantic analysis, it leaves to name resolution what only
  declarations decide: `a(i)` is a part reference whether `a` is an
  array or a function, and `f(x) = e` is an assignment even where it
  defines a statement function. Parentheses are kept, since they
  constrain evaluation (10.1.8). The nesting of constructs and their
  names are checked (R1101-R1160), labelled DO loops included.
- **Coverage**: FORTRAN 77 to Fortran 2018 and the Fortran 2023
  additions in the corpus: derived types with type parameters and
  type-bound procedures, enumerations, interfaces, modules and
  submodules, WHERE, FORALL, DO CONCURRENT, BLOCK, ASSOCIATE, SELECT
  TYPE, SELECT RANK, CRITICAL, coarrays and image control statements.
  Besides statement order and construct nesting, the parser checks the
  syntax rules that Flang's parser checks for specifier lists of
  input/output and allocation statements, FORMAT specifications (13.3),
  array and coarray specifications, pointer initialisation and
  assignment bounds, type parameter definitions and procedure
  components.
- **Extensions**, accepted as gfortran and Flang accept them: Hollerith
  constants, `REAL*8` and other `*n` sizes, `DOUBLE COMPLEX`, `BYTE`,
  `UNSIGNED` and `1u` literals, Cray pointers, `%VAL`, `%REF`, `%LOC`,
  DEC initialisation `INTEGER X /1/`, tab-format lines, debugging lines
  (`D` in column 1, as comments), `<>` for `/=`, repeated `.NOT.`, a
  sign after a binary operator (`a*-b`, with Flang's grouping), `Q`
  exponents, edit descriptors without a width, and `(x, y)` with
  arbitrary expressions as a complex constructor. `.XOR.` and
  abbreviations such as `.A.` are parsed as defined operators, as
  Flang does by default.

`cbmc --show-parse-tree` prints the parse tree as free-form source.

### 7.2 Testing against Flang

`scripts/fortran-frontend/check_native_parser.py` compares, for each
file, Flang's parse-tree dump (`flang-20 -fc1
-fdebug-dump-parse-tree-no-sema`) of the original source with Flang's
dump of the source that `cbmc --show-parse-tree` prints. The dumps have
no source positions, so they are equal exactly when the native parser
recognised the same statements, tokens and expression structure as
Flang. The printer adds parentheses only where the parse tree's
grouping differs from what precedence gives, so a grouping error shows
up as an extra `Parentheses` node. A file is valid if Flang parses it.
Unit tests (`unit/fortran/`) cover the source-form rules and operator
precedence, and regression tests (`regression/fortran/`) the
`--show-parse-tree` output and error messages.

### 7.3 Results (2026-12-05)

`check_native_parser.py --group all` on the corpus of §6.1, after the
commits that added the Fortran 2003-2018 constructs and C
preprocessing:

| Group | Files | Valid | Accepted | Same dump | False rejections | False acceptances |
|---|---:|---:|---:|---:|---:|---:|
| Legacy libraries | 5,139 | 5,139 | 5,139 | 5,139 | 0 | 0 |
| Modern projects | 946 | 938 | 937 | 937 | 1 | 0 |
| `gfortran.dg` | 8,977 | 8,647 | 8,539 | 8,538 | 108 | 17 |
| All | 15,062 | 14,724 | 14,615 | 14,614 | 109 | 17 |

All files of the legacy libraries, the CIVL benchmarks, DataRaceBench,
json-fortran, minpack-mod and stdlib parse, and all fpm files but one,
a free-form file with the suffix `.f` (fpm's manifest sets its form).
The 187 corpus files that need preprocessing (an upper-case suffix or a
`#` line) were also checked in their original form, which Flang
preprocesses itself (with `-cpp` and CBMC's predefined macros instead
of its own): all 182 that Flang accepts give identical dumps (rerun at
`2c6cf32ef5`; the earlier run counted 186 and 181). The one accepted file whose dump
differs, `gfortran.dg/dtio_14.f90`, shows a Flang defect: Flang's own
dump lower-cases the characters of the literal `4_"  Charlie ..."`.
Flang 20 also lower-cases Hollerith constants in free-form source, so
the checker compares those without case. `cbmc --show-parse-tree` takes
0.03 s for the largest legacy file, `lapack/CBLAS/testing/c_zblat3.f`
(127 KB, 3,523 lines), and 0.01 s for a one-line file.

The false rejections are, in order of frequency: DEC
`STRUCTURE`/`RECORD` (an extension; 39 messages "expected a construct"
or "expected a program unit statement"), `CHANGE TEAM` constructs (20),
and smaller items.
Six of them are deliberate, each in 2 files: `WRITE` with `END=`
(C1222), coarray components without a deferred coshape, and the DEC
`READONLY` specifier, which Flang's parser leaves to semantic
analysis.

The false acceptances are `gfortran.dg` tests that expect a diagnostic
and that Flang rejects in its parser but we would leave to semantic
analysis, such as coarray rules (6 files), comparisons of character
and Hollerith operands (3), and form feeds in the source, which Flang
rejects and gfortran accepts (2).

### 7.4 Next steps

1. `CHANGE TEAM`; DEC `STRUCTURE` if target code needs it.
2. Language-level settings (§2.6): reject or diagnose the deleted and
   obsolescent features according to `--f77` ... `--f2023`; the parser
   currently accepts all levels.
3. Semantic analysis and conversion to GOTO programs for FORTRAN 77,
   starting with FCVS (§6.2): begun, see §8.
4. Code shared with the C and C++ front-ends, and small Fortran-only
   fixes found while comparing them: see
   `fortran-parser-shared-code.md`. Not urgent.

## 8. Conversion to GOTO programs

`fortran_typecheckt` (`src/fortran/fortran_typecheck*.cpp`) converts
the main programs, external subroutines and external functions of a
file into symbols and code that `goto_convert` turns into GOTO
programs, applies the DATA statements of block data program units, and
converts modules with their module procedures, and internal procedures.
Submodules, derived types, generic interfaces and array features of
Fortran 90 and later (sections, whole-array operations, assumed shape,
allocatables, pointers) are not converted yet.

### 8.1 Representation

* **Names** follow gfortran, so that Fortran and C code link: an
  external procedure `p` is the function `p_`, the main program is
  `MAIN__`, a common block `/b/` is `b_` and blank common `__BLNK__`,
  a module variable or procedure `x` of module `m` is `__m_MOD_x`.
  Local entities of `p_` are `p_::name`; an internal procedure `q` of
  `p_` is `p_::q`. `__CPROVER_start` initializes the static objects and
  calls `MAIN__`.
* **Scopes**: each program unit has its entities; a specification
  statement declares a local entity, and a reference to a name that the
  unit does not declare is to the host's entity if the host has one
  (host association, F2023 19.5.1.4). An internal procedure references
  the symbols of its host directly: symex resolves them to the host's
  instance that called it. A module records its public entities in a
  symbol `__fortran_module_m`, from which USE creates local entities
  that name the module's symbols, with ONLY and renaming (F2023
  14.2.2).
* **Types**: INTEGER(k) is a signed bit vector of 8k bits, REAL(4),
  REAL(8) and REAL(16) the IEEE binary formats of 4, 8 and 16 bytes,
  REAL(10) on x86 gfortran's x87 extended precision (in 16 bytes on
  x86_64 and x32, 12 on i386, as CBMC's C `long double` there),
  COMPLEX(k) CBMC's complex type of two REAL(k) parts, LOGICAL(k) a
  `c_bool` of 8k bits, and CHARACTER(len=n) an array of n bytes. REAL
  and COMPLEX values compare as IEEE numbers. Mathematical intrinsics
  call the function of the C library for the C type with the same
  representation (`sqrtf`, `sqrt`, `sqrtl`); for REAL(16) on x86,
  where `long double` is the x87 format, it is the `_Float128` function
  (`sqrtf128`), which gfortran calls too.
* **Arguments** are passed by reference, as gfortran passes them: each
  dummy argument is a pointer to its type (to the first element, for
  an array; to the first character, for CHARACTER), and the lengths of
  CHARACTER arguments follow the others as hidden `size_t` arguments.
  A CHARACTER function takes a pointer to its result and the result's
  length as its first two arguments. An expression is passed as a
  temporary; a substring and an array element are passed by reference.
  Procedures that no Fortran file defines are declared as C functions
  with the types of the first reference. A procedure that is an actual
  argument is passed as a function pointer, a specific intrinsic
  function as a generated function that takes its arguments by
  reference; a dummy argument is a dummy procedure if it has the
  EXTERNAL attribute or is referenced as a procedure (F2023 15.2.2.4),
  and a reference to it calls through the pointer with the interface of
  the reference.
* **CHARACTER data** are objects of type `unsignedbv 8` array of their
  length, which need not be constant (assumed-length dummies and
  results, substrings with variable points). Assignment, comparison,
  concatenation and INDEX call generated functions that loop over the
  characters, as gfortran calls its run-time library; values that are
  not variables (concatenations, function results, CHAR) are temporary
  objects that goto_convert declares for the statement, and literals
  are static objects. Substring points are checked under
  `--bounds-check`.
* **ENTRY**: as in gfortran, a subprogram with ENTRY statements is a
  master function that takes the index of the entry point, a buffer for
  the result of a function, and the dummies of all entry points; the
  function of each entry point passes its own arguments and null
  pointers for the others. The result variables are storage associated
  through the buffer (F2023 15.6.2.6).
* **Arrays** are one-dimensional arrays in column-major order; a
  subscript becomes the offset from the first element. A dummy array
  may be adjustable or assumed-size. An automatic object (a local array
  or CHARACTER variable whose bounds or length are not constant, F2023
  8.3.1) is declared after the code on entry, with its number of
  elements in a variable, as the C front-end declares arrays of
  variable length.
* **Storage association**: a common block, and an equivalence class not
  in common, is an array of bytes; each object in it is accessed
  through a pointer at its offset. Units may declare a block with
  different objects (F2023 8.10.2.5).
* **Initial values**: variables are undefined until defined (F2023
  19.6), so static storage without an initial value is nondeterministic.
  DATA statements, also those of block data program units, become
  assignments in a constructor function, which `__CPROVER_initialize`
  calls before the program starts; this works for any designator,
  including objects in common blocks and equivalence classes.
* **Restrictions on executions** that the standard states and CBMC's
  generic checks cannot see are assertions: each subscript within the
  bounds of its dimension (F2023 9.5.3.1, under `--bounds-check`), and
  no INTEGER zero raised to a negative power (F2023 10.1.5.2.4, under
  `--div-by-zero-check`). The bounds of adjustable arrays are evaluated
  on entry (F2023 8.5.8.2).
* **Control flow**: DO loops run for the iteration count of F77 11.10.3
  and F2023 11.1.7.4.1, computed when the loop starts; labels are code
  labels; computed, assigned and arithmetic-IF branches are
  conditional jumps. STOP is an assumption that cannot hold, which ends
  every execution there.
* **Input/output** is not modelled. The output list is evaluated (so
  checks of subscripts apply) and discarded, and output succeeds. The
  input is unknown: READ gives its variables nondeterministic values,
  and may meet an error, end-of-file or end-of-record condition that
  IOSTAT=, ERR=, END= or EOR= handles; a condition that the statement
  does not handle ends the execution (F2023 12.11). INQUIRE gives the
  variables of its specifiers nondeterministic values.
* **Intrinsics**: the arithmetic and conversion functions are
  expressions; `**` with an INTEGER exponent is a generated function
  that multiplies; the mathematical functions call the C library, whose
  CBMC models are partly over-approximations (sin and cos give any
  value in [-1, 1]; atan, tan, sinh and others have no model).
* **Constant expressions** (F2023 10.1.12) convert as other expressions
  and are then folded by the simplifier with the rounding mode bound to
  nearest (17.4); COMPLEX arithmetic and conversions fold part by part,
  with the operations that `remove_complex` lowers them to at execution
  time. `**` with an INTEGER exponent performs the generated function's
  multiplications during translation, so that a constant has the value
  that the same expression has at execution time (gfortran's constant
  folding rounds correctly instead, which can differ in the last bits).
  An INTEGER operation or conversion whose value its kind cannot
  represent is an error there (10.1.5.2.4), rather than wrapping around.
  The operations that call the C library (`**` with a REAL or COMPLEX
  exponent, SQRT, EXP, ABS of a COMPLEX value, ...) are not evaluated
  during translation; a constant expression that needs one is an
  error.

### 8.2 FCVS

`integration/fortran-fcvs/run_fcvs.py` makes each failure report of an
FCVS program an assertion and runs CBMC on all 192 programs; its
`README.md` records and explains the results. With the front-end at the
commit that last updated it, 103 programs pass, 14 have only inspection
tests, and 72 reach failure reports: because input/output is not
modelled (30), because the C library's models of mathematical functions
are over-approximations or missing (41), or by design (FM001). 3 time
out; none fails to convert.

### 8.3 Architectural review

Several limitations that would each have needed point fixes had one
cause each, and were removed together:

1. CHARACTER values were arrays of constant length built character by
   character. As objects of any length whose operations call generated
   functions, passed as gfortran passes them, they gave assumed-length
   dummies and results, variable substrings, CHARACTER functions,
   substrings passed by reference, hidden lengths for C, and substrings
   in DATA.
2. Initial values were built per kind of storage (local arrays, byte
   updates of common blocks). DATA as assignments through ordinary
   designators, in a constructor, covers every designator and BLOCK
   DATA; undefined initial values became nondeterministic.
3. The standard's restrictions on executions that CBMC's generic checks
   cannot see (per-dimension subscripts of arrays stored in one
   dimension, substring points, zero to a negative power) became one
   mechanism: assertions in statement expressions, under CBMC's options.
4. One flat set of entities per unit became scopes with a host, which
   gave modules, module procedures, internal procedures and USE.
5. Procedure references share one argument lowering (by reference,
   hidden lengths, a leading CHARACTER result), with dummy procedures as
   function pointers, wrappers for specific intrinsics, and master
   functions for ENTRY.

Remaining structural issues, each of which would cover a group of
features rather than one:

* Arrays are stored in one dimension and their shape is known only to
  the front-end. Assumed-shape dummies, array sections as arguments,
  allocatable and pointer arrays all need array descriptors (base
  address, bounds, strides), as gfortran passes them; one descriptor
  representation would serve all of them.
* Whole-array expressions, elemental intrinsics, WHERE and FORALL all
  need loops over elements. A scalarizer that turns an array expression
  into a loop of scalar expressions, as compilers do, would be the one
  mechanism for them.
* Interfaces are computed by processing a unit's specification part a
  second time (in a scratch symbol table for external procedures, with
  DATA skipped for contained ones). Declaring the specification parts of
  all units once, before converting any body, would avoid this.
* Input/output is not modelled. A model of formatted transfer, at least
  for internal files, would turn many of FCVS's input/output tests into
  checks.
* Module information is a symbol in the symbol table, which goto-cc's
  linking of separately compiled files does not carry over yet.

### 8.4 Conversion sweep over the corpus

Each of the 15,062 files of the corpus (§6.1) was converted on its own
with `cbmc --show-goto-functions`, with 2 GiB of address space and
120 seconds per file. A file that converts has GOTO functions; that says
nothing about whether verifying it would succeed. Files that use modules
from other files fail with "module 'X' is not known" in this setting.

| | before | after |
| --- | --- | --- |
| converted | 6,095 | 6,722 |
| error reported | 8,453 | 7,910 |
| parse error | 429 | 429 |
| crash | 84 | 0 |
| out of time or memory | 1 | 1 |

"Before" is the front-end at the commit "Fortran: automatic objects",
"after" at "Fortran: the standard's intrinsic procedures, also those not
supported". LAPACK went from 3,186 to 3,418 of 3,713 files, SLATEC from
729 to all 735, the gfortran tests from 1,433 to 1,823 of 8,977. 89
files that converted before now report a standard intrinsic that is not
implemented, which they had called as an external procedure without a
body. The file that runs out of memory is a gfortran test with a DATA
statement of 10,000,000 elements, which become as many assignments.

The crashes and the misleading errors had a few causes, each removed as a
whole:

1. The first statement of a unit was taken to be its unit statement. A
   main program need not have a PROGRAM statement, and may consist of
   its END statement alone (R1401). `first_statement()` and
   `has_unit_statement()` of `fortran_program_unitt` replace the
   assumption: 73 crashes, and 567 files whose first specification
   statement was converted as an executable one.
2. Specification expressions converted in the order of the statements,
   before storage association was known. An expression that must be
   constant now converts with `constant_only`, in which a reference to a
   variable or a procedure throws before it has any effect; the other
   bounds and lengths convert after the common blocks and equivalence
   classes have their layout, on demand when another declaration refers
   to them. This removed the crashes on objects in common in bounds and
   lengths, and made a later COMMON or EQUIVALENCE statement apply to an
   object that an earlier bound refers to.
3. A name was an intrinsic procedure only if the front-end implemented
   it. `is_standard_intrinsic` holds the names of Tables 16.1 to 16.3,
   functions apart from subroutines, so that a reference resolves as
   15.5.5.4 says: 179 files whose error was "'X' has no type" now name
   the intrinsic they need.
4. Inquiry functions take the type of their argument without referring
   to it, so they are constant expressions also about variables; with
   them came KIND, SELECTED_INT_KIND, SELECTED_REAL_KIND and the numeric
   model inquiries, and keyword and KIND arguments of intrinsic
   functions (F2023 Table 16.1), which LAPACK uses in
   `CMPLX(..., KIND=DP)` in 182 files.

The FCVS outcomes of §8.2 did not change with these commits (run at
"Fortran: keyword and KIND arguments of intrinsic functions"; all 192
programs still convert at the last commit). After the merge of CBMC's
develop branch and REAL(10) ("Fortran: REAL(10), x87 extended precision
on x86"), 6,726 files convert, none crashes, and FM812 passes in time,
so that 103 FCVS programs pass.

The largest groups of remaining errors are features: derived types
(2,049 files), attributes in type declarations (908: ALLOCATABLE 439,
POINTER 173, TARGET 108, OPTIONAL 73, VALUE 60), INTERFACE blocks (591),
unsupported intrinsics (538: ANY 63, LEN_TRIM 31, CPU_TIME 26, TRANSFER
26, TRIM 25, CEILING 22), whole-array assignment (448), named constant
arrays (276) and intrinsic modules (217). Array descriptors and a
scalarizer (§8.3) are the common mechanism of ALLOCATABLE, POINTER,
assumed shape, whole-array assignment and the array intrinsics.
