# CBMC on the FORTRAN 77 test suite (FCVS)

`run_fcvs.py` verifies the 192 programs of the NIST FORTRAN 77 compiler
validation system (FCVS) with CBMC's Fortran front-end.

## The test suite

The FCVS is a product of the NIST Information Technology Laboratory; its
programs are in the public domain. This directory does not contain them.
The script reads a copy such as the one at
<https://github.com/gklimowicz/FCVS_95>, whose README records that
Hollerith strings in FORMAT statements were converted to quoted strings
and that a FORMAT statement of FM110 was fixed. The results below are for
commit `ce51bb43f8dc857ff8a2e60797ed92ae42417477` of that repository.

```sh
git clone https://github.com/gklimowicz/FCVS_95
./run_fcvs.py --fcvs FCVS_95 --cbmc ../../build/bin/cbmc \
  --expected expected.txt
```

Options: `--jobs` (default: the number of processors), `--timeout`
(seconds per program, default 300; `expected.txt` was produced with 600),
`--out` (default `fcvs-results`), `--cbmc-option=<option>` (repeatable),
and the names of programs to run, such as `FM001`.

## How a program is checked

Each FCVS program counts the tests that fail with `IVFAIL = IVFAIL + 1`
and then prints a failure report. The script writes a modified copy of
each program to `<out>/FMnnn/`: after the n-th such statement it inserts
`CALL FCVSn`, and `fcvs_report.c` defines `fcvsn_` as an assertion that
fails. CBMC then shows that a failure report is unreachable, or gives a
trace that reaches it. These modifications are the only ones made to the
NIST programs.

The outcome of a program, in `<out>/outcomes.txt` and `results.json`:

* `PASSED`: no failure report is reachable.
* `FAILED l1,l2,...`: the reports after the failure counts on lines
  l1, l2, ... of the original program are reachable.
* `NO-CHECKS`: the program has no failure counts (it has only
  "inspection" tests, whose output a person checks); CBMC converted and
  checked it.
* `ERROR`: conversion failed, for a feature the front-end does not
  support yet.
* `TIMEOUT`: CBMC did not finish within the time limit.

## Results

Fortran front-end at the commit that last changed `expected.txt`, on
x86_64 Linux, `--jobs 8 --timeout 600`; the run took about eleven
minutes.

| Outcome   | Programs |
|-----------|---------:|
| PASSED    | 103 |
| NO-CHECKS | 14 |
| FAILED    | 72 |
| ERROR     | 0 |
| TIMEOUT   | 3 |

Of the 3,226 failure reports, 762 are reachable. Apart from the
`.no-body` properties of C library functions without a model, CBMC's
checks (array bounds, including the front-end's checks of subscripts
per dimension and of substrings, pointers, division by zero, overflow)
found no violations.

The failures have these causes:

* **By design** (1): FM001 fails its test 2 to show the failure report.
* **Input/output** (30): FM100–FM108, FM401, FM402, FM405–FM407,
  FM411, FM413, FM711, FM906, FM908–FM910, FM914–FM917 and FM919–FM923
  read data, inquire about files or write to internal files, and check
  what they read or wrote. The front-end does not model input/output:
  READ and INQUIRE give nondeterministic values, so the comparisons can
  fail.
* **Mathematical functions** (41): FM099, FM307, FM308, FM351, FM363,
  FM364, FM369–FM379, FM520, FM800, FM810, FM813–FM828 and FM830–FM834
  use intrinsic functions that call the C library, or `**` with a REAL
  exponent, which calls `pow`. CBMC's C library models some of these
  functions only by over-approximation (`sin` and `cos` return any value
  in [-1, 1], `pow` any value in a range around an approximation) and
  has no model of others (`tan`, `atan`, `sinh`, the complex functions),
  whose results are then arbitrary.

The timeouts: FM110, FM903 and FM912 repeat READ statements, or read
the number of items to read, so with nondeterministic input their loops
have no bound. Times vary with the load of the machine: FM812, whose
double-precision arithmetic is the slowest to solve, passed in 472
seconds with 8 programs in parallel, and did not finish within 600
seconds with 8 in parallel before CBMC's develop branch was merged;
FM824, which needs about three minutes alone, did not finish within 240
seconds with 16 programs in parallel.
