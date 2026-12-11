/*******************************************************************\

Module: Performance findings: tests of caches and lazy initialisation

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: tests of caches and of lazily initialised
/// objects.
///
/// A cache test is a conditional jump whose condition reads a pointer, a
/// flag or a key, such that on one edge (the hit) the object is present
/// (the pointer or flag is not zero, or the key compares equal) and the
/// code on the other edge (the miss), and only there, fills what the
/// condition read:
///
/// - it assigns a non-local lvalue that the condition reads
///   (`if(zone->component) return; ... zone->component = c;`, a static
///   `init` flag), also as the result of a call;
/// - it passes the address of such an lvalue, or the object whose member
///   the condition reads, to a function
///   (`if(!lang->strings) cups_message_load(lang);`);
/// - the condition reads a local variable that holds the result of a
///   lookup, and the miss side passes the lookup's container to another
///   function (`tree = g_hash_table_lookup(cached_trees, name); if(tree)
///   return tree; ... g_hash_table_insert(cached_trees, ...)`), or assigns
///   a member of the object it found (`plugin->module = module`);
/// - the condition tests the result of a comparison of keys (strcmp,
///   strncmp, strcasecmp, memcmp, g_strcmp0 against zero, or g_str_equal,
///   streq), the hit being the edge on which they are equal, and the miss
///   side fills what the comparison reads (`if(strcmp(cache->name, name)
///   == 0) return cache->value; ... strcpy(cache->name, name)`).
///
/// The miss side is what the miss edge reaches and the hit edge does not.
/// Tests are found to a fixpoint: once a test's miss edge is cut, an outer
/// test whose hit edge led into the inner test's miss side can qualify
/// (`if(tree && tree->for_write == for_write)`). The instructions of the
/// hit path are those reachable without taking a miss edge: work that
/// lies only on miss paths runs once per object, key or flag.
///
/// An emptiness test (perf_find_empty_test) is the reverse shape in a
/// critical section: the work lies on the side where the looked-up object
/// is present, and the side where it is absent does nothing more (GLib's
/// g_signal_handlers_destroy finds no handlers for most objects).

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_CACHE_TESTS_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_CACHE_TESTS_H

#include <goto-programs/goto_program.h>

#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

class namespacet;

using perf_target_sett =
  std::set<goto_programt::const_targett, goto_programt::target_less_than>;

/// A cache test (see the file comment).
struct perf_cache_testt
{
  /// The conditional jump.
  goto_programt::const_targett test;
  /// Its successor on the miss edge (the object is absent).
  goto_programt::const_targett miss;
  /// An instruction on the miss side that fills what the test reads.
  goto_programt::const_targett fill;
};

/// Find the cache tests among the instructions of \p body that are in
/// \p scope (all of the function if \p scope is null) and reachable from
/// \p start.
/// \param body: the function's body
/// \param scope: the instructions to consider (a critical section), or
///   null for the whole function
/// \param start: where the paths start (the function's entry, or the
///   first instruction of a critical section)
/// \param ns: the namespace, for the types of the symbols
/// \param no_fill: calls that are not fills (lock operations, error
///   reports)
/// \param max_tests: stop after this many tests
/// \return the tests, in the order in which they were found
std::vector<perf_cache_testt> perf_find_cache_tests(
  const goto_programt &body,
  const perf_target_sett *scope,
  goto_programt::const_targett start,
  const namespacet &ns,
  const std::function<bool(goto_programt::const_targett)> &no_fill,
  std::size_t max_tests = 16);

/// \return the instructions of \p scope (the whole function if null)
///   reachable from \p start without taking the miss edge of one of
///   \p tests
perf_target_sett perf_hit_path(
  const goto_programt &body,
  const perf_target_sett *scope,
  goto_programt::const_targett start,
  const std::vector<perf_cache_testt> &tests);

/// \return a description of \p test for reports: the condition and the
///   fill with their source lines
std::string perf_cache_test_text(
  const perf_cache_testt &test,
  const namespacet &ns,
  const irep_idt &function);

/// An emptiness test of a critical section: a conditional jump that tests
/// whether a pointer that a lookup returned (`hlbsa =
/// g_hash_table_lookup(table, instance)`), or a pointer or count read from
/// memory that outlives the function (`object->handlers`), is zero, such
/// that on the zero edge the section does nothing more before its end.
/// GLib's g_signal_handlers_destroy() takes the global signal lock for
/// every object it destroys, looks the object's handlers up and finds none
/// for most objects.
struct perf_empty_testt
{
  /// The conditional jump.
  goto_programt::const_targett test;
  /// Its successor on the edge where the tested value is zero.
  goto_programt::const_targett empty;
};

/// Find the first emptiness test of the critical section \p scope that
/// starts at \p start: on the edge where the tested value is zero, \p scope
/// has no call (other than those for which \p ignore holds) and no loop;
/// the instructions reachable from \p start without the other edge have no
/// loop and call only the lookups whose result is tested (and calls for
/// which \p ignore holds); the other edge reaches a call or a loop (there
/// is work to skip).
/// \param body: the function's body
/// \param scope: the instructions of the critical section
/// \param start: its first instruction
/// \param ns: the namespace, for the types of the symbols
/// \param ignore: calls that do not count (lock operations, error reports)
/// \return the test, or nothing
std::optional<perf_empty_testt> perf_find_empty_test(
  const goto_programt &body,
  const perf_target_sett &scope,
  goto_programt::const_targett start,
  const namespacet &ns,
  const std::function<bool(goto_programt::const_targett)> &ignore);

/// \return a description of \p test for reports: the condition and its
///   source line
std::string perf_empty_test_text(
  const perf_empty_testt &test,
  const namespacet &ns,
  const irep_idt &function);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_CACHE_TESTS_H
