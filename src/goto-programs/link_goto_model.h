/*******************************************************************\

Module: Read Goto Programs

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

/// \file
/// Read Goto Programs

#ifndef CPROVER_GOTO_PROGRAMS_LINK_GOTO_MODEL_H
#define CPROVER_GOTO_PROGRAMS_LINK_GOTO_MODEL_H

#include <util/replace_symbol.h>

class goto_modelt;
class message_handlert;

/// Link goto model \p src into goto model \p dest, invalidating \p src in this
/// process. Linking may require updates to object types contained in \p dest,
/// which need to be applied using \ref finalize_linking.
/// \return nullopt if linking fails, else a (possibly empty) collection of
///   replacements to be applied.
[[nodiscard]] std::optional<replace_symbolt::expr_mapt>
link_goto_model(goto_modelt &dest, goto_modelt &&src, message_handlert &);

/// Apply \p type_updates to \p dest, where \p type_updates were constructed
/// from one or more calls to \p link_goto_model, and apply aliases (see
/// \ref apply_aliases).
void finalize_linking(
  goto_modelt &dest,
  const replace_symbolt::expr_mapt &type_updates);

/// Replace each reference to an alias, a function or object declared using
/// GCC's `__attribute__((alias("target")))`, in the goto functions and in the
/// values of the symbols of \p goto_model by a reference to the function or
/// object that the alias names. Within a translation unit, the C front end
/// already does so; references in other translation units are replaced once
/// linking is complete, as a definition may take the place of a weak alias.
/// \param [in,out] goto_model: goto model to update
void apply_aliases(goto_modelt &goto_model);

#endif // CPROVER_GOTO_PROGRAMS_LINK_GOTO_MODEL_H
