/*******************************************************************\

Module: GCC Mode

Author: Daniel Kroening, 2018

\*******************************************************************/

#include "gcc_version.h"

#include <util/run.h>
#include <util/string2int.h>
#include <util/string_utils.h>
#include <util/tempfile.h>

#include <fstream>
#include <optional>

/// Map a value of `__STDC_VERSION__` to the C standard it denotes. Compilers
/// report values between those of two published standards for their modes
/// implementing a draft of the next standard, e.g., GCC 9 to 13 report
/// 202000L for `-std=c2x`, and GCC 15 reports 202500L and Clang 21 202400L
/// for `-std=c2y`. Values beyond the newest standard that CBMC knows about
/// map to that standard. C90 as amended in 1994 (199409L) maps to C89.
/// \param value: the expansion of `__STDC_VERSION__`, e.g., "202311L"
/// \return the C standard, or an empty optional if \p value is not a number
///   with suffix L, e.g., because `__STDC_VERSION__` is not defined (C89)
static std::optional<configt::ansi_ct::c_standardt>
c_standard_from_stdc_version(const std::string &value)
{
  if(value.size() < 2 || value.back() != 'L')
    return {};

  const auto number = string2optional_unsigned(
    std::string_view{value}.substr(0, value.size() - 1));
  if(!number.has_value())
    return {};

  using c_standardt = configt::ansi_ct::c_standardt;
  if(*number > 202311)
    return c_standardt::C2Y;
  else if(*number > 201710)
    return c_standardt::C23;
  else if(*number > 201112)
    return c_standardt::C17;
  else if(*number > 199901)
    return c_standardt::C11;
  else if(*number > 199409)
    return c_standardt::C99;
  else
    return c_standardt::C89;
}

/// Map a value of `__cplusplus` to the C++ standard it denotes. Compilers
/// report values between those of two published standards for their modes
/// implementing a draft of the next standard, e.g., GCC 9 reports 201709L
/// for `-std=c++2a`, GCC 12 reports 202100L for `-std=c++2b`, and GCC 16
/// reports 202400L for `-std=c++26`. Values beyond the newest standard that
/// CBMC knows about map to that standard.
/// \param value: the expansion of `__cplusplus`, e.g., "202002L"
/// \return the C++ standard, or an empty optional if \p value is not a
///   number with suffix L
static std::optional<configt::cppt::cpp_standardt>
cpp_standard_from_cplusplus(const std::string &value)
{
  if(value.size() < 2 || value.back() != 'L')
    return {};

  const auto number = string2optional_unsigned(
    std::string_view{value}.substr(0, value.size() - 1));
  if(!number.has_value())
    return {};

  using cpp_standardt = configt::cppt::cpp_standardt;
  if(*number > 202302)
    return cpp_standardt::CPP26;
  else if(*number > 202002)
    return cpp_standardt::CPP23;
  else if(*number > 201703)
    return cpp_standardt::CPP20;
  else if(*number > 201402)
    return cpp_standardt::CPP17;
  else if(*number > 201103)
    return cpp_standardt::CPP14;
  else if(*number > 199711)
    return cpp_standardt::CPP11;
  else
    return cpp_standardt::CPP98;
}

