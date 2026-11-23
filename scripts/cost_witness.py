#!/usr/bin/env python3

"""Worst-case witness search for cost counters.

For each input size n, find the maximal value of a cost counter added by
`goto-instrument --cost-instrument` and an input (a CBMC trace) that attains
it. The program under analysis reads its size from a preprocessor macro (by
default N), which is defined to n for each size.

For each size the driver
  1. compiles the program with goto-cc -DN=n;
  2. finds an unwinding bound U for which all unwinding assertions hold, by
     doubling U (starting at n + 2) up to --max-unwind. If no such bound is
     found, the result for this size is only a lower bound;
  3. maximises the counter by iterated threshold queries: goto-instrument
     --cost-assert <counter>:<c> adds `assert(counter <= c)` after each update
     of the counter, and cbmc either refutes it, returning a trace whose
     counter value v > c is a new lower bound, or proves it, making c an upper
     bound. The thresholds grow exponentially until the first proof and are
     then bisected, so the number of queries is logarithmic in the maximum.

The assertions are checked after each update, so executions that end in
exit() or abort(), or that violate other properties, are included. cbmc runs
with --no-standard-checks and --no-assertions, so that only the cost bounds
and the unwinding assertions are checked.

Finally, the growth of the maxima is classified: polynomials of degree up to
three are recognised exactly, otherwise the class with the least squared
error is reported. This is a heuristic for small n.

With --accelerate, each query program is additionally inlined
(goto-instrument --inline) and loop-accelerated
(goto-instrument --accelerate) after the cost instrumentation, so that a
single accelerated step stands for many loop iterations and updates the cost
counters by their closed forms. Acceleration under-approximates: the
unwinding bound (--unwind, default 3) no longer has to cover all loop
iterations, but the maxima are only lower bounds, as the search stops at the
first threshold that cbmc cannot exceed within the bound. The accelerators
constrain non-monotone loop conditions and array updates by quantified
formulas, which cbmc's SAT back-end ignores ("warning: ignoring forall"),
so that the accelerated program over-approximates the original one. Unless
cbmc uses Z3 (--cbmc-option=--z3), the driver therefore only inserts
accelerators without quantifiers (goto-instrument
--accelerate-quantifier-free); --allow-ignored-quantifiers inserts all of
them, and flags witnesses found with ignored quantifiers, which may be
spurious. --replay checks each size's witness on the un-accelerated
program: the values that
the witness trace assigns to the return values of input functions without a
body (nondet_*, __VERIFIER_nondet_*) are returned by stubs linked to the
cost-instrumented program, and cbmc searches for an execution that reaches
the witness value. Such an execution is real, so "confirmed" is sound;
"not confirmed" can also mean that the trace does not determine the inputs,
e.g. for input calls in accelerated loops.

With --accelerate-fallback, a query that times out (or for which the
solver reports an error, e.g. Z3 "unknown") does not end the search: the size is searched again with a smaller accelerated program,
first without the quantified accelerators of inner loops that the enclosing
loop's accelerators do not use (goto-instrument
--accelerate-drop-unused-inner), then also with --unwind 2, and finally
with the default bound and --accelerate-legacy-arrays (one nondet value per
accelerated execution, no accelerators for paths whose assignments read
arrays they write). The larger sizes keep the last level. Every level
under-approximates the program, so the maxima remain lower bounds; the best
value found at a level that timed out is kept.

Usage:
  scripts/cost_witness.py [options] program.c

Example:
  scripts/cost_witness.py --bin-dir build/bin --sizes 1-6 --counter steps \\
    regression/cost-witness/nested_loops/main.c
"""

import argparse
from fractions import Fraction
import json
import math
import os
import re
import resource
import shutil
import signal
import subprocess
import sys
import tempfile
import time


COUNTER_SYMBOLS = {
    "steps": "__CPROVER_cost_steps",
    "allocated-bytes": "__CPROVER_cost_allocated_bytes",
    "live-bytes": "__CPROVER_cost_live_bytes",
    "peak-live-bytes": "__CPROVER_cost_peak_live_bytes",
    "unknown-calls": "__CPROVER_cost_unknown_calls",
}


