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
#include "fortran_typecheck.h"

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

  /// Names, in the module map of language_filest, of what the file
  /// provides: `m.mod` for each module m, `a@s.smod` for each submodule s
  /// of module a (as gfortran names its module files), and the base name
  /// of the file for its other program units, if any.
  void modules_provided(std::set<std::string> &modules) override;

  /// The modules that the program units of \p module use, other than
  /// the intrinsic modules of the standard, and for a submodule its
  /// parent, so that they are typechecked first.
  void dependencies(const std::string &module, std::set<std::string> &modules)
    override;

  /// Adds the symbols of the procedures that the file defines, so that
  /// references in other files have their types.
  bool interfaces(
    symbol_table_baset &symbol_table,
    message_handlert &message_handler) override;

  /// Adds `__CPROVER_start`, which initializes the variables with static
  /// storage and calls the main program, if there is one.
  bool generate_support_functions(
    symbol_table_baset &symbol_table,
    message_handlert &message_handler) override;

  bool typecheck(
    symbol_table_baset &symbol_table,
    const std::string &module,
    message_handlert &message_handler) override;

  void show_parse(std::ostream &out, message_handlert &) override;

  bool from_expr(const exprt &expr, std::string &code, const namespacet &ns)
    override;

  bool from_type(const typet &type, std::string &code, const namespacet &ns)
    override;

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

  /// Takes the checks of restrictions on executions from CBMC's
  /// options --bounds-check and --div-by-zero-check; where an option is
  /// not set, as in goto-cc, the check is on.
  void set_language_options(const optionst &, message_handlert &) override;

protected:
  std::unique_ptr<fortran_filet> file;
  std::string parse_path;
  fortran_checkst checks;

  /// The name in the module map that \p unit is typechecked under.
  std::string module_name(const fortran_program_unitt &unit) const;
};

std::unique_ptr<languaget> new_fortran_language();

#endif // CPROVER_FORTRAN_FORTRAN_LANGUAGE_H
