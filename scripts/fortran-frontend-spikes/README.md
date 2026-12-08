# Fortran front-end: parser evaluation spikes

These scripts produce the measurements in section 6.1 of
`doc/architectural/fortran-frontend-plan.md`. They compare LLVM Flang,
LFortran and fparser with gfortran on a corpus of 15,062 Fortran files,
and they contain two small programs that use Flang's libraries directly.

## Host and tools used

The plan's numbers come from Ubuntu 24.04.5 LTS on x86_64 (kernel
7.0.0-1018-aws, 36 cores, 68 GiB RAM), with these tools:

| Tool | Version | Installed with |
|---|---|---|
| gfortran | 14.2.0 (`14.2.0-4ubuntu2~24.04.1`) | `apt install gfortran-14` |
| Flang | 20.1.2 (`1:20.1.2-0ubuntu1~24.04.3`) | `apt install flang-20 libflang-20-dev llvm-20-dev` |
| LFortran | 0.69.0 | `micromamba create -p ~/fortran-tools/lfortran-env -c conda-forge lfortran=0.69.0` |
| fparser | 0.2.5, Python 3.12.3 | `.venv/bin/python -m pip install fparser==0.2.5` in the worktree's `.venv` |
| g++ | 13.3.0 | for the two Flang programs |

Ubuntu's own `lfortran` package (0.30.0) and `python3-fparser` (0.1.4)
are too old for this comparison.

## Files

| File | Purpose |
|---|---|
| `fetch_corpus.sh` | Recreates the corpus at the pinned revisions and checks the checksums of all downloads. A fresh fetch gave the same 15,062 files with the same contents as the corpus the plan's numbers come from. |
| `netlib-files.sha256` | MINPACK and QUADPACK files from netlib with their SHA-256 sums (netlib has no tarball for them). |
| `make_filelist.py` | Writes `eval/filelist.tsv`, one line per file (corpus, original path, file to parse), and preprocesses upper-case suffixes (`.F`, `.F90`) with `gfortran-14 -E -cpp -P` into `eval/staged/`. Skips stdlib's `.fypp` templates. |
| `run_one.sh TOOL FILE` | Runs one tool mode on one file and prints `tool, status, seconds, file, first error`. The file suffix decides the source form. |
| `fparser_one.py` | fparser2 driver used by `run_one.sh`; uses strict mode for fixed form so that columns 73-80 are ignored. |
| `run_all.sh` | Runs every tool mode on every file in parallel into `eval/results.tsv`. |
| `analyse.py` | Per-corpus and per-group acceptance rates, median times and the most common failure messages. |
| `compare_tools.py A B` | Cross-tabulates two tool modes, for example `flang-sema` and `flang-helper`. |
| `std_census.sh FILE` | Prints the strictest `gfortran-14 -std=` level that accepts a file. |
| `convert_corpus.py CBMC OUT` | Converts every file with `cbmc --show-goto-functions` under a per-file limit of time and address space and classifies the outcomes into `OUT/results.json` (plan section 8.4). |
| `project_sema.py TOOL DIR...` | Checks a multi-file project in module-dependency order (tools: `flang`, `lfortran`, `gfortran`). |
| `flang-plugin/` | A Flang front-end plugin that prints each assignment with the resolved symbol and type; needs the `flang-20` driver. |
| `flang-standalone/` | `flang_sema_helper`, a stand-alone program linked against Flang's parser, semantics and evaluation libraries; needs `libLLVM.so.20.1` but not the `flang` driver. |

Tool modes in `run_one.sh`:

| Mode | Command |
|---|---|
| `gfortran-sema` | `gfortran-14 -fsyntax-only -std=legacy` (the oracle) |
| `flang-parse` | `flang-20 -fc1 -fdebug-dump-parse-tree-no-sema` |
| `flang-sema` | `flang-20 -fc1 -fsyntax-only` |
| `flang-helper` | `flang-standalone/flang_sema_helper`, under a 4 GiB address-space limit |
| `lfortran-parse` | `lfortran --show-ast --json` (plus `--fixed-form` for fixed form) |
| `lfortran-sema` | `lfortran --implicit-typing --implicit-interface --show-asr --json`; fixed form adds `--fixed-form --std=legacy`. Free form must not use `--std=legacy`, which makes LFortran 0.69.0 fail with "ICE: Cannot recognize global scope entity". |
| `fparser-parse` | `fparser_one.py` |

## Reproducing the measurements

The paths can be changed with `FORTRAN_CORPUS` (default
`~/fortran-corpus`), `FORTRAN_EVAL` (default `$FORTRAN_CORPUS/eval`),
`LFORTRAN`, `PYTHON` and `FLANG_HELPER`.

```sh
./fetch_corpus.sh                      # about 0.7 GB, 2 minutes
mkdir -p ~/fortran-corpus/eval
./make_filelist.py                     # 15,062 files
./flang-standalone/build.sh            # about 40 s
./flang-plugin/build.sh

# 7 modes x 15,062 files. Flang's semantics can need several GiB on a
# single file (plan section 6.1), so bound the whole run.
systemd-run --user --scope --collect --unit=fortran-parser-eval \
  -p MemoryMax=24G -p MemorySwapMax=0 -p OOMPolicy=continue -- \
  timeout -k 30 14400 env JOBS=12 ./run_all.sh </dev/null

./analyse.py ~/fortran-corpus/eval/results.tsv
./compare_tools.py flang-sema flang-helper ~/fortran-corpus/eval/results.tsv
```

`run_all.sh` writes all modes in one pass. The plan's numbers came from
several passes with the same commands: the first pass, a re-run of
fparser with strict fixed form, a re-run of LFortran's free-form ASR
mode without `--std=legacy`, and a pass of the stand-alone helper.
`analyse.py` takes several result files; later files override earlier
ones for the same tool and file. In the helper pass, aborts were
recorded as `crash134`; `run_one.sh` reports them as `fail`. Times
were measured with 12 to 24 jobs running in parallel and are only
comparable within one run.

The conversion sweep of plan section 8.4, with a CBMC built from this
repository (`--jobs`, `--timeout` and `--address-space` set the
parallelism and the limits per file):

```sh
systemd-run --user --scope --collect --unit=fortran-conversion-sweep \
  -p MemoryMax=14G -p MemorySwapMax=0 -p OOMPolicy=continue -- \
  timeout -k 30 10800 ./convert_corpus.py ../../build/bin/cbmc \
  ~/fortran-corpus/eval/conversion </dev/null
```

The standard census and the project checks:

```sh
cut -f3 ~/fortran-corpus/eval/filelist.tsv \
  | xargs -P 12 -n 1 ./std_census.sh > ~/fortran-corpus/eval/std_census.tsv
./project_sema.py flang ~/fortran-corpus/json-fortran/src ~/fortran-corpus/minpack-mod/src
```

## The two Flang programs

```sh
# Plugin: needs the flang-20 driver of exactly the release it was built for.
flang-20 -fc1 -load flang-plugin/typed_assignments.so \
  -plugin typed-assignments file.f90

# Stand-alone helper: -fixed or -free overrides the suffix rule.
flang-standalone/flang_sema_helper -fixed file.f
```

The plugin prints each assignment's left-hand-side symbol and the type
of its right-hand side; the helper prints the declared type of the
left-hand side from its resolved symbol. Both show that implicit typing
and kinds are available after Flang's semantic analysis. The helper sets only part of the driver's target setup
(`Fortran::tools::setUpTargetCharacteristics` needs an
`llvm::TargetMachine`) and uses Flang's default language features, so
its results differ from the driver on 62 of 15,062 files; see the plan.
