/*******************************************************************\

Module: Fortran Preprocessing

Author: Kiro

\*******************************************************************/

/// \file
/// C preprocessing of Fortran source. The C preprocessor in traditional
/// mode is what gfortran uses (its `-cpp`); in that mode `//`, the
/// concatenation operator, is not a comment, and an unmatched apostrophe
/// (as in a comment `! don't`) ends at the end of the line. Macro
/// expansion can move fixed-form text past column 72, as with gfortran.
///
/// The predefined macros are those of gfortran rather than those of the
/// C preprocessor (which `-undef` removes), so that code that selects
/// compiler-specific paths sees one compiler, gfortran, the one whose
/// extensions the front end accepts. Their values follow CBMC's target
/// configuration, not the host. Unlike CBMC's C front end, and like
/// goto-cc, `__CPROVER__` is not defined: preprocessing gives what
/// gfortran gives, and `-D__CPROVER__` restores the macro where wanted.

#include "fortran_preprocess.h"

#include <util/config.h>
#include <util/message.h>
#include <util/preprocessor_diagnostics.h>
#include <util/run.h>
#include <util/tempfile.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <memory>
#include <sstream>

bool fortran_needs_preprocessing(
  const std::string &path,
  const std::string &source)
{
  const auto dot = path.rfind('.');
  if(dot != std::string::npos)
  {
    const std::string suffix = path.substr(dot + 1);
    const bool upper_case =
      !suffix.empty() &&
      std::any_of(
        suffix.begin(),
        suffix.end(),
        [](char c) { return std::isupper(static_cast<unsigned char>(c)); });
    if(upper_case || suffix == "fpp")
      return true;
  }
  // a line starting with `#`, as the traditional preprocessor requires
  // of its directives
  return !source.empty() &&
         (source[0] == '#' || source.find("\n#") != std::string::npos);
}

/// The gfortran version whose predefined macros are emulated
static const char *const gfortran_major = "14";
static const char *const gfortran_minor = "2";
static const char *const gfortran_patchlevel = "0";

std::vector<std::string> fortran_predefined_macros()
{
  const auto &c = config.ansi_c;
  auto bytes = [](std::size_t bits) { return std::to_string(bits / 8); };
  const std::string version = std::string{gfortran_major} + "." +
                              gfortran_minor + "." + gfortran_patchlevel;
  const bool x86 = c.arch == "i386" || c.arch == "x86_64" || c.arch == "x32";
  const std::string order =
    c.endianness == configt::ansi_ct::endiannesst::IS_BIG_ENDIAN
      ? "__ORDER_BIG_ENDIAN__"
      : "__ORDER_LITTLE_ENDIAN__";

  // gfortran 14.2.0 on x86_64-linux-gnu, from `gfortran -cpp -E -dM`,
  // without __PIC__, __PIE__ and __BIGGEST_ALIGNMENT__, which describe
  // code generation, and without __STDC_HOSTED__ (0), which the C
  // preprocessor defines because of -ffreestanding; defining it again
  // would make it warn
  std::vector<std::string> macros{
    "__GFORTRAN__=1",
    "_LANGUAGE_FORTRAN=1",
    std::string{"__GNUC__="} + gfortran_major,
    std::string{"__GNUC_MINOR__="} + gfortran_minor,
    std::string{"__GNUC_PATCHLEVEL__="} + gfortran_patchlevel,
    "__VERSION__=\"" + version + "\"",
    "__GFC_INT_1__=1",
    "__GFC_INT_2__=1",
    "__GFC_INT_8__=1",
    "__ATOMIC_RELAXED=0",
    "__ATOMIC_CONSUME=1",
    "__ATOMIC_ACQUIRE=2",
    "__ATOMIC_RELEASE=3",
    "__ATOMIC_ACQ_REL=4",
    "__ATOMIC_SEQ_CST=5",
    "__ORDER_LITTLE_ENDIAN__=1234",
    "__ORDER_BIG_ENDIAN__=4321",
    "__ORDER_PDP_ENDIAN__=3412",
    "__BYTE_ORDER__=" + order,
    "__FLOAT_WORD_ORDER__=" + order,
    "__CHAR_BIT__=" + std::to_string(c.char_width),
    "__SIZEOF_SHORT__=" + bytes(c.short_int_width),
    "__SIZEOF_INT__=" + bytes(c.int_width),
    "__SIZEOF_LONG__=" + bytes(c.long_int_width),
    "__SIZEOF_LONG_LONG__=" + bytes(c.long_long_int_width),
    "__SIZEOF_POINTER__=" + bytes(c.pointer_width),
    "__SIZEOF_SIZE_T__=" + bytes(c.pointer_width),
    "__SIZEOF_FLOAT__=" + bytes(c.single_width),
    "__SIZEOF_DOUBLE__=" + bytes(c.double_width),
    "__SIZEOF_LONG_DOUBLE__=" + bytes(c.long_double_width),
    "__FINITE_MATH_ONLY__=0",
    "__NO_MATH_ERRNO__=1"};
  // kinds beyond the default ones: INTEGER(16) on 64-bit targets,
  // REAL(10) on x86, REAL(16) where gfortran provides it
  if(c.pointer_width == 64)
    macros.push_back("__GFC_INT_16__=1");
  if(x86)
    macros.push_back("__GFC_REAL_10__=1");
  if(x86 || c.long_double_width == 128)
    macros.push_back("__GFC_REAL_16__=1");
  if(c.long_int_width == 64 && c.pointer_width == 64)
  {
    macros.push_back("_LP64=1");
    macros.push_back("__LP64__=1");
  }
  return macros;
}

