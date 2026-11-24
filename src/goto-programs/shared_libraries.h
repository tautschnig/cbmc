/*******************************************************************\

Module: Load the shared libraries recorded in goto binaries

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Load the shared libraries recorded in goto binaries
///
/// When goto-cc links an executable or a shared library against a shared
/// library that carries a goto program, it does not copy that goto program
/// into its output. Instead, the output's symbol table records a reference to
/// the shared library, much like an ELF `DT_NEEDED` entry (see
/// shared_library_references.h). Analysis tools resolve these references when
/// reading a goto binary and link the goto programs of the shared libraries
/// (and of the shared libraries they depend on) into the goto model.

#ifndef CPROVER_GOTO_PROGRAMS_SHARED_LIBRARIES_H
#define CPROVER_GOTO_PROGRAMS_SHARED_LIBRARIES_H

#include "shared_library_references.h"

#include <list>
#include <string>

class cmdlinet;
class goto_modelt;
class message_handlert;
class optionst;

// clang-format off
#define OPT_SHARED_LIBRARIES                                                   \
  "(no-load-shared-libraries)"                                                 \
  "(shared-library-path):"

#define HELP_SHARED_LIBRARIES                                                  \
  " {y--no-load-shared-libraries} \t "                                         \
  "do not load the goto programs of the shared libraries that goto binaries "  \
  "were linked against\n"                                                      \
  " {y--shared-library-path} {udir} \t "                                       \
  "search {udir} first for those shared libraries (can be repeated)\n"
// clang-format on

/// Store the shared-library options given on the command line \p cmdline in
/// \p options, for use by \ref link_shared_libraries.
void parse_shared_library_options(const cmdlinet &cmdline, optionst &options);

/// Link the goto programs of the shared libraries recorded in \p goto_model
/// into \p goto_model, followed by those of the shared libraries that these
/// record, breadth first, each library at most once. Definitions in
/// \p goto_model and in libraries loaded earlier take precedence, as with the
/// dynamic linker's symbol interposition. Libraries that are not found, or do
/// not carry a goto program, produce a warning and remain recorded. If
/// \p goto_model has a body for the initialization function, the function is
/// recreated to initialize the libraries' static objects.
/// \param [in,out] goto_model: goto model read from \p goto_binary_file
/// \param goto_binary_file: file name of the goto binary; relative paths of
///   the recorded libraries are relative to its directory
/// \param search_paths: directories to search first, by the file name of
///   each library
/// \param message_handler: message handler
/// \return true on error, false otherwise
bool link_shared_libraries(
  goto_modelt &goto_model,
  const std::string &goto_binary_file,
  const std::list<std::string> &search_paths,
  message_handlert &message_handler);

/// Apply \ref link_shared_libraries to \p goto_model unless \p options
/// (as set by \ref parse_shared_library_options) disable loading. If
/// \p goto_model has neither an entry point nor a body for main, but a shared
/// library defines main, generate the entry point, as goto-cc does when it
/// links an executable (unless a different entry function is configured).
/// \return true on error, false otherwise
bool link_shared_libraries(
  goto_modelt &goto_model,
  const std::string &goto_binary_file,
  const optionst &options,
  message_handlert &message_handler);

#endif // CPROVER_GOTO_PROGRAMS_SHARED_LIBRARIES_H
