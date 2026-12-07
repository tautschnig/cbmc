/*******************************************************************\

Module: Fortran Preprocessing

Author: Kiro

\*******************************************************************/

/// \file
/// C preprocessing of Fortran source, as gfortran does for `.F`, `.F90`
/// and similar files: the system's gcc or clang in traditional mode.

#ifndef CPROVER_FORTRAN_FORTRAN_PREPROCESS_H
#define CPROVER_FORTRAN_FORTRAN_PREPROCESS_H

#include <string>
#include <vector>

class message_handlert;

/// Whether a file needs C preprocessing: compilers preprocess files with
/// an upper-case suffix (`.F`, `.F90`, ...) and `.fpp`; like Flang, we
/// also preprocess files that contain a line starting with `#`, which
/// cannot be Fortran.
bool fortran_needs_preprocessing(
  const std::string &path,
  const std::string &source);

/// The macros that preprocessing predefines, as `NAME=VALUE`: those of
/// gfortran (`__GFORTRAN__`, `__GNUC__`, `__GFC_REAL_16__`, ...), with
/// sizes and byte order from CBMC's target configuration.
std::vector<std::string> fortran_predefined_macros();

/// Run the C preprocessor that CBMC is configured to use (gcc or clang)
/// in traditional mode, which leaves `//` and apostrophes alone, with
/// the macros of fortran_predefined_macros() instead of its own. As for
/// C, macros given with -D and -U, include paths given with -I, files
/// given with --include and the preprocessor options that goto-cc
/// collects apply. The output keeps line markers.
/// \param path: the file name, used if the file exists
/// \param source: the file's contents, used if it does not
/// \param [out] output: the preprocessed source
/// \return true on error
bool fortran_preprocess(
  const std::string &path,
  const std::string &source,
  std::string &output,
  message_handlert &);

#endif // CPROVER_FORTRAN_FORTRAN_PREPROCESS_H
