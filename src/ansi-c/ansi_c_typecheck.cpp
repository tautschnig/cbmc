/*******************************************************************\

Module: ANSI-C Language Type Checking

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

/// \file
/// ANSI-C Language Type Checking

#include "ansi_c_typecheck.h"

#include <util/symbol_table.h>

#include "ansi_c_parse_tree.h"

void ansi_c_typecheckt::typecheck()
{
  start_typecheck_code();

  asm_indirect_functions = parse_tree.gnu_indirect_functions;

  for(auto &item : parse_tree.items)
    typecheck_declaration(item);

  typecheck_indirect_functions();

  // `.weak` directives in top-level assembler code; the GNU assembler would
  // also make a static symbol a weak global one, which is not modelled
  for(const irep_idt &name : parse_tree.weak_symbols)
  {
    symbolt *symbol = symbol_table.get_writeable(name);
    if(symbol != nullptr && !symbol->is_type && !symbol->is_file_local)
      symbol->is_weak = true;
  }
}

bool ansi_c_typecheck(
  ansi_c_parse_treet &ansi_c_parse_tree,
  symbol_table_baset &symbol_table,
  const std::string &module,
  message_handlert &message_handler)
{
  ansi_c_typecheckt ansi_c_typecheck(
    ansi_c_parse_tree, symbol_table, module, message_handler);
  return ansi_c_typecheck.typecheck_main();
}

bool ansi_c_typecheck(
  exprt &expr,
  message_handlert &message_handler,
  const namespacet &ns)
{
  const unsigned errors_before=
    message_handler.get_message_count(messaget::M_ERROR);

  symbol_tablet symbol_table;
  ansi_c_parse_treet ansi_c_parse_tree;

  ansi_c_typecheckt ansi_c_typecheck(
    ansi_c_parse_tree, symbol_table,
    ns.get_symbol_table(), "", message_handler);

  try
  {
    ansi_c_typecheck.typecheck_expr(expr);
  }

  catch(int)
  {
    ansi_c_typecheck.error();
  }

  catch(const char *e)
  {
    ansi_c_typecheck.error() << e << messaget::eom;
  }

  catch(const std::string &e)
  {
    ansi_c_typecheck.error() << e << messaget::eom;
  }

  catch(const invalid_source_file_exceptiont &e)
  {
    ansi_c_typecheck.error().source_location = e.get_source_location();
    ansi_c_typecheck.error() << e.reason() << messaget::eom;
  }

  return message_handler.get_message_count(messaget::M_ERROR)!=errors_before;
}
