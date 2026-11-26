/*******************************************************************\

Module:

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

#include "ansi_c_internal_additions.h"

#include <util/c_types.h>
#include <util/config.h>

#include <linking/static_lifetime_init.h>

#include "ansi_c_parser.h"

#include <sstream>
#include <utility>

const char gcc_builtin_headers_types[] =
#include "compiler_headers/gcc_builtin_headers_types.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)

const char gcc_builtin_headers_generic[] =
#include "compiler_headers/gcc_builtin_headers_generic.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)

const char gcc_builtin_headers_math[] =
#include "compiler_headers/gcc_builtin_headers_math.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)

const char gcc_builtin_headers_mem_string[] =
// NOLINTNEXTLINE(whitespace/line_length)
#include "compiler_headers/gcc_builtin_headers_mem_string.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)

const char gcc_builtin_headers_omp[] =
#include "compiler_headers/gcc_builtin_headers_omp.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)

const char gcc_builtin_headers_tm[] =
#include "compiler_headers/gcc_builtin_headers_tm.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)

const char gcc_builtin_headers_ubsan[] =
#include "compiler_headers/gcc_builtin_headers_ubsan.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)

const char gcc_builtin_headers_ia32[] =
#include "compiler_headers/gcc_builtin_headers_ia32.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)
const char gcc_builtin_headers_alpha[] =
#include "compiler_headers/gcc_builtin_headers_alpha.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)

const char gcc_builtin_headers_arm[] =
#include "compiler_headers/gcc_builtin_headers_arm.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)

const char gcc_builtin_headers_aarch64[] =
#include "compiler_headers/gcc_builtin_headers_aarch64.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)

const char gcc_builtin_headers_aarch64_gcc[] =
// NOLINTNEXTLINE(whitespace/line_length)
#include "compiler_headers/gcc_builtin_headers_aarch64_gcc.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)

const char gcc_builtin_headers_aarch64_sve[] =
// NOLINTNEXTLINE(whitespace/line_length)
#include "compiler_headers/gcc_builtin_headers_aarch64_sve.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)

const char gcc_builtin_headers_aarch64_types[] =
// NOLINTNEXTLINE(whitespace/line_length)
#include "compiler_headers/gcc_builtin_headers_aarch64_types.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)

const char gcc_builtin_headers_mips[] =
#include "compiler_headers/gcc_builtin_headers_mips.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)

const char gcc_builtin_headers_power[] =
#include "compiler_headers/gcc_builtin_headers_power.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)

const char arm_builtin_headers[] =
#include "compiler_headers/arm_builtin_headers.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)

const char cw_builtin_headers[] =
#include "compiler_headers/cw_builtin_headers.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)

const char clang_builtin_headers[] =
#include "compiler_headers/clang_builtin_headers.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)

const char cprover_builtin_headers[] =
#include "cprover_builtin_headers.inc" // IWYU pragma: keep
  ;                                    // NOLINT(whitespace/semicolon)

const char windows_builtin_headers[] =
#include "compiler_headers/windows_builtin_headers.inc" // IWYU pragma: keep
  ; // NOLINT(whitespace/semicolon)

static std::string architecture_string(const std::string &value, const char *s)
{
  return std::string("const char *" CPROVER_PREFIX "architecture_") +
         std::string(s) + "=\"" + value + "\";\n";
}

template <typename T>
static std::string architecture_string(T value, const char *s)
{
  std::ostringstream os;
  os << "const " << CPROVER_PREFIX "integer " << CPROVER_PREFIX "architecture_"
     << s << '=' << value << ";\n";
  return os.str();
}

/// Append to \p code the declarations of the SVE types that GCC's and Clang's
/// AArch64 back ends provide (`__SVInt8_t`, ..., `__SVBool_t`).
static void gcc_aarch64_sve_builtin_types(std::string &code)
{
  // These are sizeless types, whose size is the vector length of the
  // processor that runs the program (128 to 2048 bits, or an eighth of that
  // for predicates). CBMC has no such types: these are structs that can hold a
  // vector of the largest length, so that values can be copied, but neither
  // operators nor subscripts apply to them (GCC and Clang support some), and
  // the ACLE intrinsics, which builtin_factory declares, have no body.
  static const char *const vector_types[] = {
    "Int8",
    "Int16",
    "Int32",
    "Int64",
    "Uint8",
    "Uint16",
    "Uint32",
    "Uint64",
    "Float16",
    "Float32",
    "Float64",
    "Bfloat16",
    "Mfloat8"};
  for(const char *vector_type : vector_types)
  {
    code += "typedef struct " CPROVER_PREFIX "SV" + std::string{vector_type} +
            "_t { unsigned char __data[256]; } __SV" + vector_type + "_t;\n";
  }
  code += "typedef struct " CPROVER_PREFIX
          "SVBool_t { unsigned char __data[32]; } __SVBool_t;\n"
          "typedef struct " CPROVER_PREFIX
          "SVCount_t { unsigned char __data[32]; } __SVCount_t;\n";
}

void ansi_c_internal_additions(std::string &code, bool support_float16_type)
{
  // clang-format off
  // do the built-in types and variables
  code+=
    "#line 1 \"<built-in-additions>\"\n"
    "typedef __typeof__(sizeof(int)) " CPROVER_PREFIX "size_t;\n"
    "typedef "+c_type_as_string(signed_size_type().get(ID_C_c_type))+
      " " CPROVER_PREFIX "ssize_t;\n"
    "const unsigned " CPROVER_PREFIX "constant_infinity_uint;\n"
    "typedef void " CPROVER_PREFIX "integer;\n"
    "typedef void " CPROVER_PREFIX "natural;\n"
    "typedef void " CPROVER_PREFIX "rational;\n"
    "typedef void " CPROVER_PREFIX "real;\n"
    "extern unsigned char " CPROVER_PREFIX "memory["
      CPROVER_PREFIX "constant_infinity_uint];\n"

    // malloc
    "const void *" CPROVER_PREFIX "deallocated=0;\n"
    "const void *" CPROVER_PREFIX "dead_object=0;\n"
    "const void *" CPROVER_PREFIX "memory_leak=0;\n"
    "void *" CPROVER_PREFIX "allocate("
      CPROVER_PREFIX "size_t size, " CPROVER_PREFIX "bool zero);\n"
    "void " CPROVER_PREFIX "deallocate(void *);\n"

    CPROVER_PREFIX "thread_local " CPROVER_PREFIX "size_t "
      CPROVER_PREFIX "max_malloc_size="+
      integer2string(config.max_malloc_size());
  if(config.ansi_c.pointer_width==config.ansi_c.long_int_width)
    code += "UL;\n";
  else if(config.ansi_c.pointer_width==config.ansi_c.long_long_int_width)
    code += "ULL;\n";
  else
    code += "U;\n";

  code+=
    // this is ANSI-C
    "extern " CPROVER_PREFIX "thread_local const char __func__["
      CPROVER_PREFIX "constant_infinity_uint];\n"

    // this is GCC
    "extern " CPROVER_PREFIX "thread_local const char __FUNCTION__["
      CPROVER_PREFIX "constant_infinity_uint];\n"
    "extern " CPROVER_PREFIX "thread_local const char __PRETTY_FUNCTION__["
      CPROVER_PREFIX "constant_infinity_uint];\n"

    // float stuff
    "int " CPROVER_PREFIX "thread_local " +
      id2string(configt::rounding_mode_identifier()) + '='+
      std::to_string(config.ansi_c.rounding_mode)+";\n"

    // pipes, write, read, close
    "struct " CPROVER_PREFIX "pipet {\n"
    "  _Bool widowed;\n"
    "  char data[4];\n"
    "  short next_avail;\n"
    "  short next_unread;\n"
    "};\n"
    "\n"
    // This function needs to be declared, or otherwise can't be called
    // by the entry-point construction.
    "void " INITIALIZE_FUNCTION "(void);\n"
    "\n"
    // frame specifications for contracts
    // Declares a range of bytes as assignable (internal representation)
    "void " CPROVER_PREFIX "assignable(void *ptr,\n"
    "  " CPROVER_PREFIX "size_t size,\n"
    "  " CPROVER_PREFIX "bool is_ptr_to_ptr);\n"
    // Declares a range of bytes as assignable
    "void " CPROVER_PREFIX "object_upto(void *ptr, \n"
    "  " CPROVER_PREFIX "size_t size);\n"
    // Declares bytes from ptr to the end of the object as assignable
    "void " CPROVER_PREFIX "object_from(void *ptr);\n"
    // Declares the whole object pointed to by ptr as assignable
    "void " CPROVER_PREFIX "object_whole(void *ptr);\n"
    // Declares a pointer as freeable
    "void " CPROVER_PREFIX "freeable(void *ptr);\n"
    // True iff ptr satisfies the preconditions of the free stdlib function
    CPROVER_PREFIX "bool " CPROVER_PREFIX "is_freeable(void *ptr);\n"
    // True iff ptr was freed during function execution or loop execution
    CPROVER_PREFIX "bool " CPROVER_PREFIX "was_freed(void *ptr);\n"
    "\n";
  // clang-format on

  // GCC junk stuff, also for CLANG and ARM
  if(
    config.ansi_c.mode == configt::ansi_ct::flavourt::GCC ||
    config.ansi_c.mode == configt::ansi_ct::flavourt::CLANG ||
    config.ansi_c.mode == configt::ansi_ct::flavourt::ARM)
  {
    code+=gcc_builtin_headers_types;
    if(support_float16_type)
    {
      code +=
        "typedef _Float16 __gcc_v8hf __attribute__((__vector_size__(16)));\n";
      code +=
        "typedef _Float16 __gcc_v16hf __attribute__((__vector_size__(32)));\n";
      code +=
        "typedef _Float16 __gcc_v32hf __attribute__((__vector_size__(64)));\n";
    }

    // there are many more, e.g., look at
    // https://developer.apple.com/library/mac/#documentation/developertools/gcc-4.0.1/gcc/Target-Builtins.html

    if(
      config.ansi_c.arch == "i386" || config.ansi_c.arch == "x86_64" ||
      config.ansi_c.arch == "x32" || config.ansi_c.arch == "ia64" ||
      config.ansi_c.arch == "powerpc" || config.ansi_c.arch == "ppc64")
    {
      // https://gcc.gnu.org/onlinedocs/gcc/Floating-Types.html
      // For clang, __float128 is a keyword.
      // For gcc, this is a typedef and not a keyword.
      if(
        config.ansi_c.mode != configt::ansi_ct::flavourt::CLANG &&
        config.ansi_c.gcc__float128_type)
      {
        code += "typedef " CPROVER_PREFIX "Float128 __float128;\n";
      }
    }
    else if(config.ansi_c.arch == "ppc64le")
    {
      // https://patchwork.ozlabs.org/patch/792295/
      if(config.ansi_c.mode != configt::ansi_ct::flavourt::CLANG)
        code += "typedef " CPROVER_PREFIX "Float128 __ieee128;\n";
    }
    else if(config.ansi_c.arch == "hppa")
    {
      // https://gcc.gnu.org/onlinedocs/gcc/Floating-Types.html
      // For clang, __float128 is a keyword.
      // For gcc, this is a typedef and not a keyword.
      if(
        config.ansi_c.mode != configt::ansi_ct::flavourt::CLANG &&
        config.ansi_c.gcc__float128_type)
      {
        code+="typedef long double __float128;\n";
      }
    }

    if(
      config.ansi_c.arch == "i386" || config.ansi_c.arch == "x86_64" ||
      config.ansi_c.arch == "x32" || config.ansi_c.arch == "ia64")
    {
      // clang doesn't do __float80
      // Note that __float80 is a typedef, and not a keyword.
      if(config.ansi_c.mode != configt::ansi_ct::flavourt::CLANG)
        code += "typedef " CPROVER_PREFIX "Float64x __float80;\n";
    }

    // On 64-bit systems, gcc has typedefs
    // __int128_t und __uint128_t -- but not on 32 bit!
    if(config.ansi_c.long_int_width>=64)
    {
      code+="typedef signed __int128 __int128_t;\n"
            "typedef unsigned __int128 __uint128_t;\n";
    }

    if(config.ansi_c.arch == "arm64")
    {
      // The ACLE 8-bit floating-point type (GCC 15, Clang 20), which has no
      // arithmetic or conversions in GCC and Clang.
      code += "typedef unsigned char __mfp8;\n";

      // The SVE types (GCC 10, Clang 11), which glibc's math.h uses, too.
      gcc_aarch64_sve_builtin_types(code);

      if(config.ansi_c.mode == configt::ansi_ct::flavourt::GCC)
        code += gcc_builtin_headers_aarch64_types;
    }

    if(
      config.ansi_c.arch == "arm64" &&
      config.ansi_c.os != configt::ansi_ct::ost::OS_MACOS)
    {
      // AAPCS64 defines va_list as struct __va_list with these members. GCC
      // and Clang implement it as a built-in type whose tag is not declared
      // in the translation unit, so that programs can define a struct with
      // that tag themselves (Linux's vmlinux.h, generated from the kernel's
      // BTF, does). Use a tag reserved for CBMC instead.
      code += "typedef struct " CPROVER_PREFIX "va_list {";
      code += "void *__stack;";
      code += "void *__gr_top;";
      code += "void *__vr_top;";
      code += "int   __gr_offs;";
      code += "int   __vr_offs;";
      code += " } __builtin_va_list;\n";
    }
    else
    {
      code += "typedef void ** __builtin_va_list;\n";
    }
  }

  // this is Visual C/C++ only
  if(config.ansi_c.os==configt::ansi_ct::ost::OS_WIN)
    code += "int __assume(int);\n";

  // ARM stuff
  if(config.ansi_c.mode==configt::ansi_ct::flavourt::ARM)
    code+=arm_builtin_headers;

  // CW stuff
  if(config.ansi_c.mode==configt::ansi_ct::flavourt::CODEWARRIOR)
    code+=cw_builtin_headers;

  // Architecture strings
  ansi_c_architecture_strings(code);
}

void ansi_c_architecture_strings(std::string &code)
{
  // The following are CPROVER-specific.
  // They allow identifying the architectural settings used
  // at compile time from a goto-binary.

  code += "#line 1 \"<builtin-architecture-strings>\"\n";

  code+=architecture_string(config.ansi_c.int_width, "int_width");
  code+=architecture_string(config.ansi_c.int_width, "word_size"); // old
  code+=architecture_string(config.ansi_c.long_int_width, "long_int_width");
  code+=architecture_string(config.ansi_c.bool_width, "bool_width");
  code+=architecture_string(config.ansi_c.char_width, "char_width");
  code+=architecture_string(config.ansi_c.short_int_width, "short_int_width");
  code+=architecture_string(config.ansi_c.long_long_int_width, "long_long_int_width"); // NOLINT(whitespace/line_length)
  code+=architecture_string(config.ansi_c.pointer_width, "pointer_width");
  code+=architecture_string(config.ansi_c.single_width, "single_width");
  code+=architecture_string(config.ansi_c.double_width, "double_width");
  code+=architecture_string(config.ansi_c.long_double_width, "long_double_width"); // NOLINT(whitespace/line_length)
  code+=architecture_string(config.ansi_c.wchar_t_width, "wchar_t_width");
  code+=architecture_string(config.ansi_c.char_is_unsigned, "char_is_unsigned");
  code+=architecture_string(config.ansi_c.wchar_t_is_unsigned, "wchar_t_is_unsigned"); // NOLINT(whitespace/line_length)
  code+=architecture_string(config.ansi_c.alignment, "alignment");
  code+=architecture_string(config.ansi_c.memory_operand_size, "memory_operand_size"); // NOLINT(whitespace/line_length)
  code+=architecture_string(static_cast<int>(config.ansi_c.endianness), "endianness"); // NOLINT(whitespace/line_length)
  code += architecture_string(
    static_cast<int>(config.ansi_c.argument_evaluation_order),
    "argument_evaluation_order");
  code+=architecture_string(id2string(config.ansi_c.arch), "arch");
  code+=architecture_string(configt::ansi_ct::os_to_string(config.ansi_c.os), "os"); // NOLINT(whitespace/line_length)
  code+=architecture_string(config.ansi_c.NULL_is_zero, "NULL_is_zero");
}

void gcc_aarch64_neon_tuple_types(std::string &code)
{
  // The vector types that have tuple types, and the built-in types that
  // arm_neon.h defines them as (it may define the latter after the pragma).
  static const std::pair<const char *, const char *> vector_types[] = {
    {"int8x8", "__Int8x8_t"},         {"int8x16", "__Int8x16_t"},
    {"int16x4", "__Int16x4_t"},       {"int16x8", "__Int16x8_t"},
    {"int32x2", "__Int32x2_t"},       {"int32x4", "__Int32x4_t"},
    {"int64x1", "__Int64x1_t"},       {"int64x2", "__Int64x2_t"},
    {"uint8x8", "__Uint8x8_t"},       {"uint8x16", "__Uint8x16_t"},
    {"uint16x4", "__Uint16x4_t"},     {"uint16x8", "__Uint16x8_t"},
    {"uint32x2", "__Uint32x2_t"},     {"uint32x4", "__Uint32x4_t"},
    {"uint64x1", "__Uint64x1_t"},     {"uint64x2", "__Uint64x2_t"},
    {"float16x4", "__Float16x4_t"},   {"float16x8", "__Float16x8_t"},
    {"float32x2", "__Float32x2_t"},   {"float32x4", "__Float32x4_t"},
    {"float64x1", "__Float64x1_t"},   {"float64x2", "__Float64x2_t"},
    {"poly8x8", "__Poly8x8_t"},       {"poly8x16", "__Poly8x16_t"},
    {"poly16x4", "__Poly16x4_t"},     {"poly16x8", "__Poly16x8_t"},
    {"poly64x1", "__Poly64x1_t"},     {"poly64x2", "__Poly64x2_t"},
    {"bfloat16x4", "__Bfloat16x4_t"}, {"bfloat16x8", "__Bfloat16x8_t"},
    {"mfloat8x8", "__Mfloat8x8_t"},   {"mfloat8x16", "__Mfloat8x16_t"}};

  // As in GCC's aarch64-builtins.cc: a struct with a single array member
  // `val`, for 2, 3 and 4 vectors, with the struct tag as the typedef name.
  for(const auto &vector_type : vector_types)
  {
    for(int n = 2; n <= 4; ++n)
    {
      const std::string name =
        std::string{vector_type.first} + 'x' + std::to_string(n) + "_t";
      code += "typedef struct " + name + " { " + vector_type.second + " val[" +
              std::to_string(n) + "]; } " + name + ";\n";
    }
  }
}

void gcc_aarch64_sve_types(std::string &code)
{
  // The SVE vector types, which have tuple types, with the name of the
  // built-in type (see gcc_aarch64_sve_builtin_types).
  static const std::pair<const char *, const char *> vector_types[] = {
    {"int8", "__SVInt8_t"},
    {"int16", "__SVInt16_t"},
    {"int32", "__SVInt32_t"},
    {"int64", "__SVInt64_t"},
    {"uint8", "__SVUint8_t"},
    {"uint16", "__SVUint16_t"},
    {"uint32", "__SVUint32_t"},
    {"uint64", "__SVUint64_t"},
    {"float16", "__SVFloat16_t"},
    {"float32", "__SVFloat32_t"},
    {"float64", "__SVFloat64_t"},
    {"bfloat16", "__SVBfloat16_t"},
    {"mfloat8", "__SVMfloat8_t"}};

  code +=
    "typedef __SVBool_t svbool_t;\n"
    "typedef __SVCount_t svcount_t;\n";

  // As in GCC's aarch64-sve-builtins.cc, tuples of 2, 3 and 4 vectors (which
  // are sizeless types, too, accessed with svget, svset and svcreate), and of
  // 2 and 4 predicates. CBMC's structs have a member `__val` that is an array
  // of the vectors.
  const auto tuple =
    [&code](const std::string &name, const char *element, int n)
  {
    const std::string tuple_name = name + 'x' + std::to_string(n);
    code += "typedef struct " CPROVER_PREFIX "sv" + tuple_name + "_t { " +
            element + " __val[" + std::to_string(n) + "]; } sv" + tuple_name +
            "_t;\n";
  };
  for(const auto &vector_type : vector_types)
  {
    code += "typedef " + std::string{vector_type.second} + " sv" +
            vector_type.first + "_t;\n";
    for(int n = 2; n <= 4; ++n)
      tuple(vector_type.first, vector_type.second, n);
  }
  tuple("bool", "__SVBool_t", 2);
  tuple("bool", "__SVBool_t", 4);

  // the operands of svptrue_pat, svcnt*_pat, svprf* and others
  code +=
    "enum svpattern { SV_POW2 = 0, SV_VL1 = 1, SV_VL2 = 2, SV_VL3 = 3, "
    "SV_VL4 = 4, SV_VL5 = 5, SV_VL6 = 6, SV_VL7 = 7, SV_VL8 = 8, "
    "SV_VL16 = 9, SV_VL32 = 10, SV_VL64 = 11, SV_VL128 = 12, "
    "SV_VL256 = 13, SV_MUL4 = 29, SV_MUL3 = 30, SV_ALL = 31 };\n"
    "enum svprfop { SV_PLDL1KEEP = 0, SV_PLDL1STRM = 1, "
    "SV_PLDL2KEEP = 2, SV_PLDL2STRM = 3, SV_PLDL3KEEP = 4, "
    "SV_PLDL3STRM = 5, SV_PSTL1KEEP = 8, SV_PSTL1STRM = 9, "
    "SV_PSTL2KEEP = 10, SV_PSTL2STRM = 11, SV_PSTL3KEEP = 12, "
    "SV_PSTL3STRM = 13 };\n";
}
