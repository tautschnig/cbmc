#!/usr/bin/env bash
# Build the Flang plugin against the packaged LLVM/Flang 20 headers.
set -euo pipefail
cd "$(dirname "$0")"
CXX=${CXX:-g++}
$CXX $(llvm-config-20 --cxxflags) -I/usr/lib/llvm-20/include -DFLANG_LITTLE_ENDIAN=1 -fPIC -shared \
  -o typed_assignments.so typed_assignments.cpp
