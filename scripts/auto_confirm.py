#!/usr/bin/env python3

"""Automatic confirmation of a performance finding by measured cost growth.

A finding (for example from goto-analyzer --perf-findings) names a function,
the loop that repeats work, and possibly the callee that does the repeated
work. This script measures, with CBMC, how the worst-case cost of one call
of an entry function grows with a size parameter N, and classifies the
growth (constant, linear, quadratic, cubic). The entry function is the
finding's function or an exported function that calls it.

Model (all of it is an over-approximation of the program's executions,
except for the bound N):
  - Bodies: only the entry function, the functions on call paths from the
    entry function to the finding's function, the finding's function and
    the functions it calls directly (to --function-depth), the named
    callees and the functions they call directly (to --callee-depth) keep
    their bodies. The other functions that these call directly get
    generated bodies that return a non-deterministic value: NULL or a
    fresh object for pointers (goto-instrument --generate-function-body,
    nondet-return). Their cost is not counted, and their side effects on
    arguments and globals are not modelled. This includes C library
    functions: malloc and realloc return 1-byte objects, so realloc's
    copying cost is at most one byte per call, and strlen, strcat, ...
    cost nothing. With --library-models, these get CBMC's library models
    instead, whose loops and cost summaries are counted; on the breadth
    findings that made queries slower and string operations quadratic
    for true and false findings alike, so it is not the default.
  - State: the entry function's parameters and the globals that the kept
    functions use are non-deterministic (goto-harness --harness-type
    call-function --nondet-reachable-globals), pointers as trees of fresh
    objects (--tree-depth levels deep, default 3; with --tree-depth n as
    deep as the size, so that lists the harness creates have up to N
    elements).
  - Size: every loop runs at most N iterations per entry, and recursion is
    at most N deep (cbmc --unwind N --no-unwinding-assertions: executions
    that need more are discarded). Arrays that the harness allocates for
    parameters have at most N elements.
  - Cost: goto-instrument --cost-instrument counts steps (loop back-edges,
    function entries and C library summaries, e.g. memcpy n, realloc
    min(old, new)) and, per loop, its taken back-edges. Reported are the
    maxima of steps, of the finding's loop, of the loop at the finding's
    site (for searches, the inner loop) and of the loops of the named
    callees (at most four; e.g. the walk to the end of a list).

For each size, one cbmc run decides a geometric grid of thresholds for all
counters at once (goto-instrument --cost-assert, several bounds per
counter), which brackets each maximum; a second run with evenly spaced
thresholds inside the brackets makes most maxima exact. A run that
exceeds --timeout ends the search; growth is classified from the sizes
done.

Output: one JSON object (stdout, or --output) with the sizes, the maxima
(as [lower, upper] brackets), the growth class per counter, the time used
and, if the pipeline failed, the failure reason.

Usage:
  scripts/auto_confirm.py --bin-dir build/bin --function f --loop-line 12 \\
    [--site-line 14] [--source-file f.c] [--callee g] [--entry e] \\
    [--link lib.so] --work-dir /tmp/w program.o
"""

import argparse
import json
import math
import os
import re
import resource
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cost_witness import fit_growth, polynomial_degree  # noqa: E402

HARNESS = "auto_confirm_harness"
# The program read with its shared libraries is written once (without the
# removed bodies); the later steps must not load the libraries again, or
# the libraries' definitions would replace the removed bodies.
NO_LIBRARIES = ["--no-load-shared-libraries"]
# functions that must not get generated bodies: CPROVER and compiler
# built-ins, and the harness itself
NO_STUB_PREFIXES = ("__CPROVER", "__builtin_", "__VERIFIER", "__atomic_",
                    "__sync_", "__fortify", HARNESS)


class PipelineFailure(Exception):
    """A step of the pipeline failed; reason is a short category, detail
    the tool's message."""

    def __init__(self, reason, detail=""):
        super().__init__(reason)
        self.reason = reason
        self.detail = detail


