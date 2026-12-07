# Fortran parser: code shared with the C and C++ front-ends

Written on branch `fortran-frontend`. Work started at commit
`c1c7627b62`; while it was written, HEAD moved to `2c6cf32ef5`, whose
two new commits (`10202a8df6`, `2c6cf32ef5`) add
`config.ansi_c.arch_defines`. All `file:line` citations refer to
`2c6cf32ef5`. Of the cited files, only `src/ansi-c/c_preprocess.cpp`,
`src/fortran/fortran_preprocess.cpp` and `src/util/config.{h,cpp}`
differ from `c1c7627b62`, and their citations were rechecked. Nothing
was built or run; statements about behaviour come from reading the
code unless marked otherwise.

**Status:** the recommendations of section 4, steps 1 to 3, are
implemented on the same branch, with citations in this document left
as they were at `2c6cf32ef5`:

- Step 1 (Fortran only): `22b57cb899` (error classes),
  `cfae0f6d61` (working directory), `7a92d34f81` (character classes),
  `cc9caf7f4f` (`preprocess`). Implementing `preprocess` showed that
  every preprocessed Fortran file produced four gcc warnings and a note
  about predefined macros; `fb2c95853e` removes them.
- Step 2: `05b3c55281` moves `error_parse` to
  `util/preprocessor_diagnostics.{h,cpp}` as
  `report_preprocessor_diagnostics`; `10b44f4b58` uses it for Fortran.
- Step 3: `39b7889a44` pins `preprocessor_line` on markers recorded
  from gcc 13.3.0 and clang 18.1.3; `91ab7061ee` moves
  `unescape_string` to `util`; `28d9afc181` adds `parse_line_marker`
  in `util/line_marker.{h,cpp}`, with `preprocessor_line` as a wrapper.
  A `\"` no longer ends the file name, which fixes an invariant
  failure for C files whose path contains a double quote.
  `4e8cae9be4` uses it for Fortran and ignores passed-on directives
  such as `#pragma` with a warning, as gfortran does.
- Observations of 2.5: `e87dc0a7f8` adds `-U` to cbmc and
  goto-analyzer and passes it to the gcc/clang, Visual Studio and ARM
  preprocessors; `7ee52046e1` makes `--include` take its file name,
  which it never did; `b79dcd3e0b` passes `--include` files and
  `preprocessor_options` in Fortran. `0779ef5b8b` adds a unit test
  missing from `unit/Makefile`.

The two items the document leaves open followed: `208ed5991b`
implements `modules_provided` and `dependencies` (2.6), naming Fortran
modules `m.mod` and submodules `a@s.smod` as gfortran names its module
files, and `03adff450d` searches `INCLUDE` files as gfortran 14 does
(2.8): in the directory of the file being compiled, then in the `-I`
directories, and not in the working directory.

## 1. Summary

The Fortran parser follows the approach of `src/cpp/parse.cpp`
(hand-written recursive descent with backtracking) but shares no code
with it: it has no token buffer, does not derive from `parsert`, and
builds its own parse tree. Recommendations:

- **Share, as standalone commits:** parsing of preprocessor line
  markers (`# 12 "file"`, 2.4) and the parser for gcc/clang
  diagnostics in `c_preprocess.cpp` (2.5), both moved into
  `src/util/`. Line markers have the most value and the most risk
  for C.
- **Fortran-only changes that reuse existing shared code:** derive
  the Fortran error classes from `invalid_source_file_exceptiont`
  (2.2), set the working directory in source locations (2.3), and
  override `languaget::preprocess` (2.6).
- **Do not share:** the token buffer (2.1), `parsert` (2.2), the
  preprocessor command line (2.5), `languaget` boilerplate (2.6),
  parse trees and their printing (2.7), and the prescanner (3).

## 2. Candidates

### 2.1 Token buffer with mark and backtrack

C++: `cpp_token_buffert` (`cpp_token_buffer.h:24-81`) pulls tokens
lazily from the flex-generated C scanner `yyansi_clex`
(`cpp_token_buffer.cpp:71-94`) and owns an `ansi_c_parsert` for it
(`cpp_token_buffer.h:27-39,67`). A mark is a token index
(`cpp_token_buffer.cpp:96-104`); `Replace` and `Insert` rewrite
tokens (`cpp_token_buffer.cpp:106-124`). Rules return `false` on a
mismatch and restore marks explicitly, e.g. `parse.cpp:919-938`.

