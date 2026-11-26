/*******************************************************************\

Module: Thread-modular verification: objects that threads reach through
        pointers

Author: Kiro

\*******************************************************************/

/// \file
/// Thread-modular verification (see thread_modular.h) of the objects that
/// threads reach through pointers, such as a pool that the program
/// allocates and gives to its threads, whose mutex is a field of its own:
/// which fields that mutex protects, which fields the threads only read,
/// and the publication of the objects where a thread starts.

#ifndef CPROVER_GOTO_INSTRUMENT_THREAD_MODULAR_HEAP_H
#define CPROVER_GOTO_INSTRUMENT_THREAD_MODULAR_HEAP_H

#include <util/irep.h>
#include <util/message.h>
#include <util/mp_arith.h>
#include <util/namespace.h>

#include <goto-programs/goto_program.h>

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <vector>

class dereference_exprt;
class goto_modelt;

/// What a call of a function does with its lock (POSIX threads).
enum class lock_operationt
{
  NONE,
  ACQUIRE,
  ACQUIRE_READ,
  TRY_ACQUIRE,
  TRY_ACQUIRE_READ,
  RELEASE,
  WAIT // pthread_cond_wait: releases its mutex (argument 1), acquires it
};

/// What a call of \p callee does with its lock.
lock_operationt lock_operation(const irep_idt &callee);

class symbol_table_baset;

/// The thread-local flag that is 1 in main and 0 in the threads that the
/// thread-modular instrumentation starts (`__CPROVER_thread_modular_is_main`),
/// added to \p symbol_table if missing.
symbol_exprt thread_modular_main_flag(symbol_table_baset &symbol_table);

/// The protection of the fields of struct types whose objects threads
/// reach through pointers (--thread-modular-infer). A field is protected
/// by a mutex field of the same object if the threads access it only
/// while they hold that mutex (of the same object: the accesses and the
/// lock go through the same pointer); it is read-only if the threads only
/// read it; the threads' writes of other fields are reported. Where a
/// thread starts (pthread_create), the objects that its argument points
/// to (and global pointers of such types) are published: the thread that
/// allocated them gives the protected fields to their mutex's lock
/// invariant and makes the read-only ones read-only, keeping the others.
/// A protected field that main (the functions other than the threads')
/// writes without the mutex while threads run, such as a count of the
/// threads that main has started, may be main's until a flag of the
/// object becomes non-zero (see find_phases).
class heap_protectiont
{
public:
  heap_protectiont(goto_modelt &goto_model, message_handlert &message_handler);

  /// Infer the protection from the accesses of \p thread_functions.
  void infer(const std::set<irep_idt> &thread_functions);

  /// The publication of the objects that \p argument (of pthread_create
  /// in \p function_id) points to, and of the global pointers.
  goto_programt publish(
    const irep_idt &function_id,
    const exprt &argument,
    const irep_idt &start,
    const source_locationt &location);

  /// Before the reads, in the threads' function \p function_id, of an
  /// element of an array that a protected pointer points to, while the
  /// thread holds the mutex: the element's candidate invariants hold (the
  /// threads never write the array, so that what they read is what other
  /// threads wrote, which the candidates hold for: see
  /// element_candidates).
  void instantiate_reads(const irep_idt &function_id, goto_programt &body);

  /// The check of an access at \p address that the pass knows (see
  /// __CPROVER_thread_modular_check_field): of a field that a mutex of the
  /// same object protects. The addresses of the mutex and of the anchor,
  /// and the kind of the havoc of the object's protected fields (see
  /// finish).
  struct field_checkt
  {
    exprt mutex;
    exprt anchor;
    exprt kind;
  };
  std::optional<field_checkt>
  field_check(const exprt &address, const source_locationt &location);

  /// The runtime's __CPROVER_thread_modular_heap_havoc(anchor, kind), once
  /// the instrumentation is done: the call of the havoc function of that
  /// kind (havoc_function), for the object at anchor. The runtime's table
  /// has the kinds rather than pointers to these functions: a call through
  /// a function pointer of their type (void (*)(void *), as a thread pool's
  /// jobs) would call them too, for any object.
  void finish();

  /// Before the writes, in \p function_id, of a pointer into a protected
  /// pointer field that points to the nodes of a list, or into a node's
  /// link: the handover of the object that the pointer points to, if the
  /// thread owns it, to the mutex (see list_havoc).
  void instrument_handovers(const irep_idt &function_id, goto_programt &body);

