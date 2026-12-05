/*******************************************************************\

Module:

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/


#ifndef CPROVER_ANSI_C_ANSI_C_INTERNAL_ADDITIONS_H
#define CPROVER_ANSI_C_ANSI_C_INTERNAL_ADDITIONS_H

#include <string>

void ansi_c_internal_additions(std::string &code, bool support_float16_type);
void ansi_c_architecture_strings(std::string &code);

/// Append to \p code the declarations of the SVE types that GCC's and Clang's
/// AArch64 back ends provide (`__SVInt8_t`, ..., `__SVBool_t`), which
/// \ref ansi_c_internal_additions declares on arm64. CBMC has no sizeless
/// types: these are structs that can hold a vector of the largest length.
void gcc_aarch64_sve_builtin_types(std::string &code);

/// Append to \p code the declarations that GCC (10 and later) creates when
/// its arm_sve.h has `#pragma GCC aarch64 "arm_sve.h"`, apart from the
/// intrinsics: the SVE vector and predicate types (such as `svint8_t` and
/// `svbool_t`), their tuple types (such as `svint8x2_t`), and the enumeration
/// types `enum svpattern` and `enum svprfop`. These use the SVE types of
/// \ref ansi_c_internal_additions.
void gcc_aarch64_sve_types(std::string &code);

/// Append to \p code the SVE tuple types that Clang (11 and later) provides on
/// AArch64 as built-in types (`__clang_svint8x2_t`, ..., `__clang_svboolx4_t`),
/// and to which its arm_sve.h gives the names of the ACLE (`svint8x2_t`, ...).
/// They are the structs of the tuple types of \ref gcc_aarch64_sve_types.
/// \param [out] code: the declarations are appended to this
void clang_aarch64_sve_tuple_types(std::string &code);

extern const char clang_builtin_headers[];
extern const char clang_builtin_headers_neon[];
extern const char cprover_builtin_headers[];
extern const char gcc_builtin_headers_types[];
extern const char gcc_builtin_headers_generic[];
extern const char gcc_builtin_headers_math[];
extern const char gcc_builtin_headers_mem_string[];
extern const char gcc_builtin_headers_omp[];
extern const char gcc_builtin_headers_tm[];
extern const char gcc_builtin_headers_ubsan[];
extern const char gcc_builtin_headers_ia32[];
extern const char gcc_builtin_headers_aarch64[];
extern const char gcc_builtin_headers_aarch64_neon[];
extern const char gcc_builtin_headers_aarch64_sve[];
extern const char gcc_builtin_headers_aarch64_types[];
extern const char gcc_builtin_headers_alpha[];
extern const char gcc_builtin_headers_arm[];
extern const char gcc_builtin_headers_mips[];
extern const char gcc_builtin_headers_power[];
extern const char arm_builtin_headers[];
extern const char cw_builtin_headers[];
extern const char windows_builtin_headers[];

#endif // CPROVER_ANSI_C_ANSI_C_INTERNAL_ADDITIONS_H
