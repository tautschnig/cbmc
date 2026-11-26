#!/usr/bin/env python3
"""Generate gcc_builtin_headers_aarch64_gcc.h: prototypes of the
__builtin_aarch64_* functions that GCC's AArch64 intrinsics headers
(arm_neon.h, arm_acle.h, arm_fp16.h, arm_bf16.h) use, and of the intrinsics
that GCC 13 and later declare when these headers have
`#pragma GCC aarch64 "arm_neon.h"` (or "arm_acle.h") instead of defining them
in the header, as for most intrinsics. (gcc_builtin_headers_aarch64.h has
Clang's AArch64 built-ins, see clang_builtins.py.)

GCC creates these functions in its back end (aarch64-builtins.cc) from mode
iterators, so there is no list to translate. Instead, this script asks a GCC
for their types: it compiles calls with the wrong number and types of
arguments and reads the diagnostics. The candidate names of intrinsics are
those of another implementation of these headers, such as Clang's:
  d=$(clang -print-resource-dir)/include
  { grep -oE '\\bv[a-z0-9_]+ *\\(' $d/arm_neon.h;
    grep -oE '\\b__[a-z][a-z0-9_]+ *\\(' $d/arm_acle.h; } \\
    | tr -d ' (' | sort -u > candidates.txt

Usage, on an AArch64 host (or container) for each GCC version to support:
  get-gcc-aarch64-builtins.py --gcc gcc-16 --candidates candidates.txt \\
    > gcc-16.txt
then, from older to newer versions (a later prototype replaces an earlier one):
  get-gcc-aarch64-builtins.py --merge gcc-12.txt ... gcc-16.txt \\
    > gcc_builtin_headers_aarch64_gcc.h
The merge leaves out the functions that builtin_factory finds in another
header before this one (see SEARCHED_BEFORE).
"""

import argparse
import os
import re
import subprocess
import sys
import tempfile

HEADERS = ['arm_neon.h', 'arm_acle.h', 'arm_fp16.h', 'arm_bf16.h']

# Some intrinsics are only available with these ISA extensions.
EXTENSIONS = ['fp16', 'fp16fml', 'bf16', 'dotprod', 'i8mm', 'rdma', 'crc',
              'crypto', 'sha3', 'sm4', 'rng', 'memtag', 'ls64', 'd128',
              'tme', 'gcs', 'faminmax', 'lut', 'fp8', 'fp8dot2', 'fp8dot4',
              'fp8fma']

# The headers that builtin_factory searches before
# gcc_builtin_headers_aarch64_gcc.h on arm64 in GCC mode, relative to the
# directory of this script.
SEARCHED_BEFORE = [
    '../cprover_builtin_headers.h', 'gcc_builtin_headers_generic.h',
    'gcc_builtin_headers_math.h', 'gcc_builtin_headers_mem_string.h',
    'gcc_builtin_headers_omp.h', 'gcc_builtin_headers_tm.h',
    'gcc_builtin_headers_ubsan.h', 'clang_builtin_headers.h',
    'gcc_builtin_headers_aarch64.h']

# Built-ins that take arguments of any type, which a prototype cannot express.
POLYMORPHIC = {'__builtin_aarch64_stshh'}

# GCC's spelling of types -> types that CBMC parses in any configuration
# (__fp16 and __bf16 are keywords only for some compiler versions).
TYPE_NAMES = [
    (r'\b__fp16\b', '__builtin_aarch64_simd_hf'),
    (r'\b__bf16\b', '__builtin_aarch64_simd_bf'),
    (r'\b__int128 unsigned\b', 'unsigned __int128'),
]


