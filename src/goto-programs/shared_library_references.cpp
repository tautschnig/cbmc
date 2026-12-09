/*******************************************************************\

Module: Shared libraries recorded in goto binaries

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Shared libraries recorded in goto binaries

#include "shared_library_references.h"

#include <util/string_constant.h>
#include <util/symbol_table_base.h>

#include <set>
#include <sstream>
#include <system_error>

std::filesystem::path
canonical_shared_library_path(const std::string &file_name)
{
  std::error_code error;
  std::filesystem::path path = std::filesystem::absolute(file_name, error);
  if(error)
    path = file_name;

  std::filesystem::path result = std::filesystem::weakly_canonical(path, error);
  if(error)
    return path.lexically_normal();

  return result;
}

shared_library_referencet make_shared_library_reference(
  const std::string &library_file,
  const std::string &goto_binary_file)
{
  const std::filesystem::path library =
    canonical_shared_library_path(library_file);
  const std::filesystem::path directory =
    canonical_shared_library_path(goto_binary_file).parent_path();

  const std::string relative_path =
    library.lexically_relative(directory).generic_string();
  return shared_library_referencet{
    relative_path,
    relative_path.empty() ? library.generic_string() : std::string{}};
}

shared_library_referencest
get_shared_library_references(const symbol_table_baset &symbol_table)
{
  shared_library_referencest result;

  const symbolt *symbol = symbol_table.lookup(SHARED_LIBRARIES_SYMBOL);
  if(symbol == nullptr || !can_cast_expr<string_constantt>(symbol->value))
    return result;

  std::istringstream lines{
    id2string(to_string_constant(symbol->value).value())};
  std::string line;
  while(std::getline(lines, line))
  {
    const std::string::size_type tab = line.find('\t');
    if(tab == std::string::npos)
      result.push_back(shared_library_referencet{line, ""});
    else
    {
      result.push_back(
        shared_library_referencet{line.substr(0, tab), line.substr(tab + 1)});
    }
  }

  return result;
}

void set_shared_library_references(
  symbol_table_baset &symbol_table,
  const shared_library_referencest &references)
{
  symbol_table.remove(SHARED_LIBRARIES_SYMBOL);

  std::set<std::string> seen_absolute, seen_relative;
  std::string text;
  for(const auto &reference : references)
  {
    if(!reference.absolute_path.empty())
    {
      if(!seen_absolute.insert(reference.absolute_path).second)
        continue;
    }
    else if(!reference.relative_path.empty())
    {
      if(!seen_relative.insert(reference.relative_path).second)
        continue;
    }
    text += reference.relative_path + '\t' + reference.absolute_path + '\n';
  }

  if(text.empty())
    return;

  const string_constantt value{text};
  symbolt symbol{SHARED_LIBRARIES_SYMBOL, value.type(), ID_C};
  symbol.base_name = SHARED_LIBRARIES_SYMBOL;
  symbol.pretty_name = SHARED_LIBRARIES_SYMBOL;
  symbol.value = value;
  symbol_table.insert(std::move(symbol));
}

void rebase_shared_library_references(
  shared_library_referencest &references,
  const std::string &from_file,
  const std::string &to_file)
{
  const std::filesystem::path from =
    canonical_shared_library_path(from_file).parent_path();
  const std::filesystem::path to =
    canonical_shared_library_path(to_file).parent_path();
  if(from == to)
    return;

  for(auto &reference : references)
  {
    if(reference.relative_path.empty())
      continue;

    reference.relative_path = (from / reference.relative_path)
                                .lexically_normal()
                                .lexically_relative(to)
                                .generic_string();
  }
}

void rebase_shared_library_references(
  symbol_table_baset &symbol_table,
  const std::string &from_file,
  const std::string &to_file)
{
  shared_library_referencest references =
    get_shared_library_references(symbol_table);
  if(references.empty())
    return;

  rebase_shared_library_references(references, from_file, to_file);
  set_shared_library_references(symbol_table, references);
}