  /// After the writes, in \p function_id, of the flags of fields that are
  /// main's until the flag is non-zero (see find_phases): the handover of
  /// those fields, if the thread owns them and the flag is now non-zero,
  /// to their mutex.
  void instrument_phases(const irep_idt &function_id, goto_programt &body);

  /// With loop contracts, at the heads of the loops of \p function_id that
  /// hold a mutex field of an object with fields with phases: the owners of
  /// those fields, as the mutex's havoc gives them for the flags (see
  /// havoc_function). The loop's contract havocs the flags, which other
  /// threads change while the loop waits, but not the owners.
  void instrument_loop_phases(const irep_idt &function_id, goto_programt &body);

  /// Before the release of the mutex \p mutex (see havoc_code): the nodes
  /// of the lists that it protects that are no longer reachable become the
  /// thread's, the others the mutex's of the past (see list_release).
  void release_code(
    const irep_idt &function_id,
    const exprt &mutex,
    const source_locationt &location,
    goto_programt &dest);

  /// Before the release of the mutex that \p mutex_argument (of a call in
  /// \p function_id) points to, if it is a mutex field of a published
  /// object: its candidate invariants (Houdini's) hold.
  void assert_candidates(
    const irep_idt &function_id,
    const exprt &mutex_argument,
    const source_locationt &location,
    goto_programt &dest);

  /// The candidate invariants of the mutexes of objects that \p body (of
  /// \p function_id) holds at the heads of its loops, by the index of the
  /// loop's backward jump in \p body: of the lock invariant, and of the
  /// elements of the arrays it protects (at their witnesses), for the
  /// object (texts and conditions). The loop's contract havocs what the
  /// mutex protects where the loop waits on a condition variable, and the
  /// thread may break the invariant while it holds the mutex: candidates
  /// of the loop's own (see thread_modulart::add_loop_lock_invariants).
  std::map<std::size_t, std::vector<std::pair<std::string, exprt>>>
  loop_candidates(const irep_idt &function_id, const goto_programt &body);
  /// Appends to \p clauses the candidates of the lock invariant of the
  /// mutex field \p name of the objects of \p tag, and of the elements of
  /// the arrays it protects (at their witnesses), for the object at
  /// \p pointer, with texts after \p prefix.
  void add_object_candidates(
    const irep_idt &tag,
    const irep_idt &name,
    const exprt &pointer,
    const std::string &prefix,
    std::vector<std::pair<std::string, exprt>> &clauses);

  /// Whether \p mutex (the argument of a lock, cast to void *) is a mutex
  /// field of an object of a struct type with a lock invariant.
  bool lock_functions(const exprt &mutex);
  /// The mutex field that protects \p field of the objects of \p tag (not
  /// in a phase, see find_phases, unless \p phases), if any, and whose
  /// lock invariant has candidates.
  std::optional<irep_idt> protecting_mutex(
    const irep_idt &tag,
    const irep_idt &field,
    bool phases = false) const;
  /// Whether \p field of \p tag has a phase (see find_phases).
  bool has_phase(const irep_idt &tag, const irep_idt &field) const;
  /// The flag of the phase of \p field of \p tag (see find_phases), or
  /// empty.
  irep_idt phase_flag(const irep_idt &tag, const irep_idt &field) const;
  /// The fields of \p tag that \p mutex protects.
  std::vector<irep_idt>
  fields_of(const irep_idt &tag, const irep_idt &mutex) const
  {
    return protected_fields(tag, mutex);
  }
  /// A candidate invariant of the mutex field \p mutex of the objects of
  /// \p tag, over the object that \p make's argument (a placeholder)
  /// points to, such as a relation of a field with the ghost counts of
  /// thread_modular.cpp.
  void add_candidate(
    const irep_idt &tag,
    const irep_idt &mutex,
    const std::string &text,
    const std::function<exprt(const exprt &)> &make);
  /// The havoc of the protected fields of the object whose mutex field
  /// \p mutex is (if it is published), for its acquisition while other
  /// threads may run.
  void havoc_code(
    const irep_idt &function_id,
    const exprt &mutex,
    const source_locationt &location,
    goto_programt &dest);
  /// Whether the lock invariant of the object whose mutex field \p mutex
  /// is holds (if it is published), \return a variable that \p dest
  /// sets, or nothing if \p mutex is no such field.
  std::optional<exprt> invariant_code(
    const irep_idt &function_id,
    const exprt &mutex,
    const source_locationt &location,
    goto_programt &dest);