def counter_symbol(counter):
    """Return the symbol name of a counter given as for --cost-assert."""
    if counter in COUNTER_SYMBOLS:
        return COUNTER_SYMBOLS[counter]
    if counter.startswith("loop:") and "." in counter:
        function, number = counter[5:].rsplit(".", 1)
        return "__CPROVER_cost_loop_{}_{}".format(function, number)
    raise ValueError("unknown counter " + counter)


def parse_sizes(text):
    """Parse '1-5' or '1,2,4' or a combination such as '1-3,8'."""
    sizes = []
    for part in text.split(","):
        if "-" in part:
            low, high = part.split("-", 1)
            sizes.extend(range(int(low), int(high) + 1))
        else:
            sizes.append(int(part))
    return sizes


class QueryTimeout(Exception):
    pass


class ToolError(Exception):
    """cbmc reported an error or crashed, or goto-instrument --accelerate
    failed. The analysis stops at the current size."""
    pass


class SolverError(ToolError):
    """The solver gave no answer, e.g. Z3 returned "unknown"."""
    pass


class PartialTimeout(Exception):
    """A query of the search for a size timed out; best and trace are the
    best value found before (0 and None if there is none)."""
    def __init__(self, best, trace):
        super().__init__()
        self.best = best
        self.trace = trace


# The levels of --accelerate-fallback: extra goto-instrument --accelerate
# options, and the unwinding bound (None: --unwind or the default).
FALLBACK_LEVELS = [
    ([], None),
    (["--accelerate-drop-unused-inner"], None),
    (["--accelerate-drop-unused-inner"], 2),
    (["--accelerate-drop-unused-inner", "--accelerate-legacy-arrays"], None),
]


