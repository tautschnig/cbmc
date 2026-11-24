#!/usr/bin/env python3
"""Generate gcc_builtin_headers_aarch64_sve.h: the prototypes of the SVE and
SME intrinsics, which GCC 10 and later declare when processing
`#pragma GCC aarch64 "arm_sve.h"` (also "arm_sme.h" and
"arm_neon_sve_bridge.h", GCC 14 and later), rather than defining them in the
header. (gcc_aarch64_builtins.py generates the headers of GCC's other AArch64
built-ins and NEON intrinsics.)

GCC creates these functions in its back end (aarch64-sve-builtins.cc), so
there is no list to translate. Instead, this script asks a GCC for their
types: it takes the address of each candidate and reads the function type
from GCC's diagnostic. Candidate names are those that Clang's headers
declare:
  d=$(clang -print-resource-dir)/include
  cat $d/arm_sve.h $d/arm_sme.h $d/arm_neon_sve_bridge.h \\
    | grep -oE '\\b(sv|__arm_)[a-z0-9_]+ *\\(' | tr -d ' (' | sort -u \\
    > sve-candidates.txt
and these names with one type suffix replaced by another, as GCC may support
types that Clang's implementation does not.

Usage, on an AArch64 host (or container) for each GCC version to support:
  gcc_aarch64_sve_builtins.py --gcc gcc-16 \\
    --candidates sve-candidates.txt > sve-gcc-16.txt
then, from older to newer versions (a later prototype replaces an earlier one):
  gcc_aarch64_sve_builtins.py --merge sve-gcc-12.txt ... sve-gcc-16.txt \\
    > gcc_builtin_headers_aarch64_sve.h
The merge leaves out the functions that builtin_factory finds in another
header before this one (see SEARCHED_BEFORE). The overloaded intrinsics (such
as svadd_x), which GCC resolves by the types of the arguments, cannot be
declared in C and are left out.
"""

import argparse
import os
import re
import subprocess
import sys
import tempfile

# The headers with the SVE and SME intrinsics, and the architecture versions
# and ISA extensions to try for them (the first version and all extensions
# that a GCC accepts).
SVE_HEADERS = ['arm_sve.h', 'arm_sme.h', 'arm_neon_sve_bridge.h']
SVE_ARCHITECTURES = ['armv9.5-a', 'armv9.4-a', 'armv9.3-a', 'armv9.2-a',
                     'armv9.1-a', 'armv9-a', 'armv8.6-a']
SVE_EXTENSIONS = [
    'sve', 'sve2', 'sve-aes', 'sve2-aes', 'sve-bitperm', 'sve2-bitperm',
    'sve-sha3', 'sve2-sha3', 'sve-sm4', 'sve2-sm4', 'sve2p1', 'sve2p2',
    'sve2p3', 'sve-b16b16', 'sve-aes2', 'sve-f16f32mm', 'sve-bfscale',
    'sve-b16mm', 'f32mm', 'f64mm', 'i8mm', 'bf16', 'fp16', 'sme', 'sme2',
    'sme2p1', 'sme2p2', 'sme2p3', 'sme-i16i64', 'sme-f64f64', 'sme-f16f16',
    'sme-b16b16', 'sme-f8f16', 'sme-f8f32', 'sme-lutv2', 'sme-mop4',
    'sme-tmop', 'fp8', 'fp8fma', 'fp8dot4', 'fp8dot2', 'ssve-fp8fma',
    'ssve-fp8dot4', 'ssve-fp8dot2', 'ssve-aes', 'ssve-bitperm', 'ssve-fexpa',
    'lut', 'faminmax', 'f8f16mm', 'f8f32mm', 'f16f32mm', 'f16mm',
    'f16f32dot']

# The headers that builtin_factory searches before
# gcc_builtin_headers_aarch64_sve.h on arm64 in GCC mode, relative to the
# directory of this script.
SEARCHED_BEFORE = [
    '../cprover_builtin_headers.h', 'gcc_builtin_headers_generic.h',
    'gcc_builtin_headers_math.h', 'gcc_builtin_headers_mem_string.h',
    'gcc_builtin_headers_omp.h', 'gcc_builtin_headers_tm.h',
    'gcc_builtin_headers_ubsan.h', 'clang_builtin_headers.h',
    'clang_builtin_headers_neon.h', 'gcc_builtin_headers_aarch64.h']

# GCC's spelling of types -> types that CBMC parses in any configuration
# (__fp16 and __bf16 are keywords only for some compiler versions, bool only
# in C23). The prototypes keep GCC's spelling of the SVE types:
# builtin_factory parses them after the declarations that the scanner inserts
# at `#pragma GCC aarch64 "arm_sve.h"` (gcc_aarch64_sve_types).
TYPE_NAMES = [
    (r'\b__fp16\b', '__builtin_aarch64_simd_hf'),
    (r'\b__bf16\b', '__builtin_aarch64_simd_bf'),
    (r'\b__int128 unsigned\b', 'unsigned __int128'),
    (r'\bbool\b', '_Bool'),
]

