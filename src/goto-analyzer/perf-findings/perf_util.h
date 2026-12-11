/*******************************************************************\

Module: Performance findings: helpers for expressions and instructions

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: helpers for expressions and instructions that the
/// summaries and the detectors share.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_UTIL_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_UTIL_H

#include <goto-programs/goto_program.h>

#include <optional>
#include <string>
#include <vector>

/// \param function: the function operand of a call
/// \return the name of the function called by \p function: the identifier of
///   a symbol, or the identifier of a function pointer variable that is
///   dereferenced (e.g. libxml2's `xmlRealloc`), or empty
irep_idt perf_callee_name(const exprt &function);

/// \param lhs: an lvalue
/// \return the object that \p lhs writes to: \p lhs with member, index and
///   typecast operators stripped
const exprt &perf_lhs_root(const exprt &lhs);

/// \param pointer: a pointer-typed expression
/// \return the syntactic base of \p pointer: the pointer variable or array it
///   is computed from, ignoring offsets
std::optional<irep_idt> perf_pointer_base(const exprt &pointer);

/// \param expr: a pointer-typed expression
/// \return the string literal that \p expr points to, if any
std::optional<std::string> perf_string_literal(const exprt &expr);

/// Collect the dereferenced pointers in the parts of \p expr that are read.
/// \param expr: the expression to search
/// \param [out] dereferences: the pointers that are dereferenced
void perf_collect_dereferences(
  const exprt &expr,
  std::vector<exprt> &dereferences);

/// \param instruction: the instruction
/// \return the expressions that \p instruction reads
std::vector<exprt>
perf_read_expressions(const goto_programt::instructiont &instruction);

/// \param instruction: the instruction
/// \return " (line N)" for the line of \p instruction, or empty
std::string perf_line_of(const goto_programt::instructiont &instruction);

/// \return true if \p source is \p destination advanced by an offset that
///   is not the constant 0 (`b + k`, `&b[k]` for `b` or `&b[0]`): a
///   `memmove` from \p source to \p destination moves the rest of a buffer
///   to its start
bool perf_advanced_pointer(const exprt &destination, const exprt &source);

/// \param instruction: the instruction
/// \param identifier: a symbol
/// \return true if \p instruction reads \p identifier
bool perf_reads(
  const goto_programt::instructiont &instruction,
  const irep_idt &identifier);

/// \param instruction: the instruction
/// \param identifier: a symbol
/// \return true if \p instruction overwrites all of \p identifier
bool perf_kills(
  const goto_programt::instructiont &instruction,
  const irep_idt &identifier);

/// \param expr: an expression
/// \return true if \p expr multiplies a variable by a small constant factor
///   (not an element size) or shifts it left, as capacity doubling does,
///   adds it to itself (`x + x`, `x + (x ? x : c)`, also as a checked
///   addition), or adds a half (or a third, a quarter) of it
///   (`x + (x + 1) / 2`)
bool perf_scales_variable(const exprt &expr);

/// \param call: a function call
/// \param ns: the namespace
/// \return true if the callee does not return: a C library function that
///   ends the process or jumps (`abort`, `exit`, `longjmp`, `__assert_fail`,
///   `err`), or a function declared `noreturn` or `_Noreturn` (the flag on
///   the function type or, as goto-cc records it, on its return type)
bool perf_does_not_return(
  const goto_programt::instructiont &call,
  const namespacet &ns);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_UTIL_H
