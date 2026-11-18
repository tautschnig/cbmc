/*******************************************************************\

Module: Go front-end: ownership

Author: Kiro

\*******************************************************************/

/// \file
/// Ownership (cprover.Own, Share, Give, Take, and the objects of
/// cprover.LockInvariant): each access of the program to memory that other
/// goroutines may access is checked by rt.CheckAccess.

#ifndef CPROVER_GO_GO_OWNERSHIP_H
#define CPROVER_GO_GO_OWNERSHIP_H

class goto_modelt;

/// If the program uses ownership (the symbol go::$ownership), insert a
/// call of rt.CheckAccess before each instruction of the program's
/// functions (not of the models or the runtime) for each object that it
/// accesses and that other goroutines may access, and declare the field of
/// shadow memory that holds the owners.
void go_ownership(goto_modelt &goto_model);

#endif // CPROVER_GO_GO_OWNERSHIP_H
