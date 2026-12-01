/*******************************************************************\

Module: Performance findings: exported functions of an ELF file

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: the functions that the ELF file a goto program is
/// read from exports. goto-cc records no symbol visibility in the goto
/// program, but it keeps the goto program in a section of the native
/// object or shared library, whose symbol tables say which functions other
/// code can call: in a shared object, the defined functions of `.dynsym`
/// with global or weak binding and default or protected visibility; in a
/// relocatable object, the same in `.symtab` (hidden visibility, from
/// `-fvisibility=hidden`, attributes or pragmas, is in `st_other`).

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_VISIBILITY_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_VISIBILITY_H

#include <util/irep.h>

#include <optional>
#include <set>
#include <string>

/// The functions an ELF file exports.
struct perf_exported_functionst
{
  /// The symbol table they are from: `.dynsym` or `.symtab`.
  std::string table;
  std::set<irep_idt> functions;
};

/// \param file: a file name
/// \return the functions that \p file exports, if it is a little-endian
///   ELF shared object (with `.dynsym`) or relocatable object (with
///   `.symtab`); nothing for other files (goto binaries, archives,
///   executables without dynamic symbols)
std::optional<perf_exported_functionst>
perf_read_exported_functions(const std::string &file);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_VISIBILITY_H