Fortran: there are no tokens. Keywords are not reserved and fixed-form
blanks are insignificant, so a statement cannot be tokenised before it
is classified (`fortran_parser_class.h:12-20`). The parser works on
the normalised characters of one statement
(`fortran_source.h:49-71`, `fortran_parser_class.h:56-61`). A mark is
the offset `pos`, saved and restored by `attempt`; a mismatch throws
`mismatcht` (`fortran_parser_class.h:50-52,114-128`).

Only the idea is shared: without the C scanner, a common class would
be an index into a vector, about ten lines (estimate), like the one in
`mini_c_parser.cpp:29-48`. **Recommendation: do not share.**

### 2.2 Parser base class and error reporting

`parsert` (`parser.h:24-153`) is flex and bison glue: the input stream
and `read` for `YY_INPUT` (`parser.h:27,46-60,164-186`), the bison
value stack (`parser.h:31,155-162`), line and column counters, a
current location (`parser.h:111-126`) and `parse_error`
(`parser.cpp:30-46`), used by the flex-based parsers and by
`cpp_parsert` (`cpp_parser.h:24`). `parse.cpp` reports its own errors:
the next four tokens with file and line but no column
(`parse.cpp:496-529`, `cpp_token.h:19-26`); it then skips to `;`, up
to 10 errors (`parse.cpp:202,531-548,8416-8434`).

Fortran: `fail` keeps the message from the furthest position any
alternative reached (`fortran_parser.cpp:222-230,461-463`); locations
include the column (`fortran_parser.cpp:232-241`). Errors are
`fortran_syntax_errort` (`fortran_parser.h:22-30`) and
`fortran_source_errort` (`fortran_source.h:84-92`), both
`std::runtime_error` plus a location, caught in
`fortran_language.cpp:77-88`. Parsing stops at the first error.

Apart from a message handler and a location, the Fortran parser would
use nothing in `parsert`. **Recommendation: do not derive from
`parsert`.** `util` already has `invalid_source_file_exceptiont`
(`exception_utils.h:171-191`), reported with its location by
`typecheckt` (`typecheck.cpp:41-45`) and used on 81 lines of
`src/**/*.cpp` (`rg` count). Fortran-only: derive both Fortran error
classes from it, keeping their names for the unit tests
(`unit/fortran/fortran_parser.cpp:202-283`).

### 2.3 Source-location bookkeeping

`parsert::set_file` sets file and working directory (`parser.h:84-89`).
Fortran keeps a position per character and a file table
(`fortran_source.h:41-47,61-62,75`); its locations have file, line and
column but no working directory (`fortran_source.cpp:82-91`), as in
Python (`python_converter.cpp:644-658`). The working directory is read
by `source_locationt::full_path` (`source_location.cpp:88-98`), JSON
and XML output (`json_irep.cpp:143-144`, `xml_irep.cpp:101-103`) and
`djb_manglert` (`name_mangler.cpp:34-41`).
Inference: no effect until Fortran creates symbols
(`fortran_language.cpp:99-108`). **Recommendation: no shared
abstraction;** set the working directory as `parsert::set_file` does.

### 2.4 Line markers

C: flex rules for `cpplineno` (`scanner.l:236-237,334-337,353-356`
and others) call `preprocessor_line` (`preprocessor_line.cpp:21-77`).
Blanks may precede `#` (`scanner.l:236`); any word starting with `l`
is skipped (`preprocessor_line.cpp:39-43`); the file name runs to the
next `"` and is unescaped with C rules (`preprocessor_line.cpp:69-76`,
via `ansi-c/literals/unescape_string`). The scanner subtracts one for
the marker's newline (`scanner.l:355`). `#pragma` has rules, `#ident`,
`#define` and `#undef` are ignored (`scanner.l:449-451`), other
directives are errors (`scanner.l:470-473`).

Fortran: `read_line_markers` (`fortran_source.cpp:562-608`) runs on
whole lines before source-form processing. `#` must be in column 1
(line 571) and `line` is matched exactly (578). The file name runs to
the next `"` without unescaping (594-603) and is interned in
`result.files` (598-602). Other `#` lines stay (584-587) and are
rejected as "preprocessor directive in a file not preprocessed"
(625-626, 730-731).

Differences found by reading (not tested):

