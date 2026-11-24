/*******************************************************************\

Module:

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

#include "ansi_c_parse_tree.h"

#include <ostream>

void ansi_c_parse_treet::swap(ansi_c_parse_treet &ansi_c_parse_tree)
{
  ansi_c_parse_tree.items.swap(items);
  ansi_c_parse_tree.weak_symbols.swap(weak_symbols);
}

void ansi_c_parse_treet::clear()
{
  items.clear();
  weak_symbols.clear();
}

/// Remove leading and trailing white space from \p s.
static std::string strip(const std::string &s)
{
  const auto begin = s.find_first_not_of(" \t\r");
  if(begin == std::string::npos)
    return {};
  const auto end = s.find_last_not_of(" \t\r");
  return s.substr(begin, end - begin + 1);
}

void ansi_c_parse_treet::read_toplevel_asm(const std::string &asm_code)
{
  // Statements are separated by new lines or semicolons. The GNU assembler's
  // `.weak name, ...` makes each of the symbols weak (and creates it if
  // needed); names may be quoted.
  std::size_t begin = 0;
  while(begin <= asm_code.size())
  {
    std::size_t end = asm_code.find_first_of("\n;", begin);
    if(end == std::string::npos)
      end = asm_code.size();

    const std::string statement = strip(asm_code.substr(begin, end - begin));
    begin = end + 1;

    if(
      statement.rfind(".weak", 0) != 0 || statement.size() <= 5 ||
      (statement[5] != ' ' && statement[5] != '\t'))
    {
      continue;
    }

    std::size_t name_begin = 5;
    while(name_begin <= statement.size())
    {
      std::size_t comma = statement.find(',', name_begin);
      if(comma == std::string::npos)
        comma = statement.size();

      std::string name =
        strip(statement.substr(name_begin, comma - name_begin));
      name_begin = comma + 1;

      if(name.size() >= 2 && name.front() == '"' && name.back() == '"')
        name = name.substr(1, name.size() - 2);

      if(!name.empty() && name.find_first_of(" \t\"") == std::string::npos)
        weak_symbols.insert(name);
    }
  }
}

void ansi_c_parse_treet::output(std::ostream &out) const
{
  for(const auto &item : items)
  {
    item.output(out);
    out << "\n";
  }
}
