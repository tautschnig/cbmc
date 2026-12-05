#!/usr/bin/env bash
# Build the stand-alone Flang parse+semantics helper. The Flang 20
# libraries from libflang-20-dev are linked statically; Ubuntu ships LLVM
# itself only as a shared library (llvm-config-20 --shared-mode prints
# "shared"), so the helper needs libLLVM-20.so at run time, but not the
# flang driver.
set -euo pipefail
cd "$(dirname "$0")"
CXX=${CXX:-g++}
LLVM_CONFIG=${LLVM_CONFIG:-llvm-config-20}
LIBDIR=$($LLVM_CONFIG --libdir)
INCDIR=$($LLVM_CONFIG --includedir)
$CXX $($LLVM_CONFIG --cxxflags) -I"$INCDIR" -DFLANG_LITTLE_ENDIAN=1 \
  -DINTRINSIC_MODULE_DIR="\"$INCDIR/flang\"" -O1 \
  -o flang_sema_helper flang_sema_helper.cpp \
  "$LIBDIR"/libFortranSemantics.a "$LIBDIR"/libFortranEvaluate.a \
  "$LIBDIR"/libFortranParser.a "$LIBDIR"/libFortranDecimal.a \
  "$LIBDIR"/libFortranCommon.a "$LIBDIR"/libFortranSupport.a \
  -L"$LIBDIR" -Wl,-rpath,"$LIBDIR" $($LLVM_CONFIG --libs) \
  $($LLVM_CONFIG --system-libs)
