/*******************************************************************\

Module: The static data-race analysis as a pre-pass of the data-race
        check

Author: Kiro

\*******************************************************************/

/// \file
/// cbmc's --static-race-check: the static data-race analysis
/// (static_race_analysis.h) runs before the data-race check
/// (--data-race-check). A proof of race freedom discharges the data-race
/// properties: their instrumentation is skipped (the memory model's
/// check, or, with --thread-modular, race mode, which falls back to the
/// normal modular mode), and the proof is reported as one successful
/// property. Every other property is verified as without
/// --data-race-check; if there is none, verification ends after the
/// analysis. Without a proof, nothing changes. See
/// doc/architectural/static-race-prepass.md.

#ifndef CPROVER_GOTO_INSTRUMENT_STATIC_RACE_PREPASS_H
#define CPROVER_GOTO_INSTRUMENT_STATIC_RACE_PREPASS_H

#include <util/irep.h>

class goto_modelt;
class message_handlert;
class optionst;

/// The property that reports a proof of the static analysis.
#define STATIC_RACE_PROPERTY_ID "static-race.1"

/// Run the analysis on \p goto_model (before remove_asm and
/// link_to_library), if \p options says --static-race-check and neither
/// --no-assumptions nor --nondet-static (which change the semantics of the
/// program after the analysis; a warning says so). On a proof,
/// set the options: data-race-check and thread-modular-race-check off,
/// static-race-proved on, and, if the program has no other property
/// (static_race_other_properties), static-race-only on and the
/// instrumentation that only serves other properties (--thread-modular,
/// the candidate invariants) off.
void static_race_prepass(
  const goto_modelt &goto_model,
  optionst &options,
  message_handlert &message_handler);

/// Whether cbmc with \p options would check properties of \p goto_model
/// (before link_to_library) other than data races: assertions of the
/// program that the options keep, checks of goto_check_c (options
/// *-check, --error-label, the program's check pragmas), the properties of
/// calls through function pointers, contracts, lock invariants, malloc's
/// failure assertions, and the properties of programs in languages other
/// than C; also if the user selects properties (--property) or asks for a
/// witness (--graphml-witness). Also the properties that are not in the
/// model yet: with built-in assertions (the default), the assertions of
/// CBMC's library models, and with unwinding assertions (the default),
/// those; no property that cbmc would check is skipped.
bool static_race_other_properties(
  const goto_modelt &goto_model,
  const optionst &options);

/// Add the property STATIC_RACE_PROPERTY_ID, "no data race (static
/// analysis)", an assertion of true at the start of the entry point.
void add_static_race_property(goto_modelt &goto_model);

#endif // CPROVER_GOTO_INSTRUMENT_STATIC_RACE_PREPASS_H