- GCC writes `\` and `"` in marker file names as `\\` and `\"`
  (recalled, not verified here). C unescapes, Fortran does not, so
  Windows paths would be wrong in Fortran locations.
- Both stop at the first `"`, so a name containing `\"` is cut short.
- Directives the preprocessor passes through, such as `#pragma`
  (expected GCC behaviour, not tested), are handled or ignored by C
  and give a misleading error in Fortran.

Shared form: a pure function in `util`, e.g. `util/line_marker.h` with
`std::optional<line_markert> parse_line_marker(std::string_view)`,
returning the line and an optional file name. `preprocessor_line`
becomes a wrapper around it; `read_line_markers` calls it per line.
`util` may not include `ansi-c/literals`
(`src/util/module_dependencies.txt`), so the function needs its own
unescaping or `unescape_string` moves to `util`. Using
`ansi-c/literals` from Fortran instead would link Fortran against the
`ansi-c` library (`src/ansi-c/CMakeLists.txt:125-132`), which
`src/fortran/CMakeLists.txt` avoids today.

Cost (estimate): about 80 new lines with tests and 20 changed lines in
`ansi-c`. Risk: every C and C++ file goes through
`preprocessor_line`, and output from gcc, clang, cl, armcc and
CodeWarrior must parse as before; `unit/ansi-c/` has no test for it.
**Recommendation: share later,** as standalone commits, after tests
that pin the current C behaviour.

### 2.5 Invoking the system preprocessor

C dispatches to five back ends (`c_preprocess.cpp:200-232`). For gcc
and clang (`c_preprocess.cpp:435-666`): `.i` pass-through (442-443),
`-E -D__CPROVER__` (457-458), target flags (460-506), `-std=` (508-615),
`arch_defines`, `-D`, `-I`, `-include`, `preprocessor_options`
(617-633), stderr to a temporary file (448, 653), and `error_parse`
(656-657), which turns `file:line:` diagnostics into messages with
locations (22-151). Stdin is first copied to a temporary file
(154-177).

Fortran (`fortran_preprocess.cpp:130-225`): gcc or clang only
(139-155); a temporary copy if the path does not exist (157-166), with
markers renamed back (212-223); `-traditional-cpp -undef` and
gfortran's macros instead of `-D__CPROVER__` and target flags (65-128,
168-182); `-D`, `-U`, `-I`, but not `arch_defines` (183-190); stderr
to a temporary file (193-195), forwarded without locations (197-205).
Python runs `python3` the same way
(`python_language.cpp:120-155,339-355`).

The command lines share only the program choice and the `-D`/`-I`
loops, about ten lines (estimate). Running with a temporary stderr
file and forwarding it takes about 15 lines (estimate) in each of four
C back ends, in Fortran and in Python (two runs, one of which forwards
stderr). Only C parses diagnostics. **Recommendations:**

- Move `error_parse` and `error_parse_line` (static,
  `c_preprocess.cpp:22-151`) unchanged to `util`, e.g.
  `util/preprocessor_diagnostics.{h,cpp}`, and use them in Fortran.
  A pure move for C (low risk); Fortran gains locations for
  `#include` and `#error` diagnostics. Where Fortran preprocesses a
  temporary copy, it must replace the copy's name in them as it does
  in markers. **Share; not urgent.**
- A `util/run.h` helper returning stderr: about ten lines saved per
  site (estimate), but it touches all C back ends. **Not now.**
- Command lines: **do not share.** Fortran deliberately uses
  traditional mode and gfortran's macros; the settings are already
  shared through `configt`.

Observations for the author to judge: `cbmc` accepts `-D`, `-I` and
`--include` but not `-U` (`config.h:25`, `config.cpp:913-916,944`);
only `goto-cc` sets `undefines` (e.g. `gcc_mode.cpp:699`), so the `-U`
loop has no effect in `cbmc`, while `fortran_preprocess.h:36-38` says
`-U` applies. Fortran ignores `include_files` and
`preprocessor_options` (C: `c_preprocess.cpp:626-633`); C's gcc path
ignores `undefines`.

### 2.6 `languaget` wiring and boilerplate