class Driver:
    def __init__(self, args):
        self.args = args
        self.symbol = counter_symbol(args.counter)
        self.queries = 0
        self.slowest_query = 0.0
        self.level = 0
        self.disabled = 0

        def tool(name):
            explicit = getattr(args, name.replace("-", "_"))
            if explicit:
                return explicit
            if args.bin_dir:
                return os.path.join(args.bin_dir, name)
            found = shutil.which(name)
            if found is None:
                sys.exit("cannot find " + name + ", use --bin-dir")
            return found

        self.goto_cc = tool("goto-cc")
        self.goto_instrument = tool("goto-instrument")
        self.cbmc = tool("cbmc")

    def run(self, command, timeout=None):
        """Run a command with the configured memory limit and the time limit
        timeout (default: --timeout)."""
        memory = self.args.memory_limit * 1024 * 1024

        def limit():
            try:
                resource.setrlimit(resource.RLIMIT_AS, (memory, memory))
            except (ValueError, OSError):
                pass  # not supported on all platforms, e.g., macOS

        if self.args.verbose:
            print("+ " + " ".join(command), file=sys.stderr)
        # Run the tool in a process group of its own, so that solver
        # processes that cbmc starts (e.g., z3) are killed on a timeout.
        process = subprocess.Popen(
            command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            universal_newlines=True, preexec_fn=limit,
            start_new_session=True)
        try:
            stdout, _ = process.communicate(
                timeout=timeout or self.args.timeout)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            process.communicate()
            raise QueryTimeout()
        return subprocess.CompletedProcess(command, process.returncode,
                                           stdout)

    def instrument(self, source_gb, target_gb, bound=None,
                   accelerate=None):
        """Add cost counters and, if bound is given, the threshold assertion.
        If accelerate (default: --accelerate) is set, then also inline and
        accelerate the program."""
        if accelerate is None:
            accelerate = self.args.accelerate
        command = [self.goto_instrument, "--cost-instrument"]
        command += self.args.instrument_option
        if bound is not None:
            command += ["--cost-assert", "{}:{}".format(self.args.counter,
                                                        bound)]
        instrumented_gb = target_gb + ".cost" if accelerate else target_gb
        result = self.run(command + [source_gb, instrumented_gb])
        if result.returncode != 0:
            sys.exit("goto-instrument failed:\n" + result.stdout)
        if accelerate:
            self.accelerate(instrumented_gb, target_gb)

    def accelerate(self, source_gb, target_gb):
        """Inline the program and accelerate its loops. Unlike
        regression/acceleration/accelerate.sh, this does not use
        --remove-pointers, as the symbols that it introduces have no mode,
        which makes cbmc fail when printing a JSON trace."""
        inlined_gb = target_gb + ".inlined"
        result = self.run([self.goto_instrument, "--inline", source_gb,
                           inlined_gb])
        if result.returncode != 0:
            sys.exit("goto-instrument --inline failed:\n" + result.stdout)
        result = self.run([self.goto_instrument, "--accelerate"] +
                          accelerate_options(self.args) +
                          FALLBACK_LEVELS[self.level][0] +
                          [inlined_gb, target_gb])
        if result.returncode != 0:
            raise ToolError("goto-instrument --accelerate failed:\n" +
                            result.stdout[-2000:])
        self.accelerators = sum(
            int(line.split()[1]) for line in result.stdout.splitlines()
            if line.startswith("Added ") and "accelerator" in line)
        self.disabled = sum(
            int(line.split()[1]) for line in result.stdout.splitlines()
            if line.startswith("Disabled ") and "accelerator" in line)

    def cbmc_json(self, gb, unwind, extra, timeout=None):
        command = [self.cbmc, gb, "--json-ui", "--no-standard-checks",
                   "--no-assertions", "--unwind", str(unwind)]
        command += extra + self.args.cbmc_option
        self.queries += 1
        start = time.time()
        result = self.run(command, timeout)
        self.slowest_query = max(self.slowest_query, time.time() - start)
        try:
            messages = json.loads(result.stdout)
        except ValueError:
            raise ToolError("cannot parse cbmc output:\n" +
                            result.stdout[-2000:])
        for message in messages:
            if message.get("messageType") == "ERROR":
                raise ToolError("cbmc error: " + message.get(
                    "messageText", json.dumps(message)[:2000]))
            # The solver may fail without an error message, e.g., when an
            # SMT solver returns "unknown".
            if message.get("cProverStatus") == "error":
                raise SolverError("cbmc: VERIFICATION ERROR")
            if message.get("messageType") == "WARNING" and \
                    message.get("messageText", "").startswith(
                        ("warning: ignoring forall",
                         "warning: ignoring exists")):
                self.quantifiers_ignored = True
        # Results are listed under "result", except with --stop-on-fail,
        # which emits the failed property as a message of its own.
        results = []
        for message in messages:
            if "property" in message and "status" in message:
                results.append(message)
            results += message.get("result", [])
        return results

    def is_complete(self, instrumented_gb, unwind):
        """Check that all unwinding assertions hold at the given bound."""
        results = self.cbmc_json(instrumented_gb, unwind,
                                 ["--unwinding-assertions"])
        return not any(is_failure(r) for r in results
                       if ".unwind." in r["property"])

    def query(self, gb, query_gb, unwind, bound):
        """Is there an execution where the counter exceeds bound?

        Returns None if not, else the pair (counter value, trace)."""
        start = time.time()
        self.instrument(gb, query_gb, bound)
        results = self.cbmc_json(
            query_gb, unwind,
            ["--no-unwinding-assertions", "--stop-on-fail", "--trace"])
        # A query comprises instrumentation, acceleration and cbmc.
        self.slowest_query = max(self.slowest_query, time.time() - start)
        for result in results:
            if not is_cost_bound(result) or not is_failure(result):
                continue
            value = None
            for step in result.get("trace", []):
                if step.get("stepType") == "assignment" and \
                        step.get("lhs") == self.symbol:
                    value = int(step["value"]["data"].rstrip("ul"))
            if value is None or value <= bound:
                value = bound + 1
            return value, result["trace"]
        return None

    def maximise(self, gb, query_gb, unwind, best=0, trace=None):
        """Exponential then binary search for the maximal counter value,
        starting from a known lower bound best (with its trace)."""
        upper = None
        bound = best
        while True:
            try:
                found = self.query(gb, query_gb, unwind, bound)
            except (QueryTimeout, SolverError):
                # With --accelerate-fallback, a solver that gives no answer
                # is treated like a time-out.
                if not self.args.accelerate_fallback:
                    raise
                raise PartialTimeout(best, trace)
            if found is None:
                upper = bound
            else:
                best, trace = found
            if upper is not None and best >= upper:
                break
            # Counters are 64-bit and saturate.
            bound = min(2 * best, 2 ** 64 - 1) if upper is None else \
                (best + upper) // 2
        return best, trace

    def analyse_size(self, size, workdir):
        gb = os.path.join(workdir, "n{}.gb".format(size))
        query_gb = os.path.join(workdir, "n{}-query.gb".format(size))
        command = [self.goto_cc, "-D{}={}".format(self.args.size_macro, size),
                   self.args.program, "-o", gb] + self.args.goto_cc_option
        result = self.run(command)
        if result.returncode != 0:
            sys.exit("goto-cc failed:\n" + result.stdout)

        start = time.time()
        self.queries = 0
        self.slowest_query = 0.0
        self.quantifiers_ignored = False
        self.accelerators = None
        if self.args.accelerate:
            # The accelerated program also contains all original paths, so
            # unwinding assertions cannot hold below the original bound:
            # completeness is not checked, the maxima are lower bounds.
            unwind = self.accelerated_unwind()
            complete = False
        else:
            unwind = self.args.unwind or size + 2
            self.instrument(gb, query_gb)
            complete = self.is_complete(query_gb, unwind)
            while not complete and not self.args.unwind and \
                    2 * unwind <= self.args.max_unwind:
                unwind *= 2
                complete = self.is_complete(query_gb, unwind)

        best, trace = 0, None
        while True:
            try:
                value, trace = self.maximise(gb, query_gb, unwind, best,
                                             trace)
                break
            except PartialTimeout as timeout:
                if self.level + 1 == len(FALLBACK_LEVELS):
                    raise QueryTimeout()
                best, trace = timeout.best, timeout.trace
                self.level += 1
                if self.level == 1:
                    # Skip the level if it disables nothing.
                    self.instrument(gb, query_gb, best)
                    if self.disabled == 0:
                        self.level += 1
                unwind = self.accelerated_unwind()
        result = {
            "size": size,
            "max": value,
            "exact": complete,
            "unwind": unwind,
            "queries": self.queries,
            "seconds": round(time.time() - start, 2),
            "slowest_query_seconds": round(self.slowest_query, 2),
            "inputs": witness_inputs(trace),
        }
        if self.args.accelerate:
            result["accelerators"] = self.accelerators
            result["fallback_level"] = self.level
            result["quantifiers_ignored"] = self.quantifiers_ignored
            result["quantifier_free"] = \
                "--accelerate-quantifier-free" in accelerate_options(self.args)
        if self.args.replay and trace is not None:
            result["replay"] = self.replay(gb, workdir, size, value, trace)
        return result

    def accelerated_unwind(self):
        """The unwinding bound for accelerated programs at the current
        fallback level."""
        unwind = self.args.unwind or 3
        level_unwind = FALLBACK_LEVELS[self.level][1]
        return unwind if level_unwind is None else min(unwind, level_unwind)

    def replay(self, gb, workdir, size, value, trace):
        """Search the un-accelerated program for an execution in which the
        counter reaches value, with the input functions returning the values
        recorded in trace. Returns a dict with the "status" "confirmed",
        "not confirmed" or "timeout", and the numbers of pinned values."""
        stubs, pinned = input_stubs(trace)
        stub_c = os.path.join(workdir, "n{}-replay-stubs.c".format(size))
        with open(stub_c, "w") as f:
            f.write(stubs)
        stub_gb = os.path.join(workdir, "n{}-replay-stubs.gb".format(size))
        replay_gb = os.path.join(workdir, "n{}-replay.gb".format(size))
        start = time.time()
        try:
            # Instrument first and link the stubs afterwards, so that the
            # stubs' bodies do not add to the counters.
            self.instrument(gb, replay_gb + ".cost", value - 1,
                            accelerate=False)
            result = self.run([self.goto_cc, "-c", stub_c, "-o", stub_gb])
            if result.returncode != 0:
                sys.exit("goto-cc failed on replay stubs:\n" + result.stdout)
            result = self.run([self.goto_cc, replay_gb + ".cost", stub_gb,
                               "-o", replay_gb])
            if result.returncode != 0:
                sys.exit("goto-cc failed to link replay stubs:\n" +
                         result.stdout)
            unwind = self.args.replay_unwind or max(value, size) + 2
            results = self.cbmc_json(
                replay_gb, unwind,
                ["--no-unwinding-assertions", "--stop-on-fail"],
                self.args.replay_timeout)
            confirmed = any(is_cost_bound(r) and is_failure(r)
                            for r in results)
            status = "confirmed" if confirmed else "not confirmed"
        except QueryTimeout:
            status = "timeout"
        except ToolError as error:
            status = "error: " + str(error).splitlines()[0]
        return {"status": status, "pinned_values": pinned,
                "seconds": round(time.time() - start, 2)}


