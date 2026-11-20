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
import resource
import shutil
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


class Driver:
    def __init__(self, args):
        self.args = args
        self.symbol = counter_symbol(args.counter)
        self.queries = 0
        self.slowest_query = 0.0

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

    def run(self, command):
        """Run a command with the configured time and memory limits."""
        memory = self.args.memory_limit * 1024 * 1024

        def limit():
            try:
                resource.setrlimit(resource.RLIMIT_AS, (memory, memory))
            except (ValueError, OSError):
                pass  # not supported on all platforms, e.g., macOS

        if self.args.verbose:
            print("+ " + " ".join(command), file=sys.stderr)
        try:
            return subprocess.run(
                command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                universal_newlines=True, timeout=self.args.timeout,
                preexec_fn=limit)
        except subprocess.TimeoutExpired:
            raise QueryTimeout()

    def instrument(self, source_gb, target_gb, bound=None):
        command = [self.goto_instrument, "--cost-instrument"]
        command += self.args.instrument_option
        if bound is not None:
            command += ["--cost-assert", "{}:{}".format(self.args.counter,
                                                        bound)]
        result = self.run(command + [source_gb, target_gb])
        if result.returncode != 0:
            sys.exit("goto-instrument failed:\n" + result.stdout)

    def cbmc_json(self, gb, unwind, extra):
        command = [self.cbmc, gb, "--json-ui", "--no-standard-checks",
                   "--no-assertions", "--unwind", str(unwind)]
        command += extra + self.args.cbmc_option
        self.queries += 1
        start = time.time()
        result = self.run(command)
        self.slowest_query = max(self.slowest_query, time.time() - start)
        try:
            messages = json.loads(result.stdout)
        except ValueError:
            sys.exit("cannot parse cbmc output:\n" + result.stdout[-2000:])
        for message in messages:
            if message.get("messageType") == "ERROR":
                sys.exit("cbmc error: " + message["messageText"])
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
        self.instrument(gb, query_gb, bound)
        results = self.cbmc_json(
            query_gb, unwind,
            ["--no-unwinding-assertions", "--stop-on-fail", "--trace"])
        for result in results:
            if ".cost-bound." not in result["property"] or \
                    not is_failure(result):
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

    def maximise(self, gb, query_gb, unwind):
        """Exponential then binary search for the maximal counter value."""
        best, trace = 0, None
        upper = None
        bound = 0
        while True:
            found = self.query(gb, query_gb, unwind, bound)
            if found is None:
                upper = bound
            else:
                best, trace = found
            if upper is not None and best >= upper:
                break
            bound = 2 * best if upper is None else (best + upper) // 2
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
        unwind = self.args.unwind or size + 2
        self.instrument(gb, query_gb)
        complete = self.is_complete(query_gb, unwind)
        while not complete and not self.args.unwind and \
                2 * unwind <= self.args.max_unwind:
            unwind *= 2
            complete = self.is_complete(query_gb, unwind)

        value, trace = self.maximise(gb, query_gb, unwind)
        return {
            "size": size,
            "max": value,
            "exact": complete,
            "unwind": unwind,
            "queries": self.queries,
            "seconds": round(time.time() - start, 2),
            "slowest_query_seconds": round(self.slowest_query, 2),
            "inputs": witness_inputs(trace),
        }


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
        columns = [[f(n) for n, _ in points], [1.0] * len(points)]
        coefficients = least_squares(columns, [v for _, v in points])
        if coefficients is None or coefficients[0] <= 0:
            continue
        error = sum((coefficients[0] * f(n) + coefficients[1] - v) ** 2
                    for n, v in points)
        if best is None or error < best[0]:
            best = (error, name, coefficients[0])
    return None if best is None else best[1:]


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
            results.append(result)
            if not args.json:
                print_result(result, args)
                sys.stdout.flush()
            if result.get("timeout"):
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
    print("n={}: max {} = {}{} (unwind {}, {} queries, {} s)".format(
        result["size"], args.counter, result["max"],
        "" if result["exact"] else " (lower bound: unwinding incomplete)",
        result["unwind"], result["queries"], result["seconds"]))
    if not args.no_inputs and result["inputs"]:
        print("  witness: " + ", ".join(result["inputs"]))


if __name__ == "__main__":
    main()
