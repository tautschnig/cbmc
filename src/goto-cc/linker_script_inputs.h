/*******************************************************************\

Module: Input files named in GNU ld linker scripts

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Input files named in GNU ld linker scripts that are used as libraries,
/// such as glibc's `libc.so` and `libm.a`.

#ifndef CPROVER_GOTO_CC_LINKER_SCRIPT_INPUTS_H
#define CPROVER_GOTO_CC_LINKER_SCRIPT_INPUTS_H

#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

/// An input file named in an `INPUT` or `GROUP` command of a linker script.
struct linker_script_inputt
{
  /// The file name as written in the script, or, if \ref is_library is set,
  /// the library name `<name>` of `-l<name>`.
  std::string name;
  /// The script names a library, `-l<name>`, to be searched for as with the
  /// `-l` command-line option.
  bool is_library = false;
  /// The file is listed in a `GROUP` command (and is to be searched
  /// repeatedly with the other files of the group, if it is an archive).
  bool in_group = false;
  /// The file is listed in `AS_NEEDED`: a shared library is only to be linked
  /// if it is needed.
  bool as_needed = false;
};

/// Read the input files that the `INPUT` and `GROUP` commands (including
/// `AS_NEEDED` lists within them) of the GNU ld linker script \p script
/// name, in the order the linker processes them. Other commands, such as
/// `OUTPUT_FORMAT`, are ignored. See the "File Commands" section of the GNU
/// ld manual.
/// \param script: contents of the linker script
/// \return The input files, or an empty optional if \p script is not a
///   linker script with at least one `INPUT` or `GROUP` command.
std::optional<std::vector<linker_script_inputt>>
parse_linker_script_inputs(std::istream &script);

#endif // CPROVER_GOTO_CC_LINKER_SCRIPT_INPUTS_H
