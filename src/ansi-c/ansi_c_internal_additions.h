/*******************************************************************\

Module:

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/


#ifndef CPROVER_ANSI_C_ANSI_C_INTERNAL_ADDITIONS_H
#define CPROVER_ANSI_C_ANSI_C_INTERNAL_ADDITIONS_H

#include <string>

void ansi_c_internal_additions(std::string &code, bool support_float16_type);
void ansi_c_architecture_strings(std::string &code);

/// Append to \p code the declarations of the NEON vector tuple types (such as
/// `int8x8x2_t`) that GCC (12 and later) creates when its arm_neon.h has
/// `#pragma GCC aarch64 "arm_neon.h"`. These use the AArch64 vector types of
/// \ref ansi_c_internal_additions.
void gcc_aarch64_neon_tuple_types(std::string &code);

/// Append to \p code the declarations that GCC (10 and later) creates when
/// its arm_sve.h has `#pragma GCC aarch64 "arm_sve.h"`, apart from the
/// intrinsics: the SVE vector and predicate types (such as `svint8_t` and
/// `svbool_t`), their tuple types (such as `svint8x2_t`), and the enumeration
/// types `enum svpattern` and `enum svprfop`. These use the SVE types of
/// \ref ansi_c_internal_additions.
void gcc_aarch64_sve_types(std::string &code);

extern const char clang_builtin_headers[];
extern const char cprover_builtin_headers[];
extern const char gcc_builtin_headers_types[];
extern const char gcc_builtin_headers_generic[];
extern const char gcc_builtin_headers_math[];
extern const char gcc_builtin_headers_mem_string[];
extern const char gcc_builtin_headers_omp[];
extern const char gcc_builtin_headers_tm[];
extern const char gcc_builtin_headers_ubsan[];
extern const char gcc_builtin_headers_ia32[];
extern const char gcc_builtin_headers_alpha[];
extern const char gcc_builtin_headers_arm[];
extern const char gcc_builtin_headers_aarch64[];
extern const char gcc_builtin_headers_aarch64_gcc[];
extern const char gcc_builtin_headers_aarch64_sve[];
extern const char gcc_builtin_headers_aarch64_types[];
extern const char gcc_builtin_headers_mips[];
extern const char gcc_builtin_headers_power[];
extern const char arm_builtin_headers[];
extern const char cw_builtin_headers[];
extern const char windows_builtin_headers[];

#endif // CPROVER_ANSI_C_ANSI_C_INTERNAL_ADDITIONS_H