class Tools:
    """Runs the CBMC tools with a time and memory limit."""

    def __init__(self, args):
        self.args = args
        self.log = []

        def tool(name):
            path = getattr(args, name.replace("-", "_"), None)
            if path:
                return path
            if args.bin_dir:
                return os.path.join(args.bin_dir, name)
            return name

        self.goto_cc = tool("goto-cc")
        self.goto_instrument = tool("goto-instrument")
        self.goto_harness = tool("goto-harness")
        self.cbmc = tool("cbmc")

    def run(self, command, timeout, step):
        """Run command; return (returncode, stdout, stderr, seconds).
        Raise PipelineFailure on a time-out or memory exhaustion."""
        memory = self.args.memory_limit * 1024 * 1024

        def limit():
            resource.setrlimit(resource.RLIMIT_AS, (memory, memory))
            # a backstop if this script is killed before the tool ends
            resource.setrlimit(resource.RLIMIT_CPU,
                               (timeout + 30, timeout + 60))

        start = time.monotonic()
        try:
            process = subprocess.run(
                command, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                stdin=subprocess.DEVNULL, timeout=timeout,
                preexec_fn=limit, universal_newlines=True,
                errors="replace")
        except subprocess.TimeoutExpired:
            seconds = time.monotonic() - start
            self.log.append({"step": step, "seconds": round(seconds, 2),
                             "result": "timeout"})
            raise PipelineFailure(step + " timeout",
                                  "more than %d s" % timeout)
        seconds = time.monotonic() - start
        out_of_memory = process.returncode != 0 and (
            "std::bad_alloc" in process.stderr or
            "Out of memory" in process.stderr or
            "out of memory" in process.stdout)
        self.log.append({"step": step, "seconds": round(seconds, 2),
                         "result": "out of memory" if out_of_memory
                         else process.returncode})
        if out_of_memory:
            raise PipelineFailure(step + " out of memory",
                                  "more than %d MiB" % self.args.memory_limit)
        return process.returncode, process.stdout, process.stderr, seconds

    def checked(self, command, timeout, step):
        """As run, but raise PipelineFailure if the tool fails."""
        code, out, err, _ = self.run(command, timeout, step)
        if code != 0:
            raise PipelineFailure(step + " failed", error_summary(out, err))
        return out


def error_summary(out, err):
    """The most informative line of a tool's failure output."""
    text = err + "\n" + out
    for pattern in (r"^Reason: .*$", r"^Condition: .*$",
                    r"^.*(?:error|ERROR)[: ].*$", r"^.*exception.*$"):
        match = re.search(pattern, text, re.MULTILINE)
        if match:
            return match.group(0).strip()[:300]
    lines = [line for line in text.splitlines() if line.strip()]
    return lines[-1][:300] if lines else ""


def parse_loops(text):
    """Parse goto-instrument --show-loops: [(loop id, function, file,
    line)]."""
    loops = []
    for match in re.finditer(
            r"^Loop (\S+):\n\s+file (.*?) line (\d+) function (\S+)",
            text, re.MULTILINE):
        loops.append((match.group(1), match.group(4), match.group(2),
                      int(match.group(3))))
    return loops


def parse_functions(text):
    """Parse goto-instrument --list-goto-functions: {name: has body}."""
    functions = {}
    for match in re.finditer(r"^(\S+) /\* (.*?) \*/$", text, re.MULTILINE):
        functions[match.group(1)] = "body not available" not in match.group(2)
    return functions


def parse_call_graph(text):
    """Parse goto-instrument --call-graph: {caller: {callees}}."""
    graph = {}
    for match in re.finditer(r"^\s*\"?([^\s\"]+)\"? -> \"?([^\s\"]+)\"?",
                             text, re.MULTILINE):
        graph.setdefault(match.group(1), set()).add(match.group(2))
    return graph


