/*******************************************************************\

Module: Fortran Language

Author: Kiro

\*******************************************************************/

/// \file
/// Fortran front-end: languaget interface.

#ifndef CPROVER_FORTRAN_FORTRAN_LANGUAGE_H
#define CPROVER_FORTRAN_FORTRAN_LANGUAGE_H

#include <langapi/language.h>

#include "fortran_parse_tree.h"

#include <memory>

class fortran_languaget : public languaget
{
public:
  /// Runs the C preprocessor on files that need it (see
  /// fortran_needs_preprocessing) and copies other files unchanged.
  bool preprocess(
    std::istream &instream,
    const std::string &path,
    std::ostream &outstream,
    message_handlert &message_handler) override;

  /// Preprocesses as preprocess() does, then splits the source into
  /// statements and parses them.
  bool parse(
    std::istream &instream,
    const std::string &path,
    message_handlert &message_handler) override;

  bool generate_support_functions(
    symbol_table_baset &symbol_table,
    message_handlert &message_handler) override;

  bool typecheck(
    symbol_table_baset &symbol_table,
    const std::string &module,
    message_handlert &message_handler) override;

  void show_parse(std::ostream &out, message_handlert &) override;

  bool to_expr(
    const std::string &code,
    const std::string &module,
    exprt &expr,
    const namespacet &ns,
    message_handlert &message_handler) override;

  std::unique_ptr<languaget> new_language() override
  {
    return std::make_unique<fortran_languaget>();
  }

  std::string id() const override
  {
    return "fortran";
  }

  std::string description() const override
  {
    return "Fortran";
  }

  /// File name suffixes of fixed-form and free-form source; upper-case
  /// ones and `.fpp` are run through the C preprocessor first.
  std::set<std::string> extensions() const override
  {
    return {"f",   "for", "ftn", "f77", "fpp", "f90", "f95", "f03",
            "f08", "f18", "f23", "F",   "FOR", "FTN", "F77", "FPP",
            "F90", "F95", "F03", "F08", "F18", "F23"};
  }

protected:
  std::unique_ptr<fortran_filet> file;
};

std::unique_ptr<languaget> new_fortran_language();

#endif // CPROVER_FORTRAN_FORTRAN_LANGUAGE_H
