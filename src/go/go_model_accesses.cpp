/*******************************************************************\

Module: Go front-end: accesses of the models of sync and sync/atomic

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// The accesses of the models of sync and sync/atomic for the data-race
/// check of goto-symex's memory model.

#include "go_model_accesses.h"

#include <util/cprover_prefix.h>

#include <goto-programs/goto_model.h>

/// Whether \p function_id is a function of the models of sync or
/// sync/atomic.
static bool is_sync_model(const irep_idt &function_id)
{
  const std::string id = id2string(function_id);
  return id.rfind("go::sync.", 0) == 0 || id.rfind("go::sync/atomic.", 0) == 0;
}

void go_mark_model_accesses(goto_modelt &goto_model)
{
  for(auto &f : goto_model.goto_functions.function_map)
  {
    if(!is_sync_model(f.first))
      continue;
    for(auto &instruction : f.second.body.instructions)
    {
      if(
        instruction.is_function_call() &&
        instruction.call_function().id() == ID_symbol)
      {
        const irep_idt &callee =
          to_symbol_expr(instruction.call_function()).get_identifier();
        if(
          callee == CPROVER_PREFIX "race_read" || callee == CPROVER_PREFIX
                                                    "race_write")
        {
          continue;
        }
      }
      instruction.source_location_nonconst().set(ID_C_no_data_race, true);
    }
  }
}
