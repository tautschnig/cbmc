# AGENTS.md - Guide for AI Coding Assistants

This document is designed to help AI coding assistants (Kiro, Claude Code,
Copilot, etc.) effectively work with the CBMC codebase. It provides a
comprehensive overview of the project structure, key concepts, and development
practices.

## Table of Contents

1. [Project Overview](#project-overview)
2. [Repository Structure](#repository-structure)
3. [Key Directories](#key-directories)
4. [Architectural Concepts](#architectural-concepts)
5. [Central Data Structures](#central-data-structures)
6. [Build System](#build-system)
7. [Testing Framework](#testing-framework)
8. [Coding Standards](#coding-standards)
9. [Documentation Practices](#documentation-practices)
10. [Common Development Workflows](#common-development-workflows)
11. [Navigation Tips](#navigation-tips)
12. [Important Links](#important-links)

---

## Project Overview

**CBMC** (C Bounded Model Checker) is the main tool in the CProver suite for
formal verification of C and C++ programs.

### What CBMC Does
- Bounded model checking for C/C++ programs
- Supports C89, C99, most of C11, C17, C23
- Supports most compiler extensions from gcc and Visual Studio
- Verifies array bounds, pointer safety, exceptions, and user-specified
  assertions
- Performs verification by unwinding loops and passing equations to decision
  procedures
- Also includes **JBMC** for Java bytecode verification

### Project Website
- Main site: [cprover.org](http://www.cprover.org/cbmc)
- Documentation: [diffblue.github.io/cbmc](https://diffblue.github.io/cbmc/)

---

## Repository Structure

```
cbmc/
├── src/                    # Main source code
├── jbmc/                   # Java Bounded Model Checker
├── regression/             # Regression test suites
├── unit/                   # Unit test suites
├── doc/                    # Documentation
│   ├── architectural/      # Architecture documentation
│   ├── ADR/                # Architecture Decision Records
│   ├── cprover-manual/     # User manual
│   └── man/                # Man pages
├── scripts/                # Build and development scripts
├── cmake/                  # CMake configuration
├── integration/            # Integration test examples
│   ├── linux/              # Linux integration examples
│   └── xen/                # Xen hypervisor examples
├── .github/                # GitHub configuration and workflows
│   ├── workflows/          # CI/CD workflow definitions
│   │   ├── build-and-test-Linux.yaml    # Main Linux build and test
│   │   ├── pull-request-checks.yaml     # PR validation checks
│   │   ├── coverage.yaml                # Code coverage reporting
│   │   ├── syntax-checks.yaml           # Code style and linting
│   │   ├── codeql-analysis.yml          # Security analysis
│   │   ├── performance.yaml             # Performance benchmarking
│   │   ├── profiling.yaml               # Pre-solver profiling on PRs
│   │   └── release-packages.yaml        # Release automation
│   └── dependabot.yml      # Dependency update automation
├── CODING_STANDARD.md      # Coding conventions
├── COMPILING.md            # Build instructions
├── TOOLS_OVERVIEW.md       # Overview of all tools
└── README.md               # Main readme
```

---

## Key Directories

### `src/` - Main Source Code

The source is organized into modular directories by functionality:

#### **Core Components**

- **`util/`** - Fundamental utilities and data structures
  - Base data structures like `irept`, `exprt`, `typet`
  - String handling, expression utilities
  - Foundation for everything else

- **`goto-programs/`** - GOTO intermediate representation
  - Core IR data structures: `goto_programt`, `goto_functiont`, `goto_modelt`
  - The heart of CBMC's program representation

- **`linking/`** - Linking GOTO programs together
  - Combines multiple GOTO programs

- **`big-int/`** - Big integer arithmetic
  - Arbitrary precision integer operations
  - Used throughout CBMC for large numeric computations

#### **Language Front Ends**

- **`langapi/`** - Language API interface
  - Abstract interface for language front-ends

- **`ansi-c/`** - C language front-end
  - Parsing and type-checking for C

- **`cpp/`** - C++ language front-end
  - C++ specific parsing (depends on `ansi-c`)

- **`go/`** - Go front-end
  - `go/helper/` is a Go program (`cbmc-go-helper`) that parses and
    type-checks Go with go/parser and go/types and writes JSON; the C++
    side converts it to GOTO. Needs a Go toolchain when configuring
    CMake (else the helper is not built), and on `PATH` for
    `regression/go`.

#### **Analysis and Verification**

- **`goto-symex/`** - Symbolic execution engine
  - Core symbolic execution implementation
  - Transforms GOTO programs into logical formulas

- **`analyses/`** - Static analyses
  - Various static analysis passes
  - Abstract interpretation implementations

- **`pointer-analysis/`** - Pointer analysis
  - Points-to analysis and pointer tracking

- **`goto-checker/`** - Verification orchestration
  - Coordinates the verification process

#### **Solvers**

- **`solvers/`** - Decision procedures
  - SAT/SMT solver interfaces
  - Bit-blasting and encoding

#### **Tools (Executables)**

- **`cbmc/`** - Main CBMC tool
- **`goto-cc/`** - Compiler wrapper
- **`goto-instrument/`** - Program instrumentation
- **`goto-analyzer/`** - Abstract interpretation tool
- **`goto-diff/`** - Diff tool for GOTO programs
- **`goto-harness/`** - Test harness generation
- **`goto-bmc/`** - Bounded model checking
- **`memory-analyzer/`** - Memory analysis with gdb
- **`symtab2gb/`** - Symbol table to GOTO binary

#### **Other Components**

- **`json/`** - JSON handling
- **`xmllang/`** - XML support
- **`assembler/`** - Assembly support

### `jbmc/` - Java Bounded Model Checker

Parallel structure to main CBMC for Java:

- **`jbmc/src/`** - Java-specific source code
  - **`java_bytecode/`** - Java bytecode front-end
    - Parsing and analysis of Java .class files
    - Java-specific type system and language features
    - JVM instruction handling
  - **`jbmc/`** - Main JBMC tool executable
    - Entry point for Java verification
  - **`janalyzer/`** - Java static analyzer
    - Abstract interpretation for Java
  - **`jdiff/`** - Diff tool for Java programs
    - Comparison of Java GOTO programs
  - **`miniz/`** - ZIP compression library
    - Used for reading JAR files and compressed class files
- **`jbmc/regression/`** - Java regression tests
- **`jbmc/unit/`** - Java unit tests

### `regression/` - Regression Tests

Extensive test suites organized by tool and feature:
- **`cbmc/`** - Main CBMC tests
- **`goto-instrument/`** - Instrumentation tests
- **`goto-analyzer/`** - Analysis tests
- **`contracts/`** - Contract tests
- **`cbmc-cpp/`** - C++ specific tests
- **`smt2_solver/`** - SMT solver tests
- Many more specialized test directories

See `regression/README.md` for test tags and categories.

### `unit/` - Unit Tests

Unit tests using the Catch framework:
- Organized by module matching `src/` structure
- Tests for individual components and utilities
- Run with `unit` executable

### `doc/` - Documentation

- **`architectural/`** - Architecture documentation
  - `background-concepts.md` - Key concepts
  - `cbmc-architecture.md` - High-level architecture
  - `central-data-structures.md` - Core data structures
  - `folder-walkthrough.md` - Directory guide
  - `goto-program-transformations.md` - Instrumentation passes

- **`ADR/`** - Architecture Decision Records
  - Documents key architectural decisions
  - Useful for understanding design rationale

- **`cprover-manual/`** - User manual
- **`man/`** - Man pages for tools

### `scripts/` - Development Scripts

- Build helpers and utilities
- `cpplint.py` - Style checker
- `profile_cbmc.py` - Performance profiling tool (see [Profiling CBMC](#6-profiling-cbmc))
- `profiling/` - Profiling package (analysis, benchmarks, runner, utils)
- `test.pl` - Regression test runner (in `regression/`)
- CI/CD related scripts

---

## Architectural Concepts

### CBMC Pipeline

CBMC follows a compiler-like architecture with these stages:

```
Source Code → Preprocessing → Parsing → Type Checking
    ↓
Goto Conversion
    ↓
Goto Program (IR)
    ↓
Instrumentation/Transformations
    ↓
Symbolic Execution
    ↓
SAT/SMT Encoding
    ↓
Decision Procedure
    ↓
Counterexample/Trace
```

### GOTO Programs

The **GOTO program** is CBMC's intermediate representation (IR):
- Language-agnostic representation of programs
- Similar to control flow graphs (CFGs)
- Can be saved to "goto binaries" (by `goto-cc`)
- Processed by all back-end tools

### Key Concepts

1. **Symbol Table** - Maps identifiers to their definitions
2. **GOTO Functions** - Collection of functions in IR form
3. **GOTO Instructions** - Individual instructions with guards and types
4. **Symbolic Execution** - Explores program paths symbolically
5. **Bounded Model Checking** - Unwinds loops to finite depth
6. **Decision Procedures** - SAT/SMT solvers that check satisfiability

---

## Central Data Structures

### `goto_modelt`

The top-level data structure representing a complete program:

```cpp
class goto_modelt {
  symbol_tablet symbol_table;      // All symbols (variables, functions, types)
  goto_functionst goto_functions;  // All functions in GOTO form
};
```

### `goto_functionst`

A map from function names to function definitions:

```cpp
// Conceptually: map<identifier, goto_functiont>
```

### `goto_functiont`

Represents a single function:

```cpp
class goto_functiont {
  goto_programt body;                    // Function body (instruction sequence)
  std::vector<irep_idt> parameter_identifiers;  // Parameter names
};
```

### `goto_programt`

A sequence of GOTO instructions forming a function body:

```cpp
class goto_programt {
  std::list<instructiont> instructions;  // Ordered list of instructions
};
```

See `src/goto-programs/goto_program.h` for details.

### `goto_instructiont`

A single instruction in the GOTO program:

```cpp
class goto_instructiont {
  goto_program_instruction_typet type;  // Instruction type (ASSIGN, GOTO, etc.)
  codet code;                           // The actual code/statement
  exprt guard;                          // Boolean condition (optional)
  source_locationt source_location;     // Original source location
  // ... and other fields
};
```

**Instruction Types** include:
- `ASSIGN` - Assignment
- `FUNCTION_CALL` - Function call
- `RETURN` - Return statement
- `GOTO` - Conditional/unconditional jump
- `ASSUME` - Assumption (path constraint)
- `ASSERT` - Assertion to verify
- `SKIP` - No-op
- And more...

### `symbolt`

Represents a symbol (variable, function, type):

```cpp
class symbolt {
  irep_idt name;        // Unique identifier
  typet type;           // Type of symbol
  exprt value;          // Initial value (if applicable)
  source_locationt location;
  // ... other metadata
};
```

### `irept` - The Foundation

The base data structure for most CBMC types:

```cpp
class irept {
  // Tree structure with:
  // - An ID (string)
  // - Named sub-trees (map)
  // - Ordered sub-trees (vector)
};
```

**Key classes built on `irept`:**
- `exprt` - Expressions
- `typet` - Types
- `codet` - Code/statements
- `source_locationt` - Source locations

**Important:** Use the specific subclass methods rather than raw `irept` access.

### `exprt` and `typet`

- **`exprt`** - Represents expressions (operators, literals, variables, etc.)
- **`typet`** - Represents types (int, pointer, array, struct, etc.)

Both inherit from `irept` and provide type-safe accessors.

### Directory Dependencies

Key dependency relationships:
- Tools (cbmc, goto-cc, etc.) → goto-instrument → goto-symex
- goto-symex → solvers, pointer-analysis
- Languages (cpp, ansi-c) → langapi → goto-programs
- Almost everything → util
- util → big-int

See `doc/architectural/folder-walkthrough.md` for the full dependency graph.

---

## Build System

### Build Dependencies

CBMC requires `bison`, `flex`, a C- and C++ compiler, and `make` or `CMake`. To
speed up rebuilds, install `ccache`.

### CMake Build (Recommended)

CBMC uses **CMake 3.8+** as the primary build system.

#### Quick Start

```bash
# 1. Update submodules
git submodule update --init

# 2. Generate build files
cmake -S . -Bbuild

# 3. Build
cmake --build build --parallel $(nproc)

# 4. Run tests
ctest --test-dir build -V -L CORE
```

#### Configuration Options

```bash
# Use specific compiler
cmake -S . -Bbuild -DCMAKE_CXX_COMPILER=clang++

# Build with different SAT solver
cmake -S . -Bbuild -Dsat_impl=cadical

# Debug build
cmake -S . -Bbuild -DCMAKE_BUILD_TYPE=Debug

# Release build
cmake -S . -Bbuild -DCMAKE_BUILD_TYPE=Release
```

#### Build Locations

After building, executables are in:
- `build/bin/` - Main executables (cbmc, goto-cc, etc.)
- `build/lib/` - Libraries

### Makefile Build (Alternative)

Traditional makefiles are also available:

```bash
cd src
make minisat2-download
make -j$(nproc)  # Parallel build
```

Configuration in `src/config.inc` (SAT solver paths, etc.).

### SAT Solver Integration
CBMC can use various SAT/SMT solvers:
- **MiniSat** (default)
- **CaDiCaL**
- **Glucose**
- **Z3**
- And others

CMake automatically downloads MiniSat during configuration.
See `COMPILING.md` for detailed build instructions for all platforms.

---

## Testing Framework

### Regression Tests

Location: `regression/`

#### Running Regression Tests

```bash
# Run all regression tests
make -C regression test

# Run specific test directory
cd regression/cbmc
make test

# Using CMake
ctest --test-dir build -V -L CORE -j$(nproc)
```

#### Test Structure

Each test directory contains:
- Test cases (`.c`, `.cpp`, `.java` files)
- Test descriptor (`test.desc`) with flags (see `regression/test.pl --help` for
  format details)

#### Test Tags

Important tags (see `regression/README.md`):
- `smt-backend` - Requires SMT backend
- `broken-smt-backend` - Known issues with SMT
- `thorough-smt-backend` - Too slow for CI
- Similar tags for specific solvers

### Unit Tests

Location: `unit/`

#### Running Unit Tests

```bash
# Build and run all unit tests
make -C unit test

# Using CMake
cmake --build build --target unit
cd unit && ../build/bin/unit

# Run specific test suite
cd unit && ../build/bin/unit "[solvers]"  # Run only solver tests
```

#### Test Framework

- Uses **Catch2** testing framework
- Tests organized by module
- Each test is a `TEST_CASE` or `SCENARIO`

### Writing Tests

**Regression Test Example:**
```bash
# In regression/cbmc/my-test/
main.c              # Test input
test.desc           # Test configuration
```

**test.desc format:**
```
CORE
main.c
--bounds-check --unwind 5
^VERIFICATION SUCCESSFUL$
```

**Unit Test Example:**
```cpp
TEST_CASE("My feature test", "[my-module]")
{
  // Setup
  // Test
  REQUIRE(result == expected);
}
```

---

## Coding Standards

CBMC follows strict coding standards documented in `CODING_STANDARD.md`.

### Formatting

**Enforced by clang-format** - Run before committing!

Key rules:
- **2 spaces** for indentation (no tabs)
- **80 character** line limit
- Matching `{ }` in same column (except initializers/lambdas)
- Spaces around binary operators (`=`, `+`, `==`)
- Space after comma and colon (in for loops)
- `*`/`&` attached to variable name: `int *ptr;`
- No trailing whitespace
- Newline at end of file

### Control Flow

```cpp
// Correct
if(condition)
{
  do_something();
}
else
{
  do_other();
}

// Single-line blocks (allowed)
if(condition)
  do_something();

// For loops
for(int i = 0; i < n; i++)
{
  // body
}
```

### Comments and Documentation

- **No `/* */` style comments** (use `//` instead)
- **Every file** must start with author comment and `\file` Doxygen tag

```cpp
/// \file
/// Brief description of this file's purpose
```

- **Document all classes, functions, and non-obvious members**

```cpp
/// Brief description ending with period. Longer description can follow.
/// \param arg: Description of parameter
/// \param [out] result: Output parameter description
/// \param [in,out] state: In-out parameter description
/// \return Description of return value
int my_function(int arg, int &result, state_t &state);
```

### Code Organization

- **Methods > 50 lines** should be broken into smaller functions
- Use blank lines to separate logical blocks
- Prefer clear variable names over comments
- **Type safety**: Use proper const-correctness
- **Error handling**: Use descriptive INVARIANT messages

### Interface Stability

- Consider impact on external users
- Public interfaces should be stable
- Document deprecations clearly
- Interfaces = anything used outside a single directory

### Best Practices

1. **Const-correctness** - Mark const what should be const
2. **Type safety** - Avoid casts when possible
3. **Error handling** - Use INVARIANT/PRECONDITION/POSTCONDITION
4. **Documentation** - Prioritize readability
5. **Testing** - Include regression tests for changes

---

## Documentation Practices

### Doxygen Documentation

CBMC uses **Doxygen** for API documentation.

#### Building Documentation

```bash
cd src
doxygen
# Output in doc/html/
```

#### Documentation Style

Follow **LLVM guidelines** with extensions:

```cpp
/// This is the brief description (first sentence).
///
/// More detailed explanation can follow in subsequent paragraphs.
/// Feel free to break into multiple paragraphs for readability.
///
/// \param param1: Short description
/// \param param2: Longer description that needs multiple lines.
///   Additional lines indented by two spaces for clarity.
/// \param [out] output: This parameter is modified by the function
/// \return Description of return value
```

### Documentation Types

1. **File documentation** - Every `.cpp` and `.h` file
2. **Class documentation** - Purpose and usage
3. **Function documentation** - Parameters, return values, behavior
4. **Complex algorithms** - Explain the approach
5. **Non-obvious code** - Clarify intent

### Existing Documentation

Read before coding:
- `CODING_STANDARD.md` - Style and conventions
- `COMPILING.md` - Build instructions
- `TOOLS_OVERVIEW.md` - Tool descriptions
- `doc/architectural/` - Architecture deep-dives
- `doc/ADR/` - Design decisions
- Doxygen output - API reference

---

## Common Development Workflows

### 1. Making Changes to Source Code

```bash
# 1. Create a feature branch from develop
git checkout develop
git checkout -b feature/my-improvement

# 2. Make changes following coding standards
# Edit files in src/

# 3. Format code
# (clang-format is enforced in CI)

# 4. Build
cmake --build build

# 5. Run relevant tests
ctest --test-dir build -V -L CORE -R <relevant-module>
cd unit && ../build/bin/unit "[relevant-module]"

# 6. Commit with clear message
git commit -m "Add feature X to improve Y (explains WHAT)" -m "Doing X is important, because ... (explain WHY and possibly HOW)"

# 7. Push and create PR targeting develop
git push origin feature/my-improvement
```

### 2. Adding a New Feature

```bash
# 1. Implement the feature in appropriate src/ directory
# 2. Add unit tests in unit/
# 3. Add regression tests in regression/
# 4. Update documentation if needed
# 5. Ensure all tests pass
# 6. Create PR with detailed description
```

### 3. Fixing a Bug

```bash
# 1. Create regression test that reproduces the bug
# 2. Confirm test fails with current code
# 3. Fix the bug
# 4. Confirm test now passes
# 5. Ensure no other tests break
# 6. Create PR referencing the issue
```

### 4. Working with GOTO Programs

```bash
# Generate GOTO binary from C code
goto-cc -o program.gb program.c
# View GOTO program
goto-instrument --show-goto-functions program.gb

# Instrument GOTO program
goto-instrument --bounds-check program.gb instrumented.gb

# Verify with CBMC
cbmc instrumented.gb
```

### 5. Running Specific Regression Tests

```bash
# Single test
cd regression/cbmc
../test.pl -C -p -c ../../../src/cbmc/cbmc my-test

# All tests in a category
cd regression/cbmc
make test
```

### 6. Profiling CBMC

The profiling tool (`scripts/profile_cbmc.py`) profiles CBMC's pre-solver
stages using `perf` and generates flamegraphs. Solver time is excluded by
default so results reflect only CBMC's own code.

**Prerequisites:** Linux with `perf` installed.

```bash
# Profile a single file
scripts/profile_cbmc.py test.c -- --bounds-check --unwind 100

# Run 3 built-in benchmarks (linked_list, array_ops, structs)
scripts/profile_cbmc.py --auto

# Extended suite (10 benchmarks) plus CSmith-generated tests
scripts/profile_cbmc.py --auto-large --auto-csmith

# Concurrent programs (threads sharing pointers, a Go pipeline); the summary
# shows how often symex was repeated, and runs that stopped early
scripts/profile_cbmc.py --auto-concurrency --runs 3

# Multiple runs for statistical significance (reports mean ± stddev)
scripts/profile_cbmc.py --auto --runs 3

# Source-level call site resolution (build a debug binary first)
cmake -S . -Bbuild-debug -DCMAKE_BUILD_TYPE=RelWithDebInfo -DWITH_JBMC=OFF
cmake --build build-debug --target cbmc -j$(nproc)
scripts/profile_cbmc.py --auto --debug-binary build-debug/bin/cbmc

# Differential profiling: compare two git refs
scripts/profile_cbmc.py --diff develop my-optimization-branch
```

**Outputs** (in `profile-results/` by default):
- `flamegraph.svg` per benchmark - Interactive flamegraph
- `aggregated.svg` - Combined flamegraph across all benchmarks
- `summary.txt` - Text summary with hotspot analysis and optimization suggestions
- `results.json` - Machine-readable results

**CI integration:** The `profiling.yaml` workflow runs `--auto --runs 3` on
every PR, posts the summary to the GitHub step summary, and uploads
flamegraph SVGs as downloadable artifacts.

---

## Navigation Tips

### Finding Code

**By Functionality:**
- Parsing C code → `src/ansi-c/`
- Symbolic execution → `src/goto-symex/`
- SAT/SMT solvers → `src/solvers/`
- Main CBMC tool → `src/cbmc/`
- Instrumentation → `src/goto-instrument/`

**By Data Structure:**
- GOTO programs → `src/goto-programs/goto_program.h`
- Expressions → `src/util/std_expr.h`, `src/util/expr.h`
- Types → `src/util/type.h`, `src/util/std_types.h`
- Symbols → `src/util/symbol.h`
- Symbol table → `src/util/symbol_table.h`

**By Concept:**
- Loop unwinding → `src/goto-symex/` and `src/goto-instrument/`
- Pointer analysis → `src/pointer-analysis/`
- Static analysis → `src/analyses/`
- Abstract interpretation → `src/analyses/`

### Using grep/ag/ripgrep

```bash
# Find where a class is defined
rg "class goto_programt" src/

# Find usages of a function
rg "goto_convert\(" src/

# Find test cases for a feature
rg "bounds.check" regression/ -l

# Find documentation
rg "\\page" doc/ -A 5
```

### Understanding Module Dependencies

Each source directory has `module_dependencies.txt`:

```bash
# Check what a module depends on
cat src/goto-symex/module_dependencies.txt
```

### Following the Data Flow

To understand how data flows through CBMC:

1. **Start** - Source code input
2. **Frontend** - `src/ansi-c/` or `src/cpp/` parses to AST
3. **Type Checking** - Language-specific type checking
4. **Symbol Table** - Symbols populated in `symbol_tablet`
5. **GOTO Conversion** - AST → `goto_programt`
6. **Goto Model** - Complete `goto_modelt` created
7. **Instrumentation** - `goto-instrument` transforms
8. **Symbolic Execution** - `goto-symex` explores paths
9. **Solver** - SAT/SMT solver in `src/solvers/`
10. **Result** - Verification result or counterexample

### Reading the Code

**Start with:**
1. `src/cbmc/cbmc_parse_options.cpp` - Entry point for CBMC
2. `src/util/irep.h` - Core data structure of all intermediate representations
3. Headers in `src/goto-programs/` - Core IR structures
4. `doc/architectural/` - Architecture documentation

**Understand patterns:**
- Most data structures inherit from `irept`
- Use `id2string()` to convert `irep_idt` to `std::string`
- Expression/type casting with `expr_cast.h`
- Visitors for traversing expressions/instructions

---

## Important Links

### Documentation
- [CProver Documentation](https://diffblue.github.io/cbmc/) - Complete developer docs
- [CBMC Architecture](https://diffblue.github.io/cbmc/cbmc-architecture.html) - High-level overview
- [Background Concepts](https://diffblue.github.io/cbmc/background-concepts.html) - Key concepts
- [Developer Tutorial](https://diffblue.github.io/cbmc/tutorial.html) - Getting started

### In This Repository
- [CODING_STANDARD.md](CODING_STANDARD.md) - Coding conventions
- [COMPILING.md](COMPILING.md) - Build instructions
- [TOOLS_OVERVIEW.md](TOOLS_OVERVIEW.md) - All tools explained
- [FEATURE_IDEAS.md](FEATURE_IDEAS.md) - Mini-projects for contributors
- [README.md](README.md) - Main readme

### Architecture Documentation
- [doc/architectural/folder-walkthrough.md](doc/architectural/folder-walkthrough.md) - Directory structure
- [doc/architectural/central-data-structures.md](doc/architectural/central-data-structures.md) - Core data structures
- [doc/architectural/goto-program-transformations.md](doc/architectural/goto-program-transformations.md) - Instrumentation passes
- [doc/architectural/compilation-and-development.md](doc/architectural/compilation-and-development.md) - Development guide

### Python Frontend

The architecture reference, two forward-looking plans, the user guide, and a few linked deep-dives:

- [doc/python-frontend-architecture.md](doc/python-frontend-architecture.md) - **The** architecture reference: passes, type system, constant-tracking maps (+ call-site/loop invalidation), symbol naming, generator/annotation/exception/method-dispatch/call-signature semantics, string-backends/regex/contracts/module/parse-daemon/any-erasure features, type-coercion boundaries, and the **master "Gaps, soundness issues & imprecisions" inventory** (categorized: soundness / imprecision / performance / intrinsic / NO PLAN) that links to the two plans.
- [doc/python-frontend-plan.md](doc/python-frontend-plan.md) - **The** forward-looking backlog for everything **except** strings: every gap/PLR deviation as a concrete plan or explicit "no plan yet" (soundness, generators, closures, dict-by-ref, modules, check-annotations blockers, performance, precision clusters, descriptors, icontract, higher-order, async, residuals).
- [doc/python-frontend-strings-plan.md](doc/python-frontend-strings-plan.md) - **The** plan for all `str`/`bytes`/`re` work: native SMT-String backend status (complete), refined-string ceilings, regex, and the residual-gaps table.
- [doc/python-frontend-unbounded-containers-plan.md](doc/python-frontend-unbounded-containers-plan.md) - Proposal: SMT-array-backed unbounded lists/dicts (the containers analogue of the native-strings backend), with the capacity-model cost measurements and the PLR order/KeyError/aliasing constraints.
- [doc/python-frontend-comprehension-closedform-plan.md](doc/python-frontend-comprehension-closedform-plan.md) - Closed-form (no-unwind) comprehension encoding under `--python-smt-containers`: the landed map subset via `array_comprehension_exprt`, backend support matrix, and the aggregate/filter/dict taxonomy with soundness gates.
- [doc/python-verification-guide.md](doc/python-verification-guide.md) - User-facing guide for verifying Python programs.

Linked deep-dives (referenced from the two docs above):
- [doc/python-frontend-instance-reference-semantics-plan.md](doc/python-frontend-instance-reference-semantics-plan.md) - Reference-semantics-for-instances design & phased plan: the whole-group fix for the instance-identity cluster (local-alias `b=a`, composition field store, return-flow, context-manager mutation, concrete-class-param PUN are ALL the same root — instances are by-value at locals/fields/returns while params/`self` are already by-reference pointers). Pointer-to-struct representation, soundness (no over-aliasing), the by-value-vs-by-reference BMC perf tension (the ref_mutables cliff is nested-container `==`, not single-level instances), and the 3-phase validation-gated plan (return → local-alias → field/composition) with a landed pinning suite (`instance-*` CORE guards + KNOWNBUG acceptance criteria).
- [doc/python-frontend-dict-value-byref-plan.md](doc/python-frontend-dict-value-byref-plan.md) - dict-VALUE-by-reference (a mutable list/dict stored AS a dict value, mutated in place): design+spike — the by-ref mechanism works (perf fine), the open work is per-instance value identity (return the owning dict's values[] lvalue slot); same per-instance-identity root as nested-list aliasing.
- [doc/python-frontend-dict-byref-plan.md](doc/python-frontend-dict-byref-plan.md) - dict pass-by-reference: why a uniform `dict[value,value]` default is blocked (string-behind-pointer perf explosion), the landed `value_equal` foundation, and the option set (targeted string-keyed by-ref vs `python_value` string-storage change).
- [doc/python-frontend-decimal-plan.md](doc/python-frontend-decimal-plan.md) - sound exact `Decimal` model: why float/`fixedbv` are unsound (base-2 vs base-10), the base-10 `(sign, coefficient, exponent)` representation, the stub+converter hybrid (literal parsing intrinsic + parts arithmetic via `10 ** Δexp`), soundness bounds, and P1–P3 phasing.
- [doc/python-frontend-regex-story.md](doc/python-frontend-regex-story.md) - Current regex support (shallow stub + `__cbmc_re_*` SMT intrinsics), backend-portability matrix, what doesn't work.
- [doc/python-frontend-fat-closure-plan.md](doc/python-frontend-fat-closure-plan.md) - Fat-closure design & phased plan: why per-site capture binding is unsound for anonymous channels (two demonstrated false proofs), the `python_value` CLOSURE variant + per-instance heap capture record, the arity calling-convention, boxing/dispatch sites, and the validation-gated phases that close capture-through-param / append / attribute / compose.
- [doc/architectural/python-string-phase2-backend-abstraction.md](doc/architectural/python-string-phase2-backend-abstraction.md) - Detailed SMT-LIB String backend design (intrinsic↔term table, backend impact, PR ordering) for the strings plan.
- [doc/architectural/python-perf-analysis.md](doc/architectural/python-perf-analysis.md) - Empirical 51-benchmark performance analysis and the slicer ↔ string-refinement contract.

CLI flags worth knowing about:
- `--python-check-annotations` — emit annotation-mismatch properties when value/return/argument types don't match declared annotations. Includes class-vs-class via MRO, reassignment after AnnAssign, `Union[...]` member checking, and container boundaries (a value incompatible with a list's concrete element type via `append`/`insert` incl. a call arg like `xs.append(src())`, or stored into a concrete-valued `dict[K,V]` via `d[k]=v`). Sound when it runs (earlier CBMC-core blockers resolved); opt-in because it enforces *static* annotations and so reports the irreducible class of real mismatches Python runs anyway (e.g. `n: int = "x"` never used as int).
- `--python-strict` — opt-in convenience preset that enables the static-strictness family (mypy-style) in one switch: `--python-check-annotations`, `--python-missing-return-check`, `--python-required-kwarg-checks`, `--python-check-typeddict-fields`, `--python-check-any-arg-attrs`, `--python-check-iter-none`. Does NOT change default semantics and does NOT imply `--python-raising-ops-check` (a separate runtime-exception-soundness axis).
- `--python-missing-return-check` — emit a property at the implicit fall-through of any function with a non-None return-type annotation. Fires only when the path is actually reachable.
- `--python-required-kwarg-checks` — flag missing `Required[...]` TypedDict keys at call sites.
- `--python-check-typeddict-fields` — flag unknown keys when constructing a TypedDict.
- `--python-raising-ops-check` — opt-in (default OFF) soundness mode: operations that can raise an exception but whose success the frontend cannot prove are modeled as *may-raise* (a nondet-guarded uncaught-exception path) instead of silently succeeding. Covers `int()`/`float()` of a non-constant string (`ValueError`), `os.*` file ops (`OSError`, via the declarative `@may_raise('Exc')` library decorator in `__cbmc__`), and `re.search`/`match`/`fullmatch` with a non-provably-string pattern (`TypeError`). The default favors precision (no false positives); the flag favors soundness. See the strings/soundness-audit notes in the plans doc.

### Go Frontend

- [doc/architectural/go-frontend-plan.md](doc/architectural/go-frontend-plan.md) - Design and status of the Go front-end: helper/converter split, representation of Go values, source models of the standard library, unsupported constructs (they fail a property of class "unsupported" when reached, never silently).
- [doc/architectural/go-data-races.md](doc/architectural/go-data-races.md) - Data-race check (`--go-race-check`): design, soundness argument, oracle runs, performance work.
- [doc/architectural/go-upstreaming.md](doc/architectural/go-upstreaming.md) - Ledger of the Go branch's changes outside `src/go` and their upstreaming state.

CLI flags worth knowing about: `--go-compiler gc|any` (the compiler's choices the specification leaves open, such as `append` capacities), `--go-race-check`, `--go-no-deadlock-check`, `--go-keep-unreachable` (no pruning of unreachable functions in the helper). `CBMC_GO_HELPER` names the helper binary.

### Architecture Decision Records (ADRs)
- [doc/ADR/](doc/ADR/) - Design decisions
- [doc/ADR/cpp_api_modularisation.md](doc/ADR/cpp_api_modularisation.md) - API design
- [doc/ADR/symex_ready_goto.md](doc/ADR/symex_ready_goto.md) - Symex design

### External Resources
- [Main Website](http://www.cprover.org/cbmc) - User documentation
- [GitHub Repository](https://github.com/diffblue/cbmc) - Public repository
- [CProver Manual](http://www.cprover.org/cprover-manual/) - User manual

---

## Quick Reference Card

### Common Tasks

| Task | Command |
|------|---------|
| Build everything | `cmake --build build` |
| Build CBMC only | `cmake --build build --target cbmc` |
| Run all tests | `ctest --test-dir build -V -L CORE -j$(nproc)` |
| Run unit tests | `cd unit && ../build/bin/unit` |
| Format code | `clang-format -i <file>` |
| Generate docs | `cd src && doxygen` |
| Create GOTO binary | `goto-cc -o out.gb input.c` |
| View GOTO program | `goto-instrument --show-goto-functions prog.gb` |
| Run CBMC | `cbmc program.gb` or `cbmc program.c` |
| Profile CBMC | `scripts/profile_cbmc.py --auto --runs 3` |

### Key Files to Know

- `src/goto-programs/goto_program.h` - Core IR structures
- `src/util/irep.h` - Base data structure
- `src/util/expr.h` - Expressions
- `src/util/type.h` - Types
- `src/util/symbol.h` - Symbols
- `src/goto-symex/goto_symext.h` - Symbolic execution
- `src/solvers/` - SAT/SMT interfaces

### Module Map (Key Dependencies)

```
cbmc → goto-instrument → goto-symex → {solvers, pointer-analysis}
goto-cc → cpp → ansi-c → langapi → goto-programs
goto-programs → util → big-int
```

---

## Tips for AI Assistants

### When Adding Features
1. Check existing patterns in similar code
2. Follow the module structure (don't cross module boundaries unnecessarily)
3. Add tests (unit and regression)
4. Update documentation
5. Follow coding standards (formatting, comments)

### When Debugging
1. Check if there's a regression test that demonstrates the issue
2. Use `goto-instrument --show-goto-functions` to inspect IR
3. Look for similar fixed bugs in git history
4. Check module dependencies if getting linker errors

### When Refactoring
1. Understand data flow first (see Navigation Tips)
2. Check impact on public interfaces
3. Run full test suite
4. Update documentation

### Common Pitfalls
- Don't break 80-char line limit (enforced by CI)
- Don't use `/* */` comments
- Don't forget Doxygen comments on public interfaces
- Don't skip regression tests
- Don't modify `irept` directly; use subclass accessors
- Don't forget to update submodules after pulling

### Understanding Output
- CBMC outputs verification results and traces
- Traces show path through program leading to property violation
- Check `source_locationt` in instructions for source mapping

---

**Last Updated:** 2026-01-19

This guide is maintained to help AI coding assistants work effectively with
CBMC. For questions or updates, refer to the main documentation or ask the
development team.