  /// The ghost variable that holds the object of the lock invariant that
  /// the runtime evaluates or havocs (see library/thread_modular.c).
  static const char *const object_variable;

private:
  goto_modelt &goto_model;
  const namespacet ns;
  messaget log;

  /// The classification of a field.
  struct protectiont
  {
    /// The mutex field that protects it, if any.
    irep_idt mutex;
    bool read_only = false;
  };
  /// By struct tag: the mutex fields (from the program's locks), the
  /// protection of the fields that the threads access, and that of the
  /// objects that its read-only pointer fields point to (such as the array
  /// of a queue, which the object's mutex protects), and the phases (see
  /// find_phases): of each protected field that main owns until a flag is
  /// not 0, the flag.
  struct typeinfot
  {
    std::set<irep_idt> mutexes;
    std::map<irep_idt, protectiont> fields;
    std::map<irep_idt, protectiont> pointees;
    std::map<irep_idt, irep_idt> phases;
  };
  std::map<irep_idt, typeinfot> types;

  /// The accesses of a field, while inferring.
  struct fieldaccesst
  {
    bool written = false;
    bool read_unlocked = false;
    /// The mutexes held at all accesses (empty optional: none yet).
    std::optional<std::set<irep_idt>> held;
  };
  std::map<std::pair<irep_idt, irep_idt>, fieldaccesst> field_accesses;
  /// The accesses of the objects that pointer fields point to.
  std::map<std::pair<irep_idt, irep_idt>, fieldaccesst> pointee_accesses;
  /// The writes of the other functions (main's) while they hold a mutex
  /// of the object: (tag, field, mutex), of fields and of pointees.
  std::set<std::tuple<irep_idt, irep_idt, irep_idt>> locked_writes,
    locked_pointee_writes;
  /// Whether the accesses that collect records are the threads', and,
  /// of the other functions', whether threads may run.
  bool in_thread = true;
  bool after_create = true;
  /// The accesses of the other functions (main's) while threads may run.
  std::map<std::pair<irep_idt, irep_idt>, fieldaccesst> other_accesses;
  /// Of those, the writes, and whether all of them are assignments of
  /// values other than 0 (by (tag, field)); and, while collect visits an
  /// assignment, whether its value is such.
  std::map<std::pair<irep_idt, irep_idt>, fieldaccesst> other_writes;
  std::map<std::pair<irep_idt, irep_idt>, bool> nonzero_writes;
  bool write_nonzero = false;

  /// The phases of the protected fields: a field x that main writes
  /// without its mutex m while threads run (and that the threads access
  /// while they hold m) is main's until a flag f of the object, which m
  /// protects too, is not 0, if the threads never write f and main, after
  /// it starts threads, only assigns f values other than 0, while it
  /// holds m (a pool's shutdown, after which the threads count themselves
  /// down from the number that main started). The lock invariant of m
  /// says "if f is not 0, m owns x" (and its candidates that mention x
  /// hold while f is not 0): main's write of f hands x over to m; the
  /// havoc of m's objects keeps x if the thread owns it (and the invariant
  /// then has f be 0), else gives it to m if f is not 0, and to none of
  /// the thread's accesses (owner 126) if f is 0; publication gives x to
  /// m if f is not 0, else keeps it main's.
  void find_phases();
  /// The candidates of the mutexes that protect fields with phases: those
  /// that mention such a field hold while its flag is not 0.
  void guard_phases();
  /// Whether the flag \p flag of the object of \p tag at \p pointer is not
  /// 0.
  exprt phase_condition(
    const irep_idt &tag,
    const irep_idt &flag,
    const exprt &pointer) const;

  void find_mutexes();
  void collect(
    const goto_programt &body,
    const std::map<unsigned, std::set<exprt>> &held);
  void record(
    const exprt &object,
    const irep_idt &field,
    bool write,
    const std::set<exprt> &held);
  /// An access of what \p dereference dereferences, if it is the object
  /// that a pointer field of an object with a mutex points to: \return
  /// whether it is.
  bool record_pointee(
    const dereference_exprt &dereference,
    bool write,
    const std::set<exprt> &held);
  /// The mutexes of \p object (of a struct type) that \p held holds.
  std::set<irep_idt>
  held_of(const exprt &object, const std::set<exprt> &held) const;
  static void
  update(fieldaccesst &access, bool write, const std::set<irep_idt> &mutexes);
  void visit_reads(const exprt &expr, const std::set<exprt> &held);
  void visit_lvalue(const exprt &lvalue, bool write, const std::set<exprt> &);
  void visit_address(const exprt &object, const std::set<exprt> &held);
  /// The struct objects whose mutex fields are held at each instruction
  /// of \p body (by location number): the lvalues of the mutexes.
  std::map<unsigned, std::set<exprt>>
  held_mutexes(const goto_programt &body, const std::set<exprt> &entry);
  /// The mutexes that all calls of each function hold (in terms of its
  /// parameters and of global variables), such as a function that adds to
  /// a queue whose callers hold the queue's mutex.
  std::map<irep_idt, std::set<exprt>> entry_mutexes();