def is_cost_bound(result):
    """The property is a threshold assertion of --cost-assert. Its name is
    F.cost-bound.N, or cost-bound.N after inlining."""
    return re.search(r"(^|\.)cost-bound\.", result["property"]) is not None


def is_failure(result):
    """The status is FAILURE, or failed with --stop-on-fail."""
    return result["status"].upper().startswith("FAIL")


def witness_inputs(trace):
    """Summarise a trace: the first visible assignment to each non-internal
    variable, which for inputs is the value chosen by the solver."""
    if trace is None:
        return []
    inputs = []
    seen = set()
    for step in trace:
        if step.get("stepType") != "assignment" or step.get("hidden") or \
                step.get("internal"):
            continue
        lhs = step.get("lhs", "")
        if lhs.startswith("__CPROVER") or "return_value" in lhs or \
                lhs in seen:
            continue
        seen.add(lhs)
        inputs.append("{}={}".format(lhs, step["value"].get("data")))
    return inputs


def input_stubs(trace):
    """C definitions of the input functions called in trace that return, in
    order, the values the trace assigns to their return values, and
    nondeterministic values once these are exhausted. Returns the pair
    (C code, number of recorded values)."""
    values = {}
    types = {}
    last = None
    for step in trace:
        if step.get("stepType") != "assignment":
            continue
        lhs = step.get("lhs", "")
        match = re.match(r"^return_value_((?:__VERIFIER_)?nondet_\w*?)"
                         r"(\$\d+)?$", lhs)
        value = step.get("value", {})
        if match is None or "binary" not in value or \
                match.group(1).startswith("__VERIFIER_nondet___CPROVER"):
            last = None
            continue
        function = match.group(1)
        # A declaration and the assignment of the call's result both
        # assign the return value: keep the last of consecutive assignments.
        if last == lhs:
            values[function][-1] = value
        else:
            values.setdefault(function, []).append(value)
        types[function] = value.get("type")
        last = lhs
    code = []
    pinned = 0
    for function, recorded in sorted(values.items()):
        c_type = types[function]
        literals = ["({})0x{:x}ull".format(c_type, int(v["binary"], 2))
                    for v in recorded]
        pinned += len(literals)
        code.append(
            "{t} __replay_free_{f}(void);\n"
            "{t} {f}(void)\n"
            "{{\n"
            "  static const {t} values[] = {{{v}}};\n"
            "  static unsigned long next;\n"
            "  if(next < {n})\n"
            "    return values[next++];\n"
            "  return __replay_free_{f}();\n"
            "}}\n".format(t=c_type, f=function, v=", ".join(literals),
                          n=len(literals)))
    return "".join(code), pinned


