/*******************************************************************\

Module: Performance findings: memory overhead per item in JVM collections

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: J-M, the memory overhead per item of JVM
/// collections (with `--perf-jm` or `--perf-jm-only`).
///
/// Mitchell and Sevitsky (OOPSLA 2007) show that the per-element costs of
/// JVM collections (headers, pointers, entries, boxed values, and the fixed
/// cost of a small collection nested per element) do not amortise: they
/// bound the share of the heap that is data however many items there are.
/// The rules below find such shapes in a JVM model lowered by perf_jvm_lower
/// (perf_jvm.h), at a site that is executed once per item:
/// - `box`: a boxed number (`Integer.valueOf`, `Long.valueOf`, ...) stored as
///   an element, key or value of a collection, unless the value is provably
///   one of the cached boxes of -128 to 127 (a constant, a byte, a value
///   bounded by a constant below 128 or by the runtime's Java release);
/// - `nested`: a collection created per key of a map (`Map<K, Set<V>>` built
///   by `computeIfAbsent(k, ...).add(v)` or by putting a new collection),
///   whose fixed cost becomes a cost per value when the inner collections
///   stay small;
/// - `tuple`: a collection used as a key of fixed arity (`Arrays.asList(a,
///   b)`, `List.of(a, b, c)`, a new ArrayList filled with a constant number
///   of items) where a class with fields would do;
/// - `linked-list`: a `LinkedList` whose only operations are appends and
///   iteration (a node per element against a slot of an `ArrayList`);
/// - `per-object`: a collection allocated with its default capacity in the
///   constructor of a class that is instantiated per item (in a loop whose
///   iterations each keep one object: a collection insertion, an array
///   store, a field of an object of the same iteration, a call that may keep
///   it), and filled only by the constructor (a few entries) or not at all;
/// - `number-text`: a number formatted as a String (`String.valueOf(int)`,
///   `Long.toString`, a concatenation of one number, `UUID.toString()`)
///   stored in a collection.
/// Insertions whose keys and values are all constants (literals, boxes of
/// constants, constants formatted as text) fill constant tables, not items
/// of the input: box and number-text do not report them. The other box and
/// number-text sites of one function that store into the same collection,
/// in one loop or outside loops, are reported once, with the number of
/// sites.
/// A finding in a loop whose exit compares with a count read by
/// `readUnsignedShort` (or `readUnsignedByte`) states that the loop holds at
/// most 65,535 (255) items and the bytes that saves at most.
/// The bytes per item that each fix saves are those of OpenJDK 21 on a
/// 64-bit VM with compressed references and class pointers and 8-byte
/// alignment, measured with JOL 0.17 (`GraphLayout`, one million items; the
/// measurement program and its output are in the perf-analysis documents,
/// `spikes/mem-jvm-data/`).
///
/// The candidates are found on the whole model; the detectors
/// (perf_detectort) report those whose site is in a loop, gated by the
/// loop's trip count, and perf_findings reports those executed once per call
/// of an exported method into a collection stored in a field. Their score
/// is the saving per item times a weight for the evidence of many items
/// (perf_jvm_memory_score).

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_JVM_MEMORY_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_JVM_MEMORY_H

#include <goto-programs/goto_program.h>

#include "perf_findings.h"

#include <map>
#include <set>
#include <vector>

class goto_modelt;

/// A J-M candidate: a site that stores an item (or allocates a small object)
/// and the finding it gives when the site is executed once per item.
struct perf_jm_candidatet
{
  /// The function and the instruction.
  irep_idt function;
  goto_programt::const_targett site;
  /// True if the site is in a loop of its function.
  bool in_loop = false;
  /// True if the function is public or protected.
  bool exported = false;
  /// True if the collection (or object) is a field or static field of a
  /// longer-lived object (only then is a site that is executed once per call
  /// of an exported method reported).
  bool field = false;
  /// The finding: class J-M, the rule as pattern, the cost and fix texts,
  /// notes, and `details` with the bytes per item; without the loop, the
  /// size gating and the score.
  perf_findingt record;
};

/// The J-M candidates of a lowered JVM model.
/// \param goto_model: the model, after perf_jvm_lower
/// \param exported: the public and protected methods (perf_jvm_lower)
/// \param recall: also report, with low confidence, linked lists and
///   per-object collections that are passed out of the code that is
///   analysed (callers may use them otherwise), and boxed element types
///   declared by a field whose items are not boxed at the site
/// \return the candidates, by function
std::map<irep_idt, std::vector<perf_jm_candidatet>> perf_jvm_memory_candidates(
  const goto_modelt &goto_model,
  const std::set<irep_idt> &exported,
  bool recall);

/// Set the score of \p finding, a J-M finding, from the bytes per item that
/// its fix saves and the evidence of many items: 3 for a loop with a trip
/// count that grows with the input, 2 for a loop of unknown trip count (or
/// without the size gating), 1 for a site executed once per call of an
/// exported method, 0.5 for a small loop; halved if the collection is a
/// local that no field holds: one that does not outlive the function, or
/// that is returned to callers or passed to callees that do not store it
/// (such a finding is of unknown size at most). The weight and the score
/// are added to the finding's details.
void perf_jvm_memory_score(perf_findingt &finding);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_JVM_MEMORY_H
