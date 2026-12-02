/*******************************************************************\

Module: Static data-race freedom analysis

Author: Kiro

\*******************************************************************/

/// \file
/// A static analysis that proves the absence of data races (SV-COMP's
/// no-data-race: no two concurrent accesses of one memory location, one of
/// them a write, unless both are atomic), or answers "unknown". It runs on
/// the GOTO program as the front end makes it, before inline assembly is
/// removed and before CBMC's C library is linked (CBMC's models of the
/// library are not used: calls of C library functions use the summaries
/// of static_race_library.h). The design follows the digests of Schwarz
/// and Erhard (arXiv 2511.11055): must-locksets, thread ids with
/// uniqueness (creation histories), threads not yet created, and
/// must-joined threads, over a flow-insensitive points-to analysis whose
/// targets carry byte offsets. See doc/architectural/static-race-prepass.md
/// (design, soundness argument, assumptions).

#ifndef CPROVER_GOTO_INSTRUMENT_STATIC_RACE_ANALYSIS_H
#define CPROVER_GOTO_INSTRUMENT_STATIC_RACE_ANALYSIS_H

#include <cstddef>
#include <string>
#include <vector>

class goto_modelt;
class message_handlert;

/// The answer of the static data-race analysis.
struct static_race_resultt
{
  /// whether the program is race-free (else "unknown": a race may exist)
  bool race_free = false;
  /// why race freedom is not proved: the accesses or constructs that the
  /// analysis cannot resolve, and the pairs of accesses that it cannot
  /// show to be ordered or protected (none if race_free)
  std::vector<std::string> reasons;
};

/// Analyse \p goto_model (as the front end produced it, before remove_asm
/// and link_to_library) from its entry point. Prints a summary and the
/// reasons why race freedom is not proved as status messages (all of them
/// at debug verbosity).
static_race_resultt static_race_analysis(
  const goto_modelt &goto_model,
  message_handlert &message_handler);

#endif // CPROVER_GOTO_INSTRUMENT_STATIC_RACE_ANALYSIS_H
