/*******************************************************************\

Module: Fortran Language

Author: Kiro

\*******************************************************************/

/// \file
/// Fortran front-end: languaget interface.

#include "fortran_language.h"

#include <util/exception_utils.h>
#include <util/message.h>

#include "fortran_parser.h"
#include "fortran_preprocess.h"
#include "fortran_source.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

/// Resolve an INCLUDE line (F2023 6.4) relative to the directory of the
/// including file, then relative to the working directory.
static std::optional<std::pair<std::string, std::string>>
load_include(const std::string &name, const std::string &including_file)
{
  std::vector<std::string> candidates;
  const auto slash = including_file.find_last_of('/');
  if(slash != std::string::npos && (name.empty() || name[0] != '/'))
    candidates.push_back(including_file.substr(0, slash + 1) + name);
  candidates.push_back(name);
  for(const auto &candidate : candidates)
  {
    std::error_code ec;
    if(!std::filesystem::is_regular_file(candidate, ec))
      continue;
    std::ifstream in{candidate, std::ios::binary};
    if(in)
    {
      std::ostringstream contents;
      contents << in.rdbuf();
      return std::make_pair(candidate, contents.str());
    }
  }
  return {};
}

bool fortran_languaget::preprocess(
  std::istream &instream,
  const std::string &path,
  std::ostream &outstream,
  message_handlert &message_handler)
{
  const std::string source{
    std::istreambuf_iterator<char>{instream}, std::istreambuf_iterator<char>{}};
  if(!fortran_needs_preprocessing(path, source))
  {
    outstream << source;
    return false;
  }
  std::string preprocessed;
  if(fortran_preprocess(path, source, preprocessed, message_handler))
    return true;
  outstream << preprocessed;
  return false;
}

bool fortran_languaget::parse(
  std::istream &instream,
  const std::string &path,
  message_handlert &message_handler)
{
  messaget log{message_handler};
  std::ostringstream preprocessed;
  if(preprocess(instream, path, preprocessed, message_handler))
    return true;
  const std::string source = preprocessed.str();
  try
  {
    const auto prescanned = fortran_prescan(
      source, path, fortran_source_form_from_path(path), load_include);
    for(const auto &warning : prescanned.warnings)
    {
      log.warning().source_location = prescanned.location(warning.first);
      log.warning() << warning.second << messaget::eom;
    }
    file = std::make_unique<fortran_filet>(fortran_parse(prescanned));
  }
  catch(const invalid_source_file_exceptiont &e)
  {
    log.error().source_location = e.get_source_location();
    log.error() << e.get_reason() << messaget::eom;
    return true;
  }
  return false;
}

bool fortran_languaget::generate_support_functions(
  symbol_table_baset &,
  message_handlert &)
{
  return false;
}

bool fortran_languaget::typecheck(
  symbol_table_baset &,
  const std::string &,
  message_handlert &message_handler)
{
  messaget log{message_handler};
  log.error() << "conversion of Fortran programs is not implemented yet"
              << messaget::eom;
  return true;
}

void fortran_languaget::show_parse(std::ostream &out, message_handlert &)
{
  if(file)
    print_fortran(out, *file);
}

bool fortran_languaget::to_expr(
  const std::string &,
  const std::string &,
  exprt &,
  const namespacet &,
  message_handlert &)
{
  return true;
}

std::unique_ptr<languaget> new_fortran_language()
{
  return std::make_unique<fortran_languaget>();
}
