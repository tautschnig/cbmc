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

#include "fortran_preprocess.h"

#include <util/config.h>
#include <util/cprover_prefix.h>
#include <util/message.h>
#include <util/run.h>
#include <util/tempfile.h>

#include <algorithm>
#include <cctype>
#include <fstream>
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
    "-D" CPROVER_PREFIX "_"};
  for(const auto &define : config.ansi_c.defines)
    argv.push_back("-D" + define);
  for(const auto &undefine : config.ansi_c.undefines)
    argv.push_back("-U" + undefine);
  for(const auto &include_path : config.ansi_c.include_paths)
    argv.push_back("-I" + include_path);
  argv.push_back(input);

  temporary_filet stderr_file{"fortran_cpp", ".stderr"};
  std::ostringstream out;
  const int result = run(argv[0], argv, "", out, stderr_file());

  std::ifstream errors{stderr_file()};
  std::string line;
  while(std::getline(errors, line))
  {
    if(result != 0)
      log.error() << line << messaget::eom;
    else
      log.warning() << line << messaget::eom;
  }
  if(result != 0)
  {
    log.error() << "preprocessing " << path << " failed" << messaget::eom;
    return true;
  }

  output = out.str();
  if(copy)
  {
    // line markers should name the original file
    const std::string from = '"' + input + '"';
    const std::string to = '"' + path + '"';
    for(std::size_t i = output.find(from); i != std::string::npos;
        i = output.find(from, i + to.size()))
    {
      output.replace(i, from.size(), to);
    }
  }
  return false;
}