void gcc_versiont::get(const std::string &executable)
{
  temporary_filet tmp_file_in("goto-gcc.", ".in");
  temporary_filet tmp_file_out("goto-gcc.", ".out");
  temporary_filet tmp_file_err("goto-gcc.", ".err");

  {
    std::ofstream out(tmp_file_in());

    out << "#if defined(__clang_major__)\n"
           "clang __clang_major__ __clang_minor__ __clang_patchlevel__\n"
           "#elif defined(__BCC__)\n"
           "bcc 0 0 0\n"
           "#else\n"
           "gcc __GNUC__ __GNUC_MINOR__ __GNUC_PATCHLEVEL__\n"
           "#endif\n"
           "default_c_standard __STDC_VERSION__\n";
  }

  // some variants output stuff on stderr, say Apple LLVM,
  // which we silence.
  int result = run(
    executable,
    {executable, "-E", "-", "-o", "-"},
    tmp_file_in(),
    tmp_file_out(),
    tmp_file_err());

  v_major = v_minor = v_patchlevel = 0;
  flavor = flavort::UNKNOWN;

  if(result >= 0)
  {
    std::ifstream in(tmp_file_out());
    std::string line;

    while(!in.fail() && std::getline(in, line))
    {
      if(line.empty() || line[0] == '#')
        continue;

      auto split = split_string(line, ' ');

      if(split.size() >= 4)
      {
        if(split[0] == "gcc")
          flavor = flavort::GCC;
        else if(split[0] == "bcc")
          flavor = flavort::BCC;
        else if(split[0] == "clang")
          flavor = flavort::CLANG;

        v_major = unsafe_string2unsigned(split[1]);
        v_minor = unsafe_string2unsigned(split[2]);
        v_patchlevel = unsafe_string2unsigned(split[3]);
      }
      else if(split.size() == 2 && split[0] == "default_c_standard")
      {
        auto standard = c_standard_from_stdc_version(split[1]);
        if(standard.has_value())
          default_c_standard = *standard;
      }
    }

    if(flavor == flavort::GCC || flavor == flavort::CLANG)
    {
      // Grab the default C++ standard. Unfortunately this requires another
      // run, as the compiler can't preprocess two files in one go.

      temporary_filet cpp_in("goto-gcc.", ".cpp");
      temporary_filet cpp_out("goto-gcc.", ".out");
      temporary_filet cpp_err("goto-gcc.", ".err");

      {
        std::ofstream out(cpp_in());
        out << "default_cxx_standard __cplusplus\n";
      }

      result = run(
        executable,
        {executable, "-E", "-x", "c++", "-", "-o", "-"},
        cpp_in(),
        cpp_out(),
        cpp_err());

      if(result >= 0)
      {
        std::ifstream in2(cpp_out());

        while(!in2.fail() && std::getline(in2, line))
        {
          if(line.empty() || line[0] == '#')
            continue;

          auto split = split_string(line, ' ');

          if(split.size() == 2 && split[0] == "default_cxx_standard")
          {
            auto standard = cpp_standard_from_cplusplus(split[1]);
            if(standard.has_value())
              default_cxx_standard = *standard;
          }
        }
      }
    }
  }
}

bool gcc_versiont::is_at_least(
  unsigned _major,
  unsigned _minor,
  unsigned _patchlevel) const
{
  return v_major > _major || (v_major == _major && v_minor > _minor) ||
         (v_major == _major && v_minor == _minor &&
          v_patchlevel >= _patchlevel);
}

std::ostream &operator<<(std::ostream &out, const gcc_versiont &v)
{
  return out << v.v_major << '.' << v.v_minor << '.' << v.v_patchlevel;
}

void configure_gcc(const gcc_versiont &gcc_version)
{
  // ISO/IEC TS 18661-3:2015 support was introduced with gcc 7.0
  if(
    gcc_version.flavor == gcc_versiont::flavort::GCC &&
    gcc_version.is_at_least(7u))
  {
    config.ansi_c.ts_18661_3_Floatn_types = true;
  }

  const auto gcc_float128_minor_version =
    config.ansi_c.arch == "x86_64" ? 3u : 5u;

  // __float128 exists (as a typedef) since gcc 4.5 everywhere,
  // and since 4.3 on x86_64
  config.ansi_c.gcc__float128_type =
    gcc_version.flavor == gcc_versiont::flavort::GCC &&
    gcc_version.is_at_least(4u, gcc_float128_minor_version);
  config.ansi_c.__float128_is_keyword =
    gcc_version.flavor == gcc_versiont::flavort::CLANG ||
    (gcc_version.flavor == gcc_versiont::flavort::GCC &&
     config.ansi_c.arch == "arm64" &&
     config.ansi_c.os == configt::ansi_ct::ost::OS_MACOS &&
     config.ansi_c.gcc__float128_type);

  config.ansi_c.float16_type =
    (gcc_version.flavor == gcc_versiont::flavort::GCC &&
     gcc_version.is_at_least(12u)) ||
    (gcc_version.flavor == gcc_versiont::flavort::CLANG &&
     gcc_version.is_at_least(15u));

  config.ansi_c.bf16_type =
    (gcc_version.flavor == gcc_versiont::flavort::GCC &&
     gcc_version.is_at_least(13u)) ||
    (gcc_version.flavor == gcc_versiont::flavort::CLANG &&
     gcc_version.is_at_least(15u));

  config.ansi_c.fp16_type =
    (gcc_version.flavor == gcc_versiont::flavort::GCC &&
     gcc_version.is_at_least(4u, 5u) &&
     (config.ansi_c.arch == "arm" || config.ansi_c.arch == "arm64")) ||
    (gcc_version.flavor == gcc_versiont::flavort::CLANG &&
     gcc_version.is_at_least(6u));
}