  /// The struct type that the objects \p argument points to have.
  irep_idt pointee_tag(const exprt &argument, const irep_idt &start) const;
  /// Whether the publication of \p tag reaches the objects of \p to.
  bool reaches(const irep_idt &tag, const irep_idt &to) const;

  /// The candidate invariants of each mutex field (tag, mutex) of the
  /// objects: over the fields of an object that a placeholder pointer
  /// (self_placeholder) points to.
  struct candidatet
  {
    std::string text;
    symbol_exprt on;
    exprt condition;
  };
  std::map<std::pair<irep_idt, irep_idt>, std::vector<candidatet>> candidates;
  symbol_exprt self_placeholder(const irep_idt &tag) const;
  void add_candidates();

  /// The candidate invariants of the elements of the arrays that a mutex
  /// of an object protects (tag, pointer field: the array that the
  /// pointer points to), over a placeholder index (index_placeholder):
  /// such as "the elements of a queue between its head and its tail hold
  /// a function that the program adds" (for the calls of the jobs'
  /// function pointers). Universal: an arbitrary index (the witness, a
  /// thread-local ghost variable that the havoc chooses) is assumed when
  /// the mutex is acquired and asserted when it is released; the threads'
  /// reads assume them at the indices they read (instantiate_reads).
  std::map<std::pair<irep_idt, irep_idt>, std::vector<candidatet>>
    element_candidates;
  void add_element_candidates();