def pointer_parameters(symbol_list, function):
    """Names of the parameters of function (from goto-instrument
    --list-symbols) that are pointers to data other than void: the harness
    treats them as arrays of up to N elements."""
    match = re.search(r"^%s (.*)$" % re.escape(function), symbol_list,
                      re.MULTILINE)
    if not match:
        return []
    signature = match.group(1)
    start = signature.find("(")
    if start < 0 or not signature.endswith(")"):
        return []
    parameters, depth, current = [], 0, ""
    for char in signature[start + 1:-1]:
        if char == "," and depth == 0:
            parameters.append(current)
            current = ""
            continue
        depth += {"(": 1, "[": 1, ")": -1, "]": -1}.get(char, 0)
        current += char
    parameters.append(current)
    names = []
    for parameter in parameters:
        parameter = parameter.strip()
        name = re.search(r"([A-Za-z_$][\w$]*)$", parameter)
        if not name or "*" not in parameter or "(" in parameter:
            continue
        base = parameter[:name.start()].replace("const", "").strip()
        if base in ("void *", "void*"):
            continue
        names.append(name.group(1))
    return names


def matches_base_name(identifier, base_name):
    """Whether a function identifier names a function whose source name is
    base_name: file-local functions may be renamed when linking."""
    if identifier == base_name:
        return True
    if identifier.startswith(base_name + "$"):
        return True
    return identifier.endswith("_" + base_name) and \
        "file_local" in identifier


def same_file(goto_file, source_file):
    """Whether the file name of a goto source location is source_file
    (compared by base name: the paths are relative to different build
    directories)."""
    if not source_file:
        return True
    return os.path.basename(goto_file) == os.path.basename(source_file)


def resolve_function(base_name, functions, loops, source_file, line):
    """The identifier of the function base_name that has a body, preferring
    one with a loop at source_file:line."""
    candidates = [f for f, body in functions.items()
                  if body and matches_base_name(f, base_name)]
    if not candidates:
        return None
    for candidate in candidates:
        for _, function, file, loop_line in loops:
            if function == candidate and loop_line == line and \
                    same_file(file, source_file):
                return candidate
    return candidates[0]


def loop_at(loops, function, source_file, line):
    """The loop of function at source_file:line, or None. If several loops
    start on the line, the outermost (the last one numbered) is taken."""
    found = [loop for loop, f, file, loop_line in loops
             if f == function and loop_line == line and
             same_file(file, source_file)]
    return found[-1] if found else None


def loop_ending_after(loops, function, source_file, line, site_line):
    """For a loop whose header is not reported at its first line (goto-
    instrument --show-loops gives the line of the back-edge, the condition
    of a do-while loop): the first loop, in the numbering order, whose
    back-edge is at or after line and, if a site line after it is known,
    after the site (which is inside the loop, possibly in an inner loop
    whose back-edge is reported at the site's line). Inner loops are
    numbered before the loops that contain them."""
    lower = site_line + 1 if site_line and site_line > line else line
    for loop, f, file, loop_line in loops:
        if f == function and loop_line >= lower and \
                same_file(file, source_file):
            return loop
    return None


def reachable(graph, start, depth=None):
    """Functions reachable from start (including it), within depth calls."""
    seen = {start}
    frontier = [start]
    level = 0
    while frontier and (depth is None or level < depth):
        level += 1
        next_frontier = []
        for function in frontier:
            for callee in graph.get(function, ()):
                if callee not in seen:
                    seen.add(callee)
                    next_frontier.append(callee)
        frontier = next_frontier
    return seen


def functions_on_paths(graph, entry, target):
    """Functions on call paths from entry to target (both included); empty
    if target is not reachable from entry."""
    forward = reachable(graph, entry)
    if target not in forward:
        return set()
    reverse = {}
    for caller, callees in graph.items():
        for callee in callees:
            reverse.setdefault(callee, set()).add(caller)
    backward = reachable(reverse, target)
    return forward & backward


def ecma_alternatives(names):
    """An ECMAScript regex alternative matching exactly the given names."""
    return "|".join(re.sub(r"([\\^$.|?*+()\[\]{}])", r"\\\1", n)
                    for n in sorted(names))


def thresholds_geometric(cap, steps_per_doubling):
    """0, 1, 2, ... then about steps_per_doubling thresholds per doubling,
    up to cap."""
    result = set(range(0, 4))
    value = 4.0
    ratio = 2 ** (1.0 / steps_per_doubling)
    while value <= cap:
        result.add(int(round(value)))
        value *= ratio
    result.add(cap)
    return sorted(result)