C (`ansi_c_language.cpp:31-107`) and C++ (`cpp_language.cpp:51-116`)
override `preprocess`, which `cbmc --preprocess`
(`cbmc_parse_options.cpp:898`) and `goto-cc -E` (`compile.cpp:518`)
call, and `parse` calls it before parsing. C, C++, Python and
Statement List implement `modules_provided` with the same line,
`get_base_name(parse_path, true)` (`ansi_c_language.cpp:31-34`,
`cpp_language.cpp:51-54`, `python_language.cpp:32-35`,
`statement_list_language.cpp:139-142`).

Fortran decides about preprocessing inside `parse`
(`fortran_language.cpp:51-90`) and has no `preprocess` override, so
`cbmc --preprocess x.F90` runs the default (`language.h:46-57`),
which writes nothing and reports success. (Tested after this was
written: `cbmc --preprocess a.F` printed only the version line and
exited with 0.)
Without `modules_provided`, Fortran files are typechecked with an
empty module name (`language_file.cpp:136-150`).

A shared base in `langapi` would save about four lines in each of
four front ends (estimate). **Recommendation: do not share.**
Fortran-only: override `preprocess`. Leave `modules_provided` open;
one idea is to map Fortran `MODULE` and `USE` onto `modules_provided`
and `dependencies`, which `typecheck_module` uses to order
typechecking (`language_file.cpp:239-290`).

### 2.7 Parse trees and printing

C and C++ print ireps (`ansi_c_declaration.cpp:63-88`,
`cpp_language.cpp:144-148`), Python its JSON AST
(`python_parse_tree.cpp:8-11`), Statement List has its own printer
(`statement_list_parse_tree_io.h:21`). Fortran's tree is made of
owning structs with `std::variant`, not ireps
(`fortran_parse_tree.h:785-841`), printed as free-form Fortran
(`fortran_parse_tree.cpp:1377-1388`). Only the virtual `show_parse` is
common. **Recommendation: do not share.**

### 2.8 Other findings

- Fortran-internal duplication: `is_letter`, `is_digit` and
  `is_name_char` are `static` in `fortran_parser.cpp:21-34`,
  `fortran_parser_decl.cpp:23-31`, `fortran_parser_exec.cpp:19-22`,
  `fortran_parser_expr.cpp:35-48` and `fortran_source.cpp:93-111`.
  One internal header would do; C's character classes are flex
  patterns (`scanner.l:203-210`).
- `load_include` searches the including file's directory and the
  working directory (`fortran_language.cpp:25-49`), not
  `config.ansi_c.include_paths`; the gfortran manual says `-I` also
  applies to `INCLUDE` lines (recalled, not rechecked). Fortran-only.

## 3. What should not be shared

- The prescanner (`fortran_source.cpp:9-37,610-786`): fixed form with
  columns 1-72, continuation and comment lines, Hollerith constants,
  `INCLUDE` lines. These are Fortran source-form rules (F2023 6.3,
  6.4) with no C equivalent.
- Statement classification and keyword matching without reserved
  words (`fortran_parser.cpp:101-127,292-331,336-463`), the
  furthest-position error rule, which depends on exception-based
  backtracking within one statement, and the expression grammars
  (`fortran_parser_expr.cpp:101-320`, `parse.cpp:4865-6736`).
- FORMAT checking (`fortran_format.h:19-26`), gfortran's macros
  (`fortran_preprocess.cpp:65-128`), and source-form selection by
  suffix (`fortran_source.h:34-38`).

## 4. Suggested order of work

Commits that touch `ansi-c/` or `util/` contain no Fortran code, so
they can be reviewed and upstreamed on their own.

1. Fortran-only, no risk for C: error classes (2.2), working
   directory (2.3), character classes (2.8), `preprocess` (2.6).
2. Standalone: move `error_parse` to `util` unchanged; then a Fortran
   commit that uses it (2.5).
3. Standalone: unit tests pinning `preprocessor_line` on recorded
   gcc and clang markers (cl if available), including escaped
   backslashes; then the `util` function with `preprocessor_line` as
   a wrapper and the same tests passing; then a Fortran commit (2.4).
4. Not planned: token buffer, `parsert`, printing, a `languaget` base,
   command-line construction, a `run` helper.

For upstreaming, steps 2 and 3 can become small pull requests to
`develop` ahead of the front end, or the first commits of the
front-end pull request. Inference: reviewers may prefer the latter, as
a move to `util` is easier to justify next to its second user.
Standalone commits allow either and rebase more easily if `develop`
changes `c_preprocess.cpp` or `scanner.l` meanwhile.