  /// Lists that a mutex protects (singly linked, through the only field of
  /// a node type that points to its own type, the link): protected
  /// pointer fields (the roots) point to nodes, which the mutex owns while
  /// they are reachable. When the mutex is acquired, the roots point into
  /// a fresh universe of nodes (as many as there are roots, at least
  /// list_nodes), with arbitrary contents that satisfy the nodes'
  /// candidate invariants (node_candidates). The link of the universe's
  /// node i is NULL, a node j > i, or the "overflow" segment i: one or
  /// more nodes that the thread does not see (no access may touch it, the
  /// bound), which ends in NULL or a node j > i. Any list whose roots
  /// point to distinct nodes, and whose nodes have one predecessor each,
  /// has such a view. The release asserts that the lists are chains of
  /// the mutex's nodes, and the candidates of the nodes that stay, which
  /// then belong to the mutex of the past (owner 126: no access may touch
  /// them, as other threads may change them); it gives the thread the
  /// nodes that it took (unreachable ones). A thread that writes a
  /// pointer to an object of its own into a root or a link hands it over
  /// to the mutex (at most list_handovers per critical section). One list
  /// of a node type at a time: the universe of a node type is the
  /// thread's.
  static constexpr std::size_t list_nodes = 2;
  static constexpr std::size_t list_handovers = 2;
  /// The link field of the node type \p tag, if any.
  irep_idt link_field(const irep_idt &tag) const;
  /// The roots that \p mutex of \p tag protects: (field, node tag).
  std::vector<std::pair<irep_idt, irep_idt>>
  list_roots(const irep_idt &tag, const irep_idt &mutex) const;
  /// The counts of (\p tag, \p mutex): its integer fields that \p mutex
  /// protects.
  std::vector<irep_idt>
  list_counts(const irep_idt &tag, const irep_idt &mutex) const;
  /// Whether \p field of \p tag is the root of a list.
  bool is_list_root(const irep_idt &tag, const irep_idt &field) const;
  /// The node types of lists, and the sizes of their universes.
  std::map<irep_idt, std::size_t> list_node_types;
  /// The bound of the total length of the overflow segments of each node
  /// type: 2^(w-1), with w the narrowest width of the counts of the
  /// objects of its lists (at most 41). A signed count may thus reach its
  /// maximum, but no count wraps around to 0 (the candidates compare
  /// lengths with counts in the counts' types): the lists that the
  /// threads see have fewer than 2^w nodes.
  std::map<irep_idt, mp_integer> max_list_lengths;
  /// The candidate invariants of the nodes of each node type, over a
  /// placeholder node (node_placeholder).
  std::map<irep_idt, std::vector<candidatet>> node_candidates;
  symbol_exprt node_placeholder(const irep_idt &node) const;
  exprt instantiate_node(
    const irep_idt &node,
    const exprt &condition,
    const exprt &pointer) const;
  void add_list_candidates();
  /// Adds the thread-local ghost variable \p ghost to the symbol table.
  void declare_ghost(const symbol_exprt &ghost);
  /// The thread's ghost state of the lists of node type \p node: the nodes
  /// of the critical section (the universe, then the handovers), how many
  /// (0 outside of critical sections), the overflow segments and their
  /// lengths.
  symbol_exprt universe(const irep_idt &node) const;
  symbol_exprt universe_size(const irep_idt &node) const;
  symbol_exprt overflow_nodes(const irep_idt &node) const;
  symbol_exprt overflow_lengths(const irep_idt &node) const;
  /// The runtime's number of the thread (__CPROVER_thread_id).
  symbol_exprt thread_id();
  /// A node of type \p node that no access may touch (the thread's, which
  /// it allocates once): where the roots point after a read without the
  /// mutex.
  symbol_exprt list_sentinel(const irep_idt &node) const;
  /// How many steps a walk along a list of \p node takes at most.
  std::size_t walk_steps(const irep_idt &node) const;
  /// The ghost walk along the list of the root \p root of \p tag (of node
  /// type \p node): its node after \p i steps, and the list's length.
  symbol_exprt walk(
    const irep_idt &tag,
    const irep_idt &root,
    const irep_idt &node,
    std::size_t i) const;
  symbol_exprt list_length(const irep_idt &tag, const irep_idt &root) const;
  /// Walks along the lists of (\p tag, \p mutex) of the object at
  /// \p pointer (for the shape candidates, which refer to the walks).
  void list_walk(
    const irep_idt &tag,
    const irep_idt &mutex,
    const exprt &pointer,
    const source_locationt &location,
    goto_programt &dest) const;
  /// Asserts the candidates of the node \p node at \p pointer, if
  /// \p condition.
  void assert_node_candidates(
    const irep_idt &node,
    const exprt &pointer,
    const exprt &condition,
    const source_locationt &location,
    goto_programt &dest) const;
  /// In the havoc of (\p tag, \p mutex) for the object \p self: the
  /// lists' fresh universe.
  void list_havoc(
    const irep_idt &function_id,
    const irep_idt &tag,
    const irep_idt &mutex,
    const irep_idt &anchor,
    const exprt &self,
    const source_locationt &location,
    goto_programt &body);
  /// At the release of the lists' mutex of the object of \p lock.
  void list_release(
    const irep_idt &function_id,
    const irep_idt &tag,
    const irep_idt &mutex,
    const exprt &object,
    const source_locationt &location,
    goto_programt &dest);
  /// Where the object \p pointer of \p tag is published: the nodes that
  /// its roots reach are the mutex's of the past (and satisfy the nodes'
  /// candidates).
  void list_publish(
    const irep_idt &function_id,
    const irep_idt &tag,
    const exprt &pointer,
    const source_locationt &location,
    goto_programt &body);
  /// A local variable of \p function_id.
  symbol_exprt ghost_local(
    const irep_idt &function_id,
    const typet &type,
    const std::string &name,
    const source_locationt &location,
    goto_programt &body);
  symbol_exprt index_placeholder() const;
  symbol_exprt witness(const irep_idt &tag, const irep_idt &field);
  /// Whether \p index is that of an element of the array that the field
  /// \p field of the object at \p pointer points to.
  exprt within(
    const irep_idt &tag,
    const irep_idt &field,
    const exprt &pointer,
    const exprt &index) const;
  /// \p condition (of an element candidate of (\p tag, \p field)) for the
  /// object at \p pointer and the index \p index.
  exprt instantiate_element(
    const irep_idt &tag,
    const exprt &condition,
    const exprt &pointer,
    const exprt &index) const;
  /// The assertions of the element candidates of the arrays that
  /// \p mutex protects, for the object at \p pointer and \p index (if
  /// within the array), unless \p unless.
  void assert_element_candidates(
    const irep_idt &tag,
    const irep_idt &mutex,
    const exprt &pointer,
    const std::function<exprt(const irep_idt &)> &index,
    const exprt &unless,
    const source_locationt &location,
    goto_programt &dest);
  /// The object, struct tag and mutex field of a lock's argument, if it
  /// is a mutex field with an anchor.
  struct lock_objectt
  {
    exprt object;
    irep_idt tag;
    irep_idt mutex;
    irep_idt anchor;
  };
  std::optional<lock_objectt> lock_object(const exprt &mutex) const;
  /// Whether the object of \p lock is published: the owner of its anchor
  /// is a lock invariant's (in a variable that \p dest sets).
  exprt published(
    const irep_idt &function_id,
    const lock_objectt &lock,
    const source_locationt &location,
    goto_programt &dest);
  /// The functions whose address the program takes.
  std::set<irep_idt> address_taken;
  /// The threads' functions (see infer), and the mutexes that all calls
  /// of each function hold.
  std::set<irep_idt> threads;
  std::map<irep_idt, std::set<exprt>> entries;
  /// The constants that the program compares the field \p field of the
  /// objects of \p tag with, or assigns it.
  std::set<mp_integer>
  constants_of(const irep_idt &tag, const irep_idt &field) const;
  /// \p condition for the object that \p pointer points to.
  exprt instantiate(
    const irep_idt &tag,
    const exprt &condition,
    const exprt &pointer) const;
  /// The assertions of the candidates of (\p tag, \p mutex) for
  /// \p pointer, unless \p unless.
  void assert_candidates(
    const irep_idt &tag,
    const irep_idt &mutex,
    const exprt &pointer,
    const exprt &unless,
    const source_locationt &location,
    goto_programt &dest) const;
  /// The first field of \p tag that \p mutex protects (or the first
  /// pointer whose object it protects).
  std::map<std::pair<irep_idt, irep_idt>, irep_idt> anchors;
  void find_anchors();

