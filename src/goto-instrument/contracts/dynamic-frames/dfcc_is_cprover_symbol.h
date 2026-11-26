/*******************************************************************\

Module: Dynamic frame condition checking

Author: Remi Delmas, delmasrd@amazon.com

Date: March 2023

\*******************************************************************/

/// \file

#ifndef CPROVER_GOTO_INSTRUMENT_CONTRACTS_DYNAMIC_FRAMES_DFCC_IS_CPROVER_SYMBOL_H
#define CPROVER_GOTO_INSTRUMENT_CONTRACTS_DYNAMIC_FRAMES_DFCC_IS_CPROVER_SYMBOL_H

#include <util/irep.h>

/// Returns `true` iff id is one of the known CPROVER functions or starts with
/// `__VERIFIER` (but not `__VERIFIER_atomic_`) or `nondet`.
bool dfcc_is_cprover_function_symbol(const irep_idt &id);

/// Returns true iff \p id is a function or a global of the runtime of
/// --thread-modular (src/ansi-c/library/thread_modular.c, and the functions
/// that the pass generates), whose state is the runtime's own. The loop
/// assigns inference does not count the writes of its functions (but for
/// those of its havoc functions), which DFCC still checks against the write
/// sets, and does not take its globals for targets or aliases.
bool dfcc_is_thread_modular_runtime_symbol(const irep_idt &id);

/// Returns `true` iff the symbol is one of the known CPROVER static
/// instrumentation variables or ends with `$object` and represents an
/// auto-generated object following a pointer dereference.
bool dfcc_is_cprover_static_symbol(const irep_idt &id);

/// Make \p id a static symbol that DFCC treats as it treats CPROVER's own
/// (see dfcc_is_cprover_static_symbol): ghost state of a front-end's
/// runtime, such as the panic state of a Go goroutine, which assignments
/// may update whatever the write set.
void dfcc_add_ghost_static_symbol(const irep_idt &id);

/// Make \p id, a CPROVER static symbol of a runtime's state that the
/// program's loops change, such as the count of the threads that the
/// runtime of --thread-modular started and has not joined, a target of
/// the loops whose writes the loop assigns inference finds (see
/// dfcc_is_loop_target_symbol): their contracts havoc it.
void dfcc_add_loop_target_symbol(const irep_idt &id);

/// Returns `true` iff \p id is a symbol of dfcc_add_loop_target_symbol.
bool dfcc_is_loop_target_symbol(const irep_idt &id);

/// Returns `true` iff the symbol is one of the CPROVER pointer predicates
bool dfcc_is_cprover_pointer_predicate(const irep_idt &id);

#endif