GROWTH_CLASSES = [
    ("O(1)", lambda n: 1.0),
    ("O(log n)", lambda n: math.log2(n)),
    ("O(n)", lambda n: float(n)),
    ("O(n log n)", lambda n: n * math.log2(n)),
    ("O(n^2)", lambda n: float(n * n)),
    ("O(n^3)", lambda n: float(n ** 3)),
    ("O(2^n)", lambda n: 2.0 ** n),
]


def least_squares(columns, ys):
    """Solve the normal equations for ys ~ sum(c_i * columns[i])."""
    k = len(columns)
    matrix = []
    for i in range(k):
        row = [sum(a * b for a, b in zip(columns[i], columns[j]))
               for j in range(k)]
        row.append(sum(a * y for a, y in zip(columns[i], ys)))
        matrix.append(row)
    for col in range(k):
        pivot = max(range(col, k), key=lambda r: abs(matrix[r][col]))
        if matrix[pivot][col] == 0 or abs(matrix[pivot][col]) < 1e-12:
            return None
        matrix[col], matrix[pivot] = matrix[pivot], matrix[col]
        for row in range(k):
            if row != col:
                factor = matrix[row][col] / matrix[col][col]
                matrix[row] = [a - factor * b
                               for a, b in zip(matrix[row], matrix[col])]
    return [matrix[i][k] / matrix[i][i] for i in range(k)]