def probe(gcc, candidates):
    env = dict(os.environ, LC_ALL='C')
    march = '-march=armv8.6-a'
    for extension in EXTENSIONS:
        if subprocess.run(
                [gcc, '%s+%s' % (march, extension), '-E', '-x', 'c', '-'],
                input='', capture_output=True, env=env).returncode == 0:
            march += '+' + extension
    incdir = subprocess.run(
        [gcc, '-print-file-name=include'], capture_output=True, text=True,
        check=True, env=env).stdout.strip()
    headers = [h for h in HEADERS if os.path.exists(os.path.join(incdir, h))]
    names = set()
    for h in headers:
        with open(os.path.join(incdir, h)) as f:
            names |= set(
                re.findall(r'\b(__builtin_aarch64_[A-Za-z0-9_]+)\s*\(',
                           f.read()))
    prelude = ''.join('#include <%s>\n' % h for h in headers)

    def diagnostics(probes):
        """Compile a function __probe_<i> for each entry of probes and return
        (i, message) for each error and note in it."""
        body = 'struct __probe_arg { int x; };\n' + ''.join(
            'void __probe_%d(struct __probe_arg __a) { %s; }\n' % (i, p)
            for i, p in enumerate(probes))
        with tempfile.NamedTemporaryFile(
                'w', suffix='.c', delete=False) as f:
            f.write(prelude + body)
            fn = f.name
        r = subprocess.run(
            [gcc, march, '-fsyntax-only', '-fmax-errors=0',
             '-Werror=incompatible-pointer-types',
             '-fno-diagnostics-show-caret', fn],
            capture_output=True, text=True, env=env)
        os.unlink(fn)
        result = []
        current = None
        for line in r.stderr.splitlines():
            m = re.search(r"In function '__probe_(\d+)'", line)
            if m:
                current = int(m.group(1))
                continue
            m = re.search(r': (error|note): (.*)', line)
            if m and current is not None:
                result.append((current, m.group(2)))
        return result

    # intrinsics that GCC knows, but that the preprocessed headers do not
    # define as functions or macros
    preprocessed = subprocess.run(
        [gcc, march, '-E', '-dD', '-x', 'c', '-'], input=prelude,
        capture_output=True, text=True, check=True, env=env).stdout
    in_headers = set(re.findall(
        r'\b(\w+)\s*\((?:[^()]|\([^()]*\))*\)\s*\{', preprocessed))
    in_headers |= set(re.findall(r'#define\s+(\w+)', preprocessed))
    candidates = sorted(set(candidates) - in_headers)
    unknown = set()
    for i, msg in diagnostics(['(void)%s' % n for n in candidates]):
        # undeclared, or a keyword such as __attribute__
        if 'undeclared' in msg or msg.startswith('expected'):
            unknown.add(candidates[i])
    names |= set(candidates) - unknown
    names = sorted(names - POLYMORPHIC)

    # arity: the number of arguments that gives neither "too few" nor
    # "too many" (older GCC versions do not print the expected number)
    arity = {}
    for k in range(9):
        wrong = set()
        for i, msg in diagnostics(
                ['%s(%s)' % (n, ', '.join(['__a'] * k)) for n in names]):
            if re.match(r'too (few|many) arguments to', msg):
                wrong.add(names[i])
        for n in names:
            if n not in wrong and n not in arity:
                arity[n] = k

    # parameter types: pass a struct for each argument
    params = {n: [None] * arity.get(n, 0) for n in names}
    current = None
    for i, msg in diagnostics(
            ['%s(%s)' % (n, ', '.join(['__a'] * len(params[n])))
             for n in names]):
        m = re.match(r"incompatible type for argument (\d+) of '([^']+)'",
                     msg)
        if m:
            current = (m.group(2), int(m.group(1)) - 1)
            continue
        m = re.match(r"expected '(.*)' but argument is of type", msg)
        if m and current and current[0] in params:
            params[current[0]][current[1]] = m.group(1)
        current = None

    # return type: the type of a call with arguments of the right types;
    # register names (const char *) must be string literals, and lane numbers
    # (int) integer constants
    def call(n):
        args = ', '.join(
            '"s3_0_c0_c0_0"' if t == 'const char *' else
            '0' if t == 'int' else
            '*(%s *)0' % (t if t else 'int') for t in params[n])
        return '%s(%s)' % (n, args)

    ret = {n: None for n in names}
    for i, msg in diagnostics(
            ['char (*__r)[1] = (__typeof__(%s) *)0' % call(n)
             for n in names]):
        m = re.match(r"initialization of 'char \(\*\)\[1\]' from "
                     r"incompatible pointer type '(.*)\*'", msg)
        if m:
            ret[names[i]] = m.group(1).rstrip()
    for i, msg in diagnostics(['int __r = %s' % call(n) for n in names]):
        if msg.startswith('void value not ignored'):
            ret[names[i]] = 'void'

    for n in names:
        if None in params[n] or ret[n] is None:
            print('// unresolved: %s' % n)
            continue
        print('%s %s(%s);' % (ret[n], n, ', '.join(params[n]) or 'void'))


def declared_elsewhere(names):
    """Return the names in names that builtin_factory finds in one of the
    SEARCHED_BEFORE headers, as it does: a line that is not a comment and
    contains " name(". """
    directory = os.path.dirname(os.path.abspath(__file__))
    lines = []
    for header in SEARCHED_BEFORE:
        with open(os.path.join(directory, header)) as f:
            lines += [line.strip() for line in f
                      if not line.strip().startswith('//')]
    text = '\n'.join(lines)
    return {n for n in names if ' %s(' % n in text}


def merge(files):
    prototypes = {}
    for fn in files:
        with open(fn) as f:
            for line in f:
                m = re.match(r'.* (\w+)\(.*\);$', line.strip())
                if m:
                    prototype = line.strip()
                    for pattern, replacement in TYPE_NAMES:
                        prototype = re.sub(pattern, replacement, prototype)
                    # CBMC parses just this line: declare the struct tags at
                    # file scope, not in the scope of the parameter list.
                    tags = sorted(set(re.findall(r'\bstruct \w+', prototype)))
                    prototypes[m.group(1)] = ''.join(
                        t + '; ' for t in tags) + prototype
    elsewhere = declared_elsewhere(prototypes)
    if elsewhere:
        sys.stderr.write('declared in another header: %s\n' %
                         ' '.join(sorted(elsewhere)))
    print('// clang-format off')
    print('// Generated by get-gcc-aarch64-builtins.py from %s' %
          ', '.join(os.path.basename(f) for f in files))
    for name in sorted(set(prototypes) - elsewhere):
        print(prototypes[name])
    print('// clang-format on')


def main():
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument('--gcc', help='GCC to ask for the prototypes')
    parser.add_argument('--candidates', metavar='FILE',
                        help='names of intrinsics, one per line')
    group.add_argument('--merge', nargs='+', metavar='FILE',
                       help='merge the output of --gcc runs')
    args = parser.parse_args()
    if args.gcc:
        candidates = []
        if args.candidates:
            with open(args.candidates) as f:
                candidates = [line.strip() for line in f if line.strip()]
        probe(args.gcc, candidates)
    else:
        merge(args.merge)


if __name__ == '__main__':
    main()
