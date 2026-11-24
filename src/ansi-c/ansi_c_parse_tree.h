/*******************************************************************\

Module:

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/


#ifndef CPROVER_ANSI_C_ANSI_C_PARSE_TREE_H
#define CPROVER_ANSI_C_ANSI_C_PARSE_TREE_H

#include "ansi_c_declaration.h"

#include <list>
#include <set>
#include <string>

class ansi_c_parse_treet
{
public:
  // the declarations
  typedef std::list<ansi_c_declarationt> itemst;
  itemst items;

  /// Symbols that top-level assembler code declares weak, as in
  /// `__asm__(".weak foo");`
  std::set<irep_idt> weak_symbols;

  /// Record the symbols that the `.weak` directives of the top-level
  /// assembler code \p asm_code declare weak.
  void read_toplevel_asm(const std::string &asm_code);

  void swap(ansi_c_parse_treet &other);
  void clear();
  void output(std::ostream &out) const;
};

#endif // CPROVER_ANSI_C_ANSI_C_PARSE_TREE_H
