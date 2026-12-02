/*******************************************************************\

Module: Abstract Interpretation

Author: Martin Brain, martin.brain@cs.ox.ac.uk

\*******************************************************************/

/// \file
/// Abstract Interpretation history

#include "ai_history.h"

jsont ai_history_baset::output_json(void) const
{
  std::ostringstream out;
  output(out);
  json_stringt json(out.str());
  return std::move(json);
}

xmlt ai_history_baset::output_xml(void) const
{
  std::ostringstream out;
  output(out);
  xmlt xml("history");
  xml.data = out.str();
  return xml;
}

const ai_history_baset::trace_ptrt ai_history_baset::no_caller_history =
  nullptr;

bool ai_history_baset::should_widen(const ai_history_baset &other) const
{
  // The successors of a goto are its targets and the next instruction, which
  // has a greater location number; so an edge to a location with a number not
  // greater than that of the goto is a backwards jump.
  const locationt &from = current_location();
  return from->is_goto() &&
         other.current_location()->location_number <= from->location_number;
}
