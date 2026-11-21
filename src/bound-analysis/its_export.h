/*******************************************************************\

Module: Export of integer transition systems

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Printers of integer transition systems in the input formats of external
/// complexity analysers:
/// - the ARI format of the termCOMP category "Complexity: ITS" (termcomp
///   reference, chapter "Integer Transition Systems"), read by LoAT and
///   KoAT2;
/// - the KoAT format with polynomial costs (KoAT2 README, "Input Format"),
///   read by KoAT2.
///
/// The ARI grammar has no costs; every rule costs 1. A transition with a
/// cost polynomial c other than 1 is exported with a counting gadget
/// (design document koat-loat-reimplementation.md, Sect. 8): the
/// transition sets a fresh counter variable to c - 2 and moves to a fresh
/// location, which counts the variable down to 0 with a self-loop and then
/// moves on to the target. The gadget costs exactly c if c >= 2, and 2
/// otherwise, so asymptotic upper bounds are preserved whenever the cost is
/// at least 1, and lower bounds whenever it is at least 2.
///
/// Variable and location names are made valid identifiers of both formats
/// (letters, digits and underscores, starting with a letter) and unique.

#ifndef CPROVER_BOUND_ANALYSIS_ITS_EXPORT_H
#define CPROVER_BOUND_ANALYSIS_ITS_EXPORT_H

#include <iosfwd>

class itst;

/// Prints \p its in the ARI format.
void output_its_ari(const itst &its, std::ostream &out);

/// Prints \p its in the KoAT format.
void output_its_koat(const itst &its, std::ostream &out);

#endif // CPROVER_BOUND_ANALYSIS_ITS_EXPORT_H
