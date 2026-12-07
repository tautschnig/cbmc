/*******************************************************************\

Module: Fortran Source Form

Author: Kiro

\*******************************************************************/

/// \file
/// Source-form processing (F2023 6.3, 6.4): splits fixed-form or
/// free-form source into statements and normalises their characters,
/// so that the parser need not know about columns, continuation lines,
/// comments or INCLUDE lines.

#ifndef CPROVER_FORTRAN_FORTRAN_SOURCE_H
#define CPROVER_FORTRAN_FORTRAN_SOURCE_H

#include <util/exception_utils.h>
#include <util/source_location.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

enum class fortran_source_formt
{
  FIXED,
  FREE
};

/// The source form that compilers infer from a file name: `.f`, `.for`,
/// `.ftn`, `.f77`, `.fpp` (and their upper-case variants) are fixed form,
/// all other suffixes free form. The standard leaves the choice to the
/// processor (F2023 6.3.1).
fortran_source_formt fortran_source_form_from_path(const std::string &path);

/// A position in a source file.
struct fortran_positiont
{
  /// index into fortran_prescan_resultt::files
  std::uint32_t file = 0;
  std::uint32_t line = 0;
  std::uint32_t column = 0;
};

/// One statement after source-form processing.
///
/// Outside character context, letters are in lower case; in fixed form
/// all blanks are removed (F2023 6.3.3.1p2), in free form each run of
/// blanks becomes one blank. Character literals and Hollerith constants
/// are kept exactly as written, including blanks and, where a fixed-form
/// literal continues on the next line, the blanks up to column 72.
struct fortran_source_statementt
{
  /// statement label without blanks, empty if none
  std::string label;
  std::string text;
  /// the source position of each character of text
  std::vector<fortran_positiont> positions;
  /// [begin, end) offsets of Hollerith constants `nHc...` in text
  std::vector<std::pair<std::size_t, std::size_t>> holleriths;
  /// position of the first character of the statement
  fortran_positiont start;
  /// the source form of the file the statement comes from
  fortran_source_formt form = fortran_source_formt::FIXED;

  bool is_hollerith_start(std::size_t offset, std::size_t &end) const;
};

struct fortran_prescan_resultt
{
  std::vector<std::string> files;
  /// the working directory when the files were read, which relative
  /// file names are relative to
  std::string working_directory;
  std::vector<fortran_source_statementt> statements;
  /// warnings for constructs that compilers accept but the standard
  /// does not, with their positions
  std::vector<std::pair<fortran_positiont, std::string>> warnings;

  source_locationt location(const fortran_positiont &) const;
};

/// Source text that violates the rules of the source form, for example
/// an unterminated character literal.
class fortran_source_errort : public invalid_source_file_exceptiont
{
public:
  fortran_source_errort(
    const source_locationt &location,
    const std::string &message)
    : invalid_source_file_exceptiont(message, location)
  {
  }
};

/// Reads an INCLUDE'd file (F2023 6.4): given the name as written and the
/// including file, returns the file's path and contents, or nothing if
/// it cannot be found.
using fortran_include_loadert =
  std::function<std::optional<std::pair<std::string, std::string>>(
    const std::string &name,
    const std::string &including_file)>;

/// Split source text into statements.
/// \param text: the contents of the file
/// \param path: the file name, used in source locations
/// \param form: the source form
/// \param load_include: resolves INCLUDE lines; if empty, INCLUDE lines
///   are an error
/// \return the statements of the file, with INCLUDE lines replaced by the
///   statements of the included files
/// \throws fortran_source_errort on malformed source
fortran_prescan_resultt fortran_prescan(
  const std::string &text,
  const std::string &path,
  fortran_source_formt form,
  const fortran_include_loadert &load_include = {});

#endif // CPROVER_FORTRAN_FORTRAN_SOURCE_H