def thresholds_between(lower, upper, count):
    """About count thresholds that split [lower, upper) evenly; all of
    them if there are at most count."""
    if upper - lower <= count:
        return list(range(lower, upper))
    step = (upper - lower) / float(count)
    return sorted({lower + int(i * step) for i in range(count)})


def bracket(results, counter_symbol, previous):
    """Narrow the bracket [lower, upper] of a counter's maximum from cbmc's
    property results. Each bound t is asserted after every update of the
    counter: if any of these assertions fails, max >= t + 1; if all hold,
    max <= t. upper None means unbounded."""
    lower, upper = previous
    pattern = re.compile(r"cost counter %s does not exceed (\d+)$"
                         % re.escape(counter_symbol))
    statuses = {}
    for description, status in results:
        match = pattern.search(description)
        if match:
            statuses.setdefault(int(match.group(1)), set()).add(status)
    for bound, seen in statuses.items():
        if "FAILURE" in seen:
            lower = max(lower, bound + 1)
        elif seen == {"SUCCESS"}:
            upper = bound if upper is None else min(upper, bound)
    return [lower, upper]


def cbmc_properties(output):
    """[(description, status)] of the cost bounds in cbmc's plain-text
    results (with --json-ui, cbmc prints a trace for every failed property,
    gigabytes for large programs)."""
    results = []
    for match in re.finditer(
            r"^\[[^\]]*cost-bound[^\]]*\] (?:line \d+ )?(.*): "
            r"(SUCCESS|FAILURE|UNKNOWN|ERROR)$", output, re.MULTILINE):
        results.append((match.group(1), match.group(2)))
    return results


def classify(points):
    """Growth class of [(n, value)]: exact polynomial if the values are
    exact and fit one, else from the slope of log(value) over log(n)
    between the two largest sizes."""
    if len(points) < 2:
        return None, None
    (n1, v1), (n2, v2) = points[-2], points[-1]
    if v1 <= 0 and v2 <= 0:
        return "O(1)", 0.0
    slope = math.log(max(v2, 1) / max(v1, 1)) / math.log(n2 / float(n1))
    if slope < 0.3:
        name = "O(1)"
    elif slope < 1.5:
        name = "O(n)"
    elif slope < 2.5:
        name = "O(n^2)"
    else:
        name = "O(n^3)"
    return name, round(slope, 3)