def polynomial_degree(points):
    """If the maxima are exactly a polynomial of degree d <= 3 in n, fitted
    from at least d + 2 sizes, return the pair of the smallest such d and the
    leading coefficient, else None. Uses exact rational arithmetic."""
    for degree in range(0, 4):
        if len(points) < degree + 2:
            return None
        columns = [[Fraction(n) ** k for n, _ in points]
                   for k in range(degree, -1, -1)]
        coefficients = least_squares(columns, [Fraction(v) for _, v in points])
        if coefficients is None:
            continue
        if degree > 0 and coefficients[0] == 0:
            continue
        if all(sum(c * col[i] for c, col in zip(coefficients, columns)) == v
               for i, (_, v) in enumerate(points)):
            return degree, float(coefficients[0])
    return None


def fit_growth(points):
    """Classify the growth of the maxima: polynomials of degree up to three
    are recognised exactly; otherwise choose the class f for which
    a * f(n) + b (a > 0) has the least squared error.

    Returns (name, a)."""
    polynomial = polynomial_degree(points)
    if polynomial is not None:
        degree, coefficient = polynomial
        return ["O(1)", "O(n)", "O(n^2)", "O(n^3)"][degree], coefficient
    best = None
    for name, f in GROWTH_CLASSES[1:]:
        try:
            columns = [[f(n) for n, _ in points], [1.0] * len(points)]
        except OverflowError:
            continue  # e.g., 2^n for large n
        coefficients = least_squares(columns, [v for _, v in points])
        if coefficients is None or coefficients[0] <= 0:
            continue
        error = sum((coefficients[0] * f(n) + coefficients[1] - v) ** 2
                    for n, v in points)
        if best is None or error < best[0]:
            best = (error, name, coefficients[0])
    return None if best is None else best[1:]


