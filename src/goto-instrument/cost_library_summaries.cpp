/*******************************************************************\

Module: Cost summaries of C library functions

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Cost summaries of C library functions
///
/// This file holds the one table of library cost summaries used by
/// `goto-instrument --cost-instrument`. To add a function, add an entry to
/// the table in find_library_cost_summary, choosing a shape from
/// library_cost_shapet (or adding a new shape, which then needs to be
/// implemented in cost_instrument.cpp).
///
/// A function needs an entry if it falls in one of these categories:
/// 1. Its model in src/ansi-c/library has a cost (number of steps counted in
///    its body) that differs from the cost of real implementations, e.g.
///    because it uses the constant-time `__CPROVER_array_copy`,
///    `__CPROVER_array_set` or `__CPROVER_array_replace` intrinsics.
/// 2. It has no model at all, and calls would otherwise be counted as calls
///    of unknown cost.
///
/// Library functions whose models are byte-wise loops (strlen, strcpy,
/// strcmp, memcmp, memchr, bzero, ...) are already faithful up to a constant
/// factor and do not need an entry. The zeroing done by calloc is charged at
/// the allocation (`__CPROVER_allocate(size, 1)`) rather than here.

#include "cost_library_summaries.h"

#include <map>

const library_cost_summaryt *
find_library_cost_summary(const irep_idt &function_id)
{
  using shapet = library_cost_shapet;

  static const std::map<irep_idt, library_cost_summaryt> summaries = {
    // The models copy or set n bytes using O(1) array intrinsics, real
    // implementations take O(n) time.
    {"memcpy", {shapet::LINEAR, {2}, true}},
    {"__builtin_memcpy", {shapet::LINEAR, {2}, true}},
    {"__builtin___memcpy_chk", {shapet::LINEAR, {2}, true}},
    {"memmove", {shapet::LINEAR, {2}, true}},
    {"__builtin_memmove", {shapet::LINEAR, {2}, true}},
    {"__builtin___memmove_chk", {shapet::LINEAR, {2}, true}},
    {"memset", {shapet::LINEAR, {2}, true}},
    {"__builtin_memset", {shapet::LINEAR, {2}, true}},
    {"__builtin___memset_chk", {shapet::LINEAR, {2}, true}},
    // The model copies the old object using __CPROVER_array_copy. The steps of
    // the nested malloc and free calls are still counted in their bodies.
    {"realloc", {shapet::REALLOC_COPY, {0, 1}, true}},
    // The model is a naive O(n*m) loop, glibc's two-way algorithm is O(n+m).
    {"strstr", {shapet::STRING_LENGTHS, {0, 1}, true}},
    // No model: comparison sort and binary search over nmemb elements. The
    // cost of the comparison function is not included.
    {"qsort", {shapet::N_LOG_N, {1}, true}},
    {"bsearch", {shapet::LOGARITHMIC, {2}, true}},
    // No model, unlike their non-builtin variants.
    {"__builtin_strlen", {shapet::STRING_LENGTHS, {0}, true}},
    {"__builtin_memcmp", {shapet::LINEAR, {2}, true}},
  };

  const auto entry = summaries.find(function_id);
  if(entry == summaries.end())
    return nullptr;
  return &entry->second;
}
