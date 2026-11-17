/*******************************************************************\

Module: Go front-end: accesses of the models of sync and sync/atomic

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// The accesses of the models of sync and sync/atomic for the data-race
/// check of goto-symex's memory model (--data-race-check, see
/// doc/architectural/go-data-races.md).

#ifndef CPROVER_GO_GO_MODEL_ACCESSES_H
#define CPROVER_GO_GO_MODEL_ACCESSES_H

class goto_modelt;

/// For the data-race check of goto-symex's memory model (--data-race-check):
/// mark the instructions of the models of sync and sync/atomic as no
/// accesses of their own (ID_C_no_data_race): their atomic sections
/// synchronise, and the annotations of plain accesses (__CPROVER_race_read
/// and __CPROVER_race_write) model gc's annotations of the real
/// implementations, which are not marked.
void go_mark_model_accesses(goto_modelt &goto_model);

#endif // CPROVER_GO_GO_MODEL_ACCESSES_H
