/*******************************************************************\

Module:

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

#include "ansi_c_parse_tree.h"

#include <ostream>

void ansi_c_parse_treet::swap(ansi_c_parse_treet &ansi_c_parse_tree)
{
  ansi_c_parse_tree.items.swap(items);
  ansi_c_parse_tree.gnu_indirect_functions.swap(gnu_indirect_functions);
}

void ansi_c_parse_treet::clear()
{
  items.clear();
  gnu_indirect_functions.clear();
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
  // Statements are separated by new lines or semicolons. The GNU assembler
  // accepts `.type name, %gnu_indirect_function` with `%`, `@`, `#` or
  // quotes around the type (which one depends on the target), or STT_GNU_IFUNC.
  std::size_t begin = 0;
  while(begin <= asm_code.size())
  {
    std::size_t end = asm_code.find_first_of("\n;", begin);
    if(end == std::string::npos)
      end = asm_code.size();

    const std::string statement = strip(asm_code.substr(begin, end - begin));
    begin = end + 1;

    if(statement.rfind(".type", 0) != 0)
      continue;

    const auto comma = statement.find(',');
    if(comma == std::string::npos)
      continue;

    const std::string name = strip(statement.substr(5, comma - 5));
    std::string type = strip(statement.substr(comma + 1));
    if(!type.empty() && (type[0] == '%' || type[0] == '@' || type[0] == '#'))
      type.erase(0, 1);
    if(type.size() >= 2 && type.front() == '"' && type.back() == '"')
      type = type.substr(1, type.size() - 2);

    if(
      !name.empty() && name.find_first_of(" \t") == std::string::npos &&
      (type == "gnu_indirect_function" || type == "STT_GNU_IFUNC"))
    {
      gnu_indirect_functions.insert(name);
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
