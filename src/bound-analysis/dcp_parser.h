/*******************************************************************\

Module: Textual format for difference constraint programs

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// A small textual format for difference constraint programs, used to write
/// test cases from the literature compactly and for debugging.
///
/// The format is line based. `#` starts a comment that extends to the end of
/// the line. Each non-empty line is one of:
///
///     var x y z           # declares variables
///     const n m           # declares symbolic constants
///     entry lb            # sets the entry location
///     exit le             # sets the exit location
///     t1: l1 -> l2 { x' <= x - 1, y' <= n, z' <= 0 + 1, i' <= i + c }
///
/// A transition line declares a transition with a unique name, its source
/// and target locations (created on first use) and a possibly empty list of
/// difference constraints `x' <= rhs`. The right-hand side is an atom (a
/// declared variable or symbolic constant, or a natural-number literal),
/// followed by integer terms `+ k` or `- k`, or by a single symbolic
/// increment `+ s` with s a declared symbolic constant ([T] Def. 44).
/// Names consist of letters, digits, `_`, `@` and `.`, and do not start with
/// a digit; a name may also be any text in square brackets, such as
/// `[e-k]`, to mirror the notation of [T].

#ifndef CPROVER_BOUND_ANALYSIS_DCP_PARSER_H
#define CPROVER_BOUND_ANALYSIS_DCP_PARSER_H

#include "dcp.h"

#include <iosfwd>
#include <optional>
#include <string>

class message_handlert;

/// Parses a DCP in the format described in the file documentation.
/// \param in: the input
/// \param message_handler: receives error messages (with line numbers)
/// \return the DCP, or an empty optional if the input is malformed
std::optional<dcpt>
parse_dcp(std::istream &in, message_handlert &message_handler);

/// Parses a DCP from a string; see the other overload.
std::optional<dcpt>
parse_dcp(const std::string &text, message_handlert &message_handler);

#endif // CPROVER_BOUND_ANALYSIS_DCP_PARSER_H
