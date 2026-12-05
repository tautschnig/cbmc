# Fortran front-end: parser checks

`check_native_parser.py` checks CBMC's native Fortran parser
(`src/fortran/`) against the parser of LLVM Flang 20, as described in
section 7 of `doc/architectural/fortran-frontend-plan.md`.

For each file, it compares two parse-tree dumps of Flang
(`flang-20 -fc1 -fdebug-dump-parse-tree-no-sema`): one of the original
source, and one of the free-form source that `cbmc --show-parse-tree`
prints for it. The dumps contain no source positions, so they are equal
exactly when CBMC's parser recognised the same statements, tokens and
expression structure as Flang. The printer only adds parentheses where
the parse tree's grouping differs from what the operator precedence of
F2023 10.1.2 gives, so a grouping error shows up as an extra
`Parentheses` node in the second dump. Compiler directives such as
`CDIR$ IVDEP` are removed from Flang's dumps because the native front end
reads them as the comments they are in the standard. Files that CBMC
preprocesses (an upper-case suffix, `.fpp`, or a line starting with `#`)
are given to Flang with `-cpp` and the macros CBMC predefines on x86_64
Linux instead of Flang's own (`CBMC_MACROS` in the script, which must
match `src/fortran/fortran_preprocess.cpp`).

A file counts as valid if Flang parses it without an error. The checker
reports, per corpus:

- `accepted`: valid files that CBMC parses;
- `same`, `different`: of those, files whose dumps are equal or differ;
- `false rejections`: valid files that CBMC rejects;
- `false acceptances`: files that Flang rejects but CBMC accepts.

## Usage

```sh
cmake --build build --target cbmc
# the corpus of scripts/fortran-frontend-spikes (fetch_corpus.sh,
# make_filelist.py)
scripts/fortran-frontend/check_native_parser.py --group legacy --jobs 16
scripts/fortran-frontend/check_native_parser.py file.f other.f90
```

`--group` selects `legacy` (FCVS, SLATEC, MINPACK, QUADPACK, LAPACK),
`modern` (the other projects), `gfortran.dg` or `all`; `--out DIR`
writes a per-file `results.tsv`. Each tool process is limited to 4 GiB
of address space and 60 s; run the whole check inside a memory-limited
scope, for example

```sh
systemd-run --user --scope -p MemoryMax=32G -p MemorySwapMax=0 \
  -p OOMPolicy=continue -- scripts/fortran-frontend/check_native_parser.py
```

Environment: `CBMC` (default `build/bin/cbmc` of this checkout), `FLANG`
(default `flang-20`), `FORTRAN_CORPUS` and `FORTRAN_EVAL` as in
`scripts/fortran-frontend-spikes/README.md`.