class Confirmer:
    def __init__(self, args):
        self.args = args
        self.tools = Tools(args)
        self.work = os.path.abspath(args.work_dir)
        os.makedirs(self.work, exist_ok=True)
        self.result = {"function": args.function, "entry": args.entry or
                       args.function, "sizes": [], "growth": {},
                       "failure": None}

    def path(self, name):
        return os.path.join(self.work, name)

    def prepare(self):
        """Copy the program (and the libraries to link) into the work
        directory and link them."""
        source = os.path.abspath(self.args.program)
        program = self.path("program" + os.path.splitext(source)[1])
        shutil.copyfile(source, program)
        if not self.args.link:
            return program
        inputs = [program]
        for library in self.args.link:
            target = self.path(os.path.basename(library))
            if not os.path.exists(target):
                shutil.copyfile(library, target)
            inputs.append(target)
        linked = self.path("linked.so")
        self.tools.checked([self.tools.goto_cc, "-shared", "-o", linked] +
                           inputs, self.args.tool_timeout, "link")
        return linked

    def library_options(self):
        """Options for the tools that read the program: where to find the
        shared libraries whose goto programs it records."""
        options = []
        for directory in self.args.shared_library_path:
            options += ["--shared-library-path", directory]
        return options

    def analyse_program(self, program):
        """Find the functions, loops and the set of functions that keep
        their bodies."""
        args = self.args
        tools = self.tools
        libraries = self.library_options()
        functions = parse_functions(tools.checked(
            [tools.goto_instrument, "--list-goto-functions", program] +
            libraries, args.tool_timeout, "list functions"))
        loops = parse_loops(tools.checked(
            [tools.goto_instrument, "--show-loops", program] + libraries,
            args.tool_timeout, "show loops"))
        function = resolve_function(args.function, functions, loops,
                                    args.source_file,
                                    args.loop_line or args.site_line or -1)
        if function is None:
            raise PipelineFailure("function not in binary", args.function)
        finding_loop = None
        if args.loop_line is not None:
            finding_loop = loop_at(loops, function, args.source_file,
                                   args.loop_line)
        if finding_loop is None and args.loop_line is not None:
            finding_loop = loop_ending_after(
                loops, function, args.source_file, args.loop_line,
                args.site_line)
            self.result["loop_matched_by_end"] = finding_loop is not None
        if finding_loop is None and args.loop_line is not None:
            raise PipelineFailure("loop not found", "%s:%d in %s" % (
                args.source_file, args.loop_line, function))
        site_loop = None
        if args.site_line is not None:
            site_loop = loop_at(loops, function, args.source_file,
                                args.site_line)
        graph = parse_call_graph(tools.checked(
            [tools.goto_instrument, "--call-graph", program] + libraries,
            args.tool_timeout, "call graph"))
        entry = function
        if args.entry and args.entry != args.function:
            entry = resolve_function(args.entry, functions, loops, None, -1)
            if entry is None:
                raise PipelineFailure("entry not in binary", args.entry)
        keep = functions_on_paths(graph, entry, function)
        if not keep:
            # e.g. called through a function pointer: measure the
            # finding's function itself
            self.result["entry_fallback"] = "%s does not reach %s through " \
                "direct calls" % (entry, function)
            entry = function
            keep = {function}
        keep |= reachable(graph, function, args.function_depth)
        callees = set(args.callee)
        callee_functions = set()
        for callee in callees:
            for identifier, body in functions.items():
                if body and matches_base_name(identifier, callee):
                    callee_functions |= reachable(graph, identifier,
                                                  args.callee_depth)
        keep |= callee_functions
        # A function that calls itself directly is dropped, unless it is
        # the entry, the finding's function or a named callee: glibc's
        # fortified wrappers (read, fgets, ... in bits/*.h, with
        # -D_FORTIFY_SOURCE) call the external function through an alias
        # that goto-cc resolves to the wrapper itself, an infinite
        # recursion that leaves no feasible path once the unwinding bound
        # cuts it. Dropped functions get CBMC's library model or a
        # generated body.
        pinned = {entry, function} | {
            f for f in functions if any(matches_base_name(f, c)
                                        for c in callees)}
        recursive = {f for f in keep - pinned if f in graph.get(f, ())}
        self.result["dropped_recursive"] = sorted(recursive)
        keep = {f for f in keep - recursive if functions.get(f)}
        # the functions that get generated bodies: those that kept
        # functions call directly (other functions are not reachable, or
        # only through function pointers, and stay without a body)
        self.stub_targets = sorted(
            {callee for f in keep for callee in graph.get(f, ())} - keep)
        # the loops of the callees that do the repeated work (e.g. the walk
        # to the end of a list), at most four
        self.callee_loops = [loop for loop, f, _, _ in loops
                             if f in callee_functions & keep and
                             f != function][:4]
        symbol_list = tools.checked(
            [tools.goto_instrument, "--list-symbols", program] + libraries,
            args.tool_timeout, "list symbols")
        self.array_parameters = pointer_parameters(symbol_list, entry)
        # goto-instrument --generate-function-body declares a return value
        # of type `constructor` for these, which the solver cannot encode
        self.no_stub = sorted(set(re.findall(
            r"^(\S+) __attribute__\(\((?:con|de)structor\)\)",
            symbol_list, re.MULTILINE)))
        self.result.update({
            "function_id": function, "entry_id": entry,
            "finding_loop": finding_loop, "site_loop": site_loop,
            "kept_functions": sorted(keep),
            "array_parameters": self.array_parameters,
            "removed_bodies": sum(1 for f, body in functions.items()
                                  if body and f not in keep and
                                  not f.startswith("__CPROVER")),
            "callees_with_body": sorted(
                c for c in callees if any(
                    body and matches_base_name(f, c)
                    for f, body in functions.items()))})
        self.result["callee_loops"] = self.callee_loops
        return entry, function, finding_loop, site_loop, keep

    def counters(self, finding_loop, site_loop):
        """The counters to maximise: (name for --cost-assert, symbol)."""
        result = [("steps", "__CPROVER_cost_steps")]
        for loop in [finding_loop, site_loop] + self.callee_loops:
            if loop is None:
                continue
            name = "loop:" + loop
            symbol = "__CPROVER_cost_loop_" + re.sub(r"\.(\d+)$", r"_\1",
                                                     loop)
            if (name, symbol) not in result:
                result.append((name, symbol))
        return result

    def build_query(self, reduced, entry, counters, thresholds, size, tag):
        """Instrument the reduced program with the cost bounds, add
        generated bodies and the harness; return the harness binary."""
        args = self.args
        tools = self.tools
        instrumented = self.path("instrumented-%s.gb" % tag)
        command = [tools.goto_instrument, "--cost-instrument",
                   "--cost-loop-counters"]
        for name, symbol in counters:
            for bound in thresholds[symbol]:
                command += ["--cost-assert", "%s:%d" % (name, bound)]
        tools.checked(command + [reduced, instrumented] + NO_LIBRARIES,
                      args.tool_timeout, "instrument")
        stubbed = self.path("stubbed-%s.gb" % tag)
        targets = [f for f in self.stub_targets
                   if not f.startswith(NO_STUB_PREFIXES) and
                   f not in self.no_stub]
        code = 0
        if targets:
            code, out, err, _ = tools.run(
                [tools.goto_instrument, "--generate-function-body",
                 "^(?:%s)$" % ecma_alternatives(targets),
                 "--generate-function-body-options", "nondet-return",
                 "--min-null-tree-depth", "1", "--max-nondet-tree-depth",
                 str(args.stub_tree_depth), instrumented, stubbed] +
                NO_LIBRARIES,
                args.tool_timeout, "generate bodies")
        else:
            stubbed = instrumented
        if code != 0:
            # e.g. a function returning a pointer to an incomplete type:
            # keep the functions without bodies (cbmc returns
            # unconstrained values, pointers to invalid objects)
            self.result["generated_bodies"] = "failed: " + \
                error_summary(out, err)
            stubbed = instrumented
        harness = self.path("harness-%s.gb" % tag)
        command = [tools.goto_harness, stubbed, harness,
                   "--harness-function-name", HARNESS, "--harness-type",
                   "call-function", "--function", entry,
                   "--nondet-reachable-globals", "--min-null-tree-depth",
                   "1", "--max-nondet-tree-depth",
                   str(size if args.tree_depth == "n" else args.tree_depth),
                   "--min-array-size", "1", "--max-array-size", str(size)]
        command += NO_LIBRARIES
        for parameter in self.array_parameters:
            command += ["--treat-pointer-as-array", parameter]
        tools.checked(command, args.tool_timeout, "harness")
        return harness

    def run_query(self, harness, size):
        args = self.args
        command = [self.tools.cbmc, harness, "--function", HARNESS,
                   "--unwind", str(size), "--no-unwinding-assertions",
                   "--no-standard-checks", "--no-assertions",
                   "--object-bits", str(args.object_bits)] + NO_LIBRARIES
        command += args.cbmc_option
        code, out, err, seconds = self.tools.run(command, args.timeout,
                                                 "cbmc")
        if code not in (0, 10):
            if "too many addressed objects" in out + err:
                raise PipelineFailure("cbmc too many objects",
                                      error_summary(out, err))
            raise PipelineFailure("cbmc failed", error_summary(out, err))
        results = cbmc_properties(out)
        if not results:
            raise PipelineFailure("cbmc no cost results",
                                  error_summary(out, err))
        return results, seconds

    def analyse_size(self, reduced, entry, counters, size):
        cap = max(64, self.args.cap_factor * size ** 3)
        brackets = {symbol: [0, None] for _, symbol in counters}
        record = {"n": size, "runs": []}
        thresholds = {symbol: thresholds_geometric(cap, 4)
                      for _, symbol in counters}
        for round_number in range(2):
            harness = self.build_query(reduced, entry, counters, thresholds,
                                       size, "%d-%d" % (size, round_number))
            results, seconds = self.run_query(harness, size)
            record["runs"].append(round(seconds, 2))
            for _, symbol in counters:
                brackets[symbol] = bracket(results, symbol, brackets[symbol])
            thresholds = {}
            for _, symbol in counters:
                lower, upper = brackets[symbol]
                if upper is not None and lower < upper:
                    thresholds[symbol] = thresholds_between(lower, upper, 48)
            if not thresholds:
                break
            counters = [(n, s) for n, s in counters if s in thresholds]
        record["max"] = brackets
        return record

    def estimate(self, interval):
        lower, upper = interval
        if upper is None:
            return None
        if lower == upper:
            return lower
        return math.sqrt(max(lower, 1) * upper)

    def classify_all(self, counters):
        for _, symbol in counters:
            points = []
            exact = []
            for record in self.result["sizes"]:
                interval = record["max"].get(symbol)
                if interval is None:
                    continue
                value = self.estimate(interval)
                if value is None:
                    break
                points.append((record["n"], value))
                if interval[0] == interval[1]:
                    exact.append((record["n"], interval[0]))
            name, slope = classify(points)
            entry = {"class": name, "slope": slope,
                     "values": [[n, v] for n, v in points]}
            if len(exact) == len(points) and len(points) >= 3:
                polynomial = polynomial_degree(exact)
                if polynomial is not None:
                    entry["polynomial"] = polynomial[0]
                    entry["class"] = ["O(1)", "O(n)", "O(n^2)",
                                      "O(n^3)"][polynomial[0]]
                else:
                    fitted = fit_growth(exact)
                    entry["fit"] = fitted[0] if fitted else None
            self.result["growth"][symbol] = entry

    def add_entry_point(self, reduced, entry):
        """Give the reduced program an entry point that calls the entry
        function (goto-cc --function), so that goto-instrument
        --cost-instrument links CBMC's C library models (realloc, malloc,
        strlen, ...) into it before the remaining functions without a body
        get generated bodies: goto-instrument links only the functions
        reachable from the entry point, and without one it links none, so
        that realloc, for example, got a generated body that returns a
        1-byte object and its copying cost was never counted. Return the
        new program, or the reduced one if goto-cc fails or exceeds the
        tool limits (then the library functions get generated bodies, as
        without --library-models)."""
        with_entry = self.path("reduced-entry.gb")
        try:
            code, out, err, _ = self.tools.run(
                [self.tools.goto_cc, "--function", entry, reduced, "-o",
                 with_entry], self.args.tool_timeout, "entry point")
        except PipelineFailure as failure:
            self.result["library_models"] = "not linked: " + \
                failure.reason
            return reduced
        if code != 0:
            self.result["library_models"] = "not linked: " + \
                error_summary(out, err)
            return reduced
        self.result["library_models"] = "linked"
        return with_entry

    def main(self):
        start = time.monotonic()
        counters = []
        try:
            program = self.prepare()
            entry, function, finding_loop, site_loop, keep = \
                self.analyse_program(program)
            reduced = self.path("reduced.gb")
            keep_names = ecma_alternatives(keep)
            self.tools.checked(
                [self.tools.goto_instrument, "--remove-function-body-regex",
                 "^(?!(?:%s)$)(?!__CPROVER).*" % keep_names, program,
                 reduced] + self.library_options(), self.args.tool_timeout,
                "remove bodies")
            if self.args.library_models:
                reduced = self.add_entry_point(reduced, entry)
            counters = self.counters(finding_loop, site_loop)
            self.result["counters"] = [s for _, s in counters]
            for size in self.args.sizes:
                if time.monotonic() - start > self.args.total_timeout:
                    self.result["stopped"] = "total time limit before n=%d" \
                        % size
                    break
                try:
                    self.result["sizes"].append(
                        self.analyse_size(reduced, entry, counters, size))
                except PipelineFailure as failure:
                    self.result["stopped"] = "%s at n=%d" % (failure.reason,
                                                             size)
                    if not self.result["sizes"]:
                        raise
                    break
            self.classify_all(counters)
        except PipelineFailure as failure:
            self.result["failure"] = failure.reason
            self.result["failure_detail"] = failure.detail
        self.result["seconds"] = round(time.monotonic() - start, 1)
        self.result["steps"] = self.tools.log
        return self.result