  /// The generated functions, by struct tag (and mutex).
  std::map<irep_idt, irep_idt> publish_functions;
  irep_idt publish_function(const irep_idt &tag);
  irep_idt invariant_function(
    const irep_idt &tag,
    const irep_idt &mutex,
    const irep_idt &anchor);
  /// The object at the runtime's object_variable (the anchor of a lock
  /// invariant of \p tag), or at \p from if not nil, in \p body.
  symbol_exprt object_pointer(
    const irep_idt &function,
    const irep_idt &tag,
    const irep_idt &anchor,
    const source_locationt &location,
    goto_programt &body,
    const exprt &from = nil_exprt{});
  /// The havoc of the fields of \p tag that \p mutex protects, a function
  /// of the address of the object's anchor, and its kind (see finish).
  /// With \p for_main, for the acquisitions of the functions that only main
  /// runs: without the fields that no thread writes, which main keeps
  /// (rather than skipping them where the runtime's flag says that main
  /// runs, which the loop assigns inference of DFCC does not see).
  irep_idt havoc_function(
    const irep_idt &tag,
    const irep_idt &mutex,
    const irep_idt &anchor,
    bool for_main = false);
  /// In the function \p id, for the object \p self (at \p p): the owners of
  /// the fields with phases of \p tag that \p mutex protects, given their
  /// flags: kept if the thread owns them, else the mutex's (with an
  /// arbitrary value, if \p havoc) if the flag is not 0, else none of the
  /// thread's accesses'.
  void phase_owners(
    const irep_idt &id,
    const irep_idt &tag,
    const irep_idt &mutex,
    const irep_idt &anchor,
    const exprt &self,
    const exprt &p,
    bool havoc,
    const source_locationt &location,
    goto_programt &body);
  /// The function of the address of the anchor that sets the owners of
  /// phase_owners (without havoc), or empty if there are no such fields.
  irep_idt phase_function(
    const irep_idt &tag,
    const irep_idt &mutex,
    const irep_idt &anchor);
  std::map<irep_idt, int> havoc_kinds;
  exprt havoc_kind(
    const irep_idt &tag,
    const irep_idt &mutex,
    const irep_idt &anchor);
  /// The fields of \p tag that \p mutex protects, in order.
  std::vector<irep_idt>
  protected_fields(const irep_idt &tag, const irep_idt &mutex) const;
  symbol_exprt runtime_function(
    const std::string &name,
    const typet &return_type,
    const std::vector<typet> &parameters,
    const source_locationt &location);
  symbol_exprt
  new_function(const irep_idt &id, const typet &return_type, bool parameter);
};

#endif // CPROVER_GOTO_INSTRUMENT_THREAD_MODULAR_HEAP_H
