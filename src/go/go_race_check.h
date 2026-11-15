/*******************************************************************\

Module: Go front-end: data races

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Data races of Go programs (GoMem §Memory_model), by making conflicting
/// accesses that can be adjacent in some interleaving observable (see
/// doc/architectural/go-data-races.md).

#ifndef CPROVER_GO_GO_RACE_CHECK_H
#define CPROVER_GO_GO_RACE_CHECK_H

class goto_modelt;
class message_handlert;

/// Instrument the Go functions of \p goto_model (after function pointers
/// have been removed) with properties of class "data-race", if the program
/// may start a goroutine.
void go_race_check(goto_modelt &goto_model, message_handlert &message_handler);

/// For the data-race check of goto-symex's memory model (--data-race-check):
/// mark the instructions of the models of sync and sync/atomic as no
/// accesses of their own (ID_C_no_data_race): their atomic sections
/// synchronise, and the annotations of plain accesses (__CPROVER_race_read
/// and __CPROVER_race_write) model gc's annotations of the real
/// implementations, which are not marked.
void go_mark_model_accesses(goto_modelt &goto_model);

#endif // CPROVER_GO_GO_RACE_CHECK_H