# The type suffixes of SVE intrinsics (element types of vectors, predicates and
# predicate-as-counters) that may stand for one another.
SVE_TYPE_SUFFIXES = [
    ['s8', 's16', 's32', 's64', 'u8', 'u16', 'u32', 'u64', 'f16', 'f32', 'f64',
     'bf16', 'mf8'],
    ['b8', 'b16', 'b32', 'b64'],
    ['c8', 'c16', 'c32', 'c64']]


def expand_type_suffixes(names):
    """names, and the names with one type suffix (see SVE_TYPE_SUFFIXES)
    replaced by another one of its kind."""
    result = set(names)
    for name in names:
        parts = name.split('_')
        for i, part in enumerate(parts):
            for kind in SVE_TYPE_SUFFIXES:
                if i > 0 and part in kind:
                    for other in kind:
                        result.add('_'.join(parts[:i] + [other] +
                                            parts[i + 1:]))
    return result


def probe_sve(gcc, candidates):
    env = dict(os.environ, LC_ALL='C')

    def accepted(march):
        return subprocess.run(
            [gcc, '-march=' + march, '-E', '-x', 'c', '-'], input='',
            capture_output=True, env=env).returncode == 0

    march = next(a for a in SVE_ARCHITECTURES if accepted(a))
    for extension in SVE_EXTENSIONS:
        if accepted('%s+%s' % (march, extension)):
            march += '+' + extension
    incdir = subprocess.run(
        [gcc, '-print-file-name=include'], capture_output=True, text=True,
        check=True, env=env).stdout.strip()
    headers = [h for h in SVE_HEADERS
               if os.path.exists(os.path.join(incdir, h))]
    if not headers:
        return
    prelude = ''.join('#include <%s>\n' % h for h in headers)
    # SME intrinsics can only be called in streaming mode, with ZA state
    if 'arm_sme.h' in headers:
        attributes = '__arm_streaming __arm_inout("za")'
    else:
        attributes = ''

    def diagnostics(probes):
        """Compile a function __probe_<i> for each entry of probes and return
        (i, message) for each error in it."""
        body = ''.join(
            'void __probe_%d(void) %s { %s; }\n' % (i, attributes, p)
            for i, p in enumerate(probes))
        with tempfile.NamedTemporaryFile(
                'w', suffix='.c', delete=False) as f:
            f.write(prelude + body)
            fn = f.name
        r = subprocess.run(
            [gcc, '-march=' + march, '-fsyntax-only', '-fmax-errors=0',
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
            m = re.search(r': error: (.*)', line)
            if m and current is not None:
                result.append((current, m.group(1)))
        return result

    # the functions that the headers declare themselves (such as
    # __arm_sc_memcpy) need no prototype
    preprocessed = subprocess.run(
        [gcc, '-march=' + march, '-E', '-x', 'c', '-'], input=prelude,
        capture_output=True, text=True, check=True, env=env).stdout
    in_headers = set(re.findall(r'\b(\w+)\s*\(', preprocessed))

    # the type of a pointer to the intrinsic, for the candidates and the
    # names with one type suffix replaced by another one, as GCC may support
    # types that the candidates' implementation does not
    names = sorted(expand_type_suffixes(candidates) - in_headers)
    types = {}
    for i, msg in diagnostics(
            ['char (*__r)[1] = &%s' % n for n in names]):
        m = re.match(r"initialization of 'char \(\*\)\[1\]' from "
                     r"incompatible pointer type '(.*)'", msg)
        if m:
            types[names[i]] = ' '.join(m.group(1).split())

    # GCC declares overloaded intrinsics as void (void); calling one without
    # arguments gives "too few arguments"
    void_void = sorted(n for n, t in types.items() if t == 'void (*)(void)')
    for i, msg in diagnostics(['%s()' % n for n in void_void]):
        if msg.startswith('too few arguments'):
            del types[void_void[i]]

    for n in sorted(types):
        t = re.sub(r'__attribute__\(\(\w+\)\)\s*', '', types[n])
        m = re.match(r'(.*?)\s*\(\*\)\((.*)\)$', t)
        if not m:
            print('// unresolved: %s' % n)
            continue
        params = [p.strip() for p in m.group(2).split(',')]
        print('%s %s(%s);' % (m.group(1), n, ', '.join(params)))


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
                    prototypes[m.group(1)] = prototype
    elsewhere = declared_elsewhere(prototypes)
    if elsewhere:
        sys.stderr.write('declared in another header: %s\n' %
                         ' '.join(sorted(elsewhere)))
    print('// clang-format off')
    print('// Generated by gcc_aarch64_sve_builtins.py from %s' %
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
        probe_sve(args.gcc, candidates)
    else:
        merge(args.merge)


if __name__ == '__main__':
    main()