def accelerate_options(args):
    """The options of goto-instrument --accelerate: only accelerators without
    quantifiers unless cbmc uses Z3 or --allow-ignored-quantifiers is
    given."""
    options = list(args.accelerate_option)
    if "--z3" not in args.cbmc_option and \
            not args.allow_ignored_quantifiers and \
            "--accelerate-quantifier-free" not in options:
        options.append("--accelerate-quantifier-free")
    return options


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    parser.add_argument("program", help="C source file")
    parser.add_argument("--counter", default="steps",
                        help="counter to maximise, as for --cost-assert: "
                        "steps, allocated-bytes, live-bytes, "
                        "peak-live-bytes, unknown-calls, loop:F.N "
                        "(default: steps)")
    parser.add_argument("--sizes", default="1-5",
                        help="sizes to analyse, e.g. 1-5 or 1,2,4 "
                        "(default: 1-5)")
    parser.add_argument("--size-macro", default="N",
                        help="macro that holds the size (default: N)")
    parser.add_argument("--bin-dir",
                        help="directory with goto-cc, goto-instrument and "
                        "cbmc (default: search PATH)")
    for tool in ("goto-cc", "goto-instrument", "cbmc"):
        parser.add_argument("--" + tool, help="path of " + tool +
                            " (overrides --bin-dir)")
    parser.add_argument("--unwind", type=int,
                        help="fixed unwinding bound (default: search, "
                        "starting at size + 2)")
    parser.add_argument("--max-unwind", type=int, default=64,
                        help="largest unwinding bound tried (default: 64)")
    parser.add_argument("--timeout", type=int, default=60,
                        help="time limit per tool run in seconds "
                        "(default: 60)")
    parser.add_argument("--memory-limit", type=int, default=16384,
                        help="address-space limit per tool run in MB "
                        "(default: 16384)")
    parser.add_argument("--goto-cc-option", action="append", default=[],
                        help="extra goto-cc option (may be repeated)")
    parser.add_argument("--instrument-option", action="append", default=[],
                        help="extra goto-instrument option, e.g. "
                        "--cost-loop-counters (may be repeated)")
    parser.add_argument("--cbmc-option", action="append", default=[],
                        help="extra cbmc option (may be repeated)")
    parser.add_argument("--accelerate", action="store_true",
                        help="inline and accelerate the loops of each query "
                        "program (goto-instrument --accelerate); the maxima "
                        "are then lower bounds")
    parser.add_argument("--accelerate-option", action="append", default=[],
                        help="extra goto-instrument --accelerate option, "
                        "e.g. --z3 (may be repeated)")
    parser.add_argument("--accelerate-fallback", action="store_true",
                        help="with --accelerate, search a size again with "
                        "a smaller accelerated program when a query times "
                        "out (see above)")
    parser.add_argument("--allow-ignored-quantifiers", action="store_true",
                        help="with --accelerate and without "
                        "--cbmc-option=--z3, also insert accelerators with "
                        "quantifiers, which cbmc's SAT back-end ignores, so "
                        "that witnesses may be spurious")
    parser.add_argument("--replay", action="store_true",
                        help="check each witness on the un-accelerated "
                        "program with the inputs recorded in the witness")
    parser.add_argument("--replay-unwind", type=int,
                        help="unwinding bound for --replay (default: the "
                        "larger of the witness value and the size, plus 2)")
    parser.add_argument("--replay-timeout", type=int,
                        help="time limit of the cbmc run of --replay in "
                        "seconds (default: --timeout)")
    parser.add_argument("--json", action="store_true",
                        help="print results as JSON")
    parser.add_argument("--no-inputs", action="store_true",
                        help="do not print the witness assignments")
    parser.add_argument("--verbose", action="store_true",
                        help="print the commands that are run")
    args = parser.parse_args()

    if args.counter.startswith("loop:") and \
            "--cost-loop-counters" not in args.instrument_option:
        args.instrument_option.append("--cost-loop-counters")

    driver = Driver(args)
    results = []
    workdir = tempfile.mkdtemp(prefix="cost-witness-")
    try:
        for size in parse_sizes(args.sizes):
            try:
                result = driver.analyse_size(size, workdir)
            except QueryTimeout:
                result = {"size": size, "timeout": True}
            except ToolError as error:
                result = {"size": size, "error": str(error)}
            results.append(result)
            if not args.json:
                print_result(result, args)
                sys.stdout.flush()
            if result.get("timeout") or result.get("error"):
                break
    finally:
        shutil.rmtree(workdir, ignore_errors=True)

    points = [(r["size"], r["max"]) for r in results if "max" in r]
    sizes = [n for n, _ in points if n > 0]
    growth = fit_growth([p for p in points if p[0] > 0]) \
        if len(sizes) >= 4 else None
    if args.json:
        print(json.dumps({"counter": args.counter, "results": results,
                          "growth": growth and growth[0]}, indent=2))
    elif growth is not None:
        print("growth: {} (coefficient {:.3g})".format(*growth))
    elif len(sizes) >= 4:
        print("growth: no class fits")


def print_result(result, args):
    if result.get("timeout"):
        print("n={}: timeout after {} s".format(result["size"],
                                                args.timeout))
        return
    if result.get("error"):
        print("n={}: {}".format(result["size"], result["error"]))
        return
    if args.accelerate:
        qualifier = " (lower bound: accelerated, {} accelerator(s){})".format(
            result["accelerators"],
            ", quantifiers ignored by the solver: witness may be spurious"
            if result["quantifiers_ignored"] else "")
    elif not result["exact"]:
        qualifier = " (lower bound: unwinding incomplete)"
    else:
        qualifier = ""
    print("n={}: max {} = {}{} (unwind {}, {} queries, {} s)".format(
        result["size"], args.counter, result["max"], qualifier,
        result["unwind"], result["queries"], result["seconds"]))
    if "replay" in result:
        print("  replay on the un-accelerated program: {} ({} pinned input "
              "values, {} s)".format(result["replay"]["status"],
                                     result["replay"]["pinned_values"],
                                     result["replay"]["seconds"]))
    if not args.no_inputs and result["inputs"]:
        print("  witness: " + ", ".join(result["inputs"]))


if __name__ == "__main__":
    main()
