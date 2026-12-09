/*******************************************************************\

Module: Shared libraries recorded in goto binaries

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Shared libraries recorded in goto binaries
///
/// When goto-cc links an executable or a shared library against a shared
/// library that carries a goto program, it does not copy that goto program
/// into its output. Instead, the output's symbol table records a reference to
/// the shared library, much like an ELF `DT_NEEDED` entry. This file provides
/// the record; shared_libraries.h resolves it.

#ifndef CPROVER_GOTO_PROGRAMS_SHARED_LIBRARY_REFERENCES_H
#define CPROVER_GOTO_PROGRAMS_SHARED_LIBRARY_REFERENCES_H

#include <util/cprover_prefix.h>

#include <filesystem>
#include <string>
#include <vector>

class symbol_table_baset;

/// Name of the symbol that records the shared libraries a goto binary was
/// linked against. Its value is a string constant with one line per shared
/// library; each line holds the relative path, a tab character, and the
/// absolute path of the library, which is usually empty (see
/// \ref shared_library_referencet).
#define SHARED_LIBRARIES_SYMBOL CPROVER_PREFIX "shared_libraries"

/// A shared library that a goto binary was linked against.
struct shared_library_referencet
{
  /// Path of the library relative to the directory containing the goto binary
  /// that records the reference. Empty if no relative path exists.
  std::string relative_path;

  /// Absolute path of the library when the reference was recorded, if it has
  /// no relative path (as for a library on another drive on Windows), else
  /// empty. goto binaries written by earlier versions record it always.
  std::string absolute_path;
};

using shared_library_referencest = std::vector<shared_library_referencet>;

/// Make \p file_name absolute and resolve symbolic links in the part of the
/// path that exists, as references to shared libraries do.
std::filesystem::path
canonical_shared_library_path(const std::string &file_name);

/// Create a reference to the shared library \p library_file for a goto binary
/// that is written to \p goto_binary_file. Symbolic links in either path are
/// resolved, so that the reference names the file that the native toolchain
/// would load. The reference holds the path of the library relative to the
/// directory of \p goto_binary_file, and its absolute path only if there is
/// no such relative path: absolute paths name the directories of the build,
/// which the output should not depend on (and which, for example, rpm's
/// check-buildroot rejects in installed files).
shared_library_referencet make_shared_library_reference(
  const std::string &library_file,
  const std::string &goto_binary_file);

/// Get the shared libraries recorded in \p symbol_table, in the order in which
/// they were recorded.
shared_library_referencest
get_shared_library_references(const symbol_table_baset &symbol_table);

/// Replace the shared libraries recorded in \p symbol_table by \p references.
/// References that name a library already present are dropped: by absolute
/// path if they have one, else by relative path (all relative paths are
/// relative to the same directory). An empty list removes the record.
void set_shared_library_references(
  symbol_table_baset &symbol_table,
  const shared_library_referencest &references);

/// Make the relative paths of \p references, which are relative to the
/// directory containing \p from_file, relative to the directory containing
/// \p to_file instead.
void rebase_shared_library_references(
  shared_library_referencest &references,
  const std::string &from_file,
  const std::string &to_file);

/// Make the relative paths of the shared libraries recorded in
/// \p symbol_table, which are relative to the directory containing
/// \p from_file, relative to the directory containing \p to_file instead.
/// Tools that read a goto binary from \p from_file and write it to \p to_file
/// use this, so that the record still names the same files.
void rebase_shared_library_references(
  symbol_table_baset &symbol_table,
  const std::string &from_file,
  const std::string &to_file);

#endif // CPROVER_GOTO_PROGRAMS_SHARED_LIBRARY_REFERENCES_H