def parse_sizes(text):
    return [int(x) for x in text.split(",") if x]


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    parser.add_argument("program", help="goto binary (object, library or "
                        "executable)")
    parser.add_argument("--function", required=True,
                        help="the finding's function (source name)")
    parser.add_argument("--loop-line", type=int,
                        help="line of the finding's loop (without it, only "
                        "the steps counter and the site's loop are "
                        "measured)")
    parser.add_argument("--site-line", type=int,
                        help="line of the finding's site")
    parser.add_argument("--source-file", help="source file of the loop "
                        "(compared by base name)")
    parser.add_argument("--callee", action="append", default=[],
                        help="function doing the repeated work (keeps its "
                        "body); may be repeated")
    parser.add_argument("--callee-depth", type=int, default=1,
                        help="also keep the functions that callees call, "
                        "to this depth (default 1)")
    parser.add_argument("--function-depth", type=int, default=1,
                        help="also keep the functions that the finding's "
                        "function calls, to this depth (default 1)")
    parser.add_argument("--entry", help="entry function (default: the "
                        "finding's function)")
    parser.add_argument("--link", action="append", default=[],
                        help="goto binary of a shared library to link "
                        "(for callees defined there)")
    parser.add_argument("--sizes", type=parse_sizes,
                        default=[2, 3, 4, 6, 8],
                        help="comma-separated sizes (default 2,3,4,6,8)")
    parser.add_argument("--tree-depth", default="3",
                        type=lambda v: v if v == "n" else int(v),
                        help="depth of the non-deterministic pointer trees "
                        "of the harness (default 3; n: the size)")
    parser.add_argument("--library-models", action="store_true",
                        help="link CBMC's C library models (realloc, "
                        "malloc, strlen, ...) instead of generating bodies "
                        "for C library functions")
    parser.add_argument("--stub-tree-depth", type=int, default=2,
                        help="depth of the pointer trees that generated "
                        "bodies return (default 2)")
    parser.add_argument("--shared-library-path", action="append",
                        default=[], help="directory to search first for "
                        "the shared libraries that the program records "
                        "(passed to goto-instrument; may be repeated)")
    parser.add_argument("--cap-factor", type=int, default=4,
                        help="largest threshold is this times n^3")
    parser.add_argument("--timeout", type=int, default=300,
                        help="seconds per cbmc run (default 300)")
    parser.add_argument("--tool-timeout", type=int, default=300,
                        help="seconds per other tool run (default 300)")
    parser.add_argument("--total-timeout", type=int, default=1800,
                        help="no new size after this many seconds")
    parser.add_argument("--memory-limit", type=int, default=16384,
                        help="MiB of address space per tool run")
    parser.add_argument("--bin-dir", help="directory of the CBMC tools")
    for tool in ["goto-cc", "goto-instrument", "goto-harness", "cbmc"]:
        parser.add_argument("--" + tool, help="path of " + tool)
    parser.add_argument("--object-bits", type=int, default=16,
                        help="cbmc --object-bits (default 16)")
    parser.add_argument("--cbmc-option", action="append", default=[],
                        help="extra cbmc option")
    parser.add_argument("--work-dir", required=True)
    parser.add_argument("--output", help="write the JSON result here")
    parser.add_argument("--summary", action="store_true",
                        help="print a text summary instead of the JSON "
                        "result (the JSON still goes to --output)")
    args = parser.parse_args()
    result = Confirmer(args).main()
    text = json.dumps(result, indent=1)
    if args.output:
        with open(args.output, "w") as f:
            f.write(text + "\n")
    if args.summary:
        print_summary(result)
    elif not args.output:
        print(text)
    return 0


def print_summary(result):
    """One line for the failure and one per counter."""
    print("failure: %s%s" % (result["failure"] or "none",
                             " (%s)" % result["failure_detail"]
                             if result.get("failure_detail") else ""))
    for symbol, growth in sorted(result["growth"].items()):
        values = ", ".join("%d: %g" % (n, v) for n, v in growth["values"])
        print("growth %s: %s (%s)" % (symbol, growth["class"], values))


if __name__ == "__main__":
    sys.exit(main())
