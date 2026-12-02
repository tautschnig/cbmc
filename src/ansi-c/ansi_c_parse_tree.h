/*******************************************************************\

Module:

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/


#ifndef CPROVER_ANSI_C_ANSI_C_PARSE_TREE_H
#define CPROVER_ANSI_C_ANSI_C_PARSE_TREE_H

#include <util/cprover_prefix.h>

#include "ansi_c_declaration.h"

#include <list>

/// The prefix of the symbols with which the C front end records the
/// constructs that it does not translate (ansi_c_parse_treet::dropped),
/// for analyses that must not miss their effects (the static data-race
/// analysis, src/goto-instrument/static_race_analysis.h).
#define CPROVER_DROPPED_CONSTRUCT_PREFIX CPROVER_PREFIX "dropped_construct::"

class ansi_c_parse_treet
{
public:
  // the declarations
  typedef std::list<ansi_c_declarationt> itemst;
  itemst items;

  /// The constructs that the parser drops (an identifier, a description
  /// and the first place): attributes it does not implement whose effect
  /// is code (cleanup) or calls from outside (interrupt), file-scope
  /// assembly, pragmas that change the program (OpenMP). The type checker
  /// records each as a symbol CPROVER_DROPPED_CONSTRUCT_PREFIX + identifier.
  struct droppedt
  {
    std::string id;
    std::string description;
    source_locationt location;
  };
  std::list<droppedt> dropped;

  void swap(ansi_c_parse_treet &other);
  void clear();
  void output(std::ostream &out) const;
};

#endif // CPROVER_ANSI_C_ANSI_C_PARSE_TREE_H