/// Replaces each occurrence of \p from in \p text by \p to.
static void replace_file_name(
  std::string &text,
  const std::string &from,
  const std::string &to)
{
  for(std::size_t i = text.find(from); i != std::string::npos;
      i = text.find(from, i + to.size()))
  {
    text.replace(i, from.size(), to);
  }
}

bool fortran_preprocess(
  const std::string &path,
  const std::string &source,
  std::string &output,
  message_handlert &message_handler)
{
  messaget log{message_handler};

  std::string program;
  switch(config.ansi_c.preprocessor)
  {
  case configt::ansi_ct::preprocessort::GCC:
    program = "gcc";
    break;
  case configt::ansi_ct::preprocessort::CLANG:
    program = "clang";
    break;
  case configt::ansi_ct::preprocessort::CODEWARRIOR:
  case configt::ansi_ct::preprocessort::VISUAL_STUDIO:
  case configt::ansi_ct::preprocessort::ARM:
  case configt::ansi_ct::preprocessort::NONE:
    log.error() << "preprocessing Fortran requires gcc or clang (--gcc or "
                   "--clang)"
                << messaget::eom;
    return true;
  }

  // use the file itself if it exists, so that #include "..." is found
  // relative to it and line markers name it
  std::string input = path;
  std::unique_ptr<temporary_filet> copy;
  if(!std::ifstream{path})
  {
    copy = std::make_unique<temporary_filet>("fortran_cpp", ".F90");
    std::ofstream{(*copy)()} << source;
    input = (*copy)();
  }

  std::vector<std::string> argv{
    program,
    "-E",
    "-traditional-cpp",
    "-x",
    "c",
    // no implicit include of stdc-predef.h
    "-ffreestanding",
    // none of the C preprocessor's own predefined macros; with C89,
    // neither __STDC_VERSION__ nor __STDC_UTF_16__ and __STDC_UTF_32__,
    // which -U would remove only with a warning
    "-undef",
    "-std=gnu89"};
  for(const auto &macro : fortran_predefined_macros())
    argv.push_back("-D" + macro);
  // only the -D options: gfortran does not define the C compiler's
  // architecture macros in config.ansi_c.arch_defines, such as __x86_64__
  for(const auto &define : config.ansi_c.defines)
    argv.push_back("-D" + define);
  for(const auto &undefine : config.ansi_c.undefines)
    argv.push_back("-U" + undefine);
  for(const auto &include_path : config.ansi_c.include_paths)
    argv.push_back("-I" + include_path);
  for(const auto &include_file : config.ansi_c.include_files)
  {
    argv.push_back("-include");
    argv.push_back(include_file);
  }
  for(const auto &option : config.ansi_c.preprocessor_options)
    argv.push_back(option);
  argv.push_back(input);

  temporary_filet stderr_file{"fortran_cpp", ".stderr"};
  std::ostringstream out;
  const int result = run(argv[0], argv, "", out, stderr_file());

  std::ifstream stderr_stream{stderr_file()};
  std::string diagnostics{
    std::istreambuf_iterator<char>{stderr_stream},
    std::istreambuf_iterator<char>{}};
  if(copy)
    replace_file_name(diagnostics, input, path);
  std::istringstream errors{diagnostics};
  report_preprocessor_diagnostics(errors, result == 0, log);
  if(result != 0)
  {
    log.error() << "preprocessing " << path << " failed" << messaget::eom;
    return true;
  }

  output = out.str();
  if(copy)
  {
    // line markers should name the original file
    replace_file_name(output, '"' + input + '"', '"' + path + '"');
  }
  return false;
}
