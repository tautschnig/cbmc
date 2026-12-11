/*******************************************************************\

Module: Performance findings: per-request address-space operations

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings, class P1: per-request address-space operations in
/// multi-threaded programs (see perf_address_space.h).

#include "perf_address_space.h"

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/expr_util.h>
#include <util/message.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/prefix.h>
#include <util/simplify_expr.h>
#include <util/std_expr.h>
#include <util/std_types.h>
#include <util/symbol.h>

#include <goto-programs/goto_model.h>

#include <analyses/natural_loops.h>
#include <langapi/language_util.h>
#include <linking/static_lifetime_init.h>

#include "perf_cache_tests.h"
#include "perf_findings.h"
#include "perf_function_pointers.h"
#include "perf_summary.h"
#include "perf_util.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>

std::string as_string(perf_aspace_kindt kind)
{
  switch(kind)
  {
  case perf_aspace_kindt::MAP:
    return "map";
  case perf_aspace_kindt::UNMAP:
    return "unmap";
  case perf_aspace_kindt::REMAP:
    return "remap";
  case perf_aspace_kindt::PROTECT:
    return "protect";
  case perf_aspace_kindt::ADVISE:
    return "advise";
  case perf_aspace_kindt::BRK:
    return "brk";
  case perf_aspace_kindt::ALLOC:
    return "alloc";
  case perf_aspace_kindt::FD_OPEN:
    return "fd-open";
  }
  UNREACHABLE;
}

std::optional<perf_aspace_kindt> perf_aspace_kind_of(const std::string &name)
{
  for(const auto kind :
      {perf_aspace_kindt::MAP,
       perf_aspace_kindt::UNMAP,
       perf_aspace_kindt::REMAP,
       perf_aspace_kindt::PROTECT,
       perf_aspace_kindt::ADVISE,
       perf_aspace_kindt::BRK,
       perf_aspace_kindt::ALLOC,
       perf_aspace_kindt::FD_OPEN})
  {
    if(as_string(kind) == name)
      return kind;
  }
  return {};
}

bool perf_aspace_stept::operator<(const perf_aspace_stept &other) const
{
  return std::tie(function, callee, location, through_pointer) <
         std::tie(
           other.function, other.callee, other.location, other.through_pointer);
}

bool perf_aspace_stept::operator==(const perf_aspace_stept &other) const
{
  return function == other.function && callee == other.callee &&
         location == other.location && through_pointer == other.through_pointer;
}

bool perf_aspace_opt::operator<(const perf_aspace_opt &other) const
{
  const perf_aspace_stept none;
  const perf_aspace_stept &site = chain.empty() ? none : chain.back();
  const perf_aspace_stept &other_site =
    other.chain.empty() ? none : other.chain.back();
  return std::tie(kind, primitive, site, size_parameter, lower, upper) <
         std::tie(
           other.kind,
           other.primitive,
           other_site,
           other.size_parameter,
           other.lower,
           other.upper);
}

namespace
{
/// The primitives of class P1 and their arguments.
struct primitivet
{
  perf_aspace_kindt kind;
  /// The size argument (for calloc and reallocarray: the first factor).
  std::optional<std::size_t> size;
  /// The second factor of the size, if any.
  std::optional<std::size_t> factor;
  /// MAP: the descriptor and the flags.
  std::optional<std::size_t> fd;
  std::optional<std::size_t> flags;
  /// ADVISE: the advice.
  std::optional<std::size_t> advice;
};

const primitivet *primitive_of(const irep_idt &name)
{
  using kindt = perf_aspace_kindt;
  static const std::map<irep_idt, primitivet> table = {
    {"mmap", {kindt::MAP, 1, {}, 4, 3, {}}},
    {"mmap64", {kindt::MAP, 1, {}, 4, 3, {}}},
    {"__mmap", {kindt::MAP, 1, {}, 4, 3, {}}},
    {"shmat", {kindt::MAP, {}, {}, {}, {}, {}}},
    {"munmap", {kindt::UNMAP, 1, {}, {}, {}, {}}},
    {"__munmap", {kindt::UNMAP, 1, {}, {}, {}, {}}},
    {"shmdt", {kindt::UNMAP, {}, {}, {}, {}, {}}},
    {"mremap", {kindt::REMAP, 2, {}, {}, {}, {}}},
    {"mprotect", {kindt::PROTECT, 1, {}, {}, {}, {}}},
    {"pkey_mprotect", {kindt::PROTECT, 1, {}, {}, {}, {}}},
    {"madvise", {kindt::ADVISE, 1, {}, {}, {}, 2}},
    {"brk", {kindt::BRK, {}, {}, {}, {}, {}}},
    {"sbrk", {kindt::BRK, 0, {}, {}, {}, {}}},
    {"malloc", {kindt::ALLOC, 0, {}, {}, {}, {}}},
    {"calloc", {kindt::ALLOC, 0, 1, {}, {}, {}}},
    {"realloc", {kindt::ALLOC, 1, {}, {}, {}, {}}},
    {"reallocarray", {kindt::ALLOC, 1, 2, {}, {}, {}}},
    {"aligned_alloc", {kindt::ALLOC, 1, {}, {}, {}, {}}},
    {"memalign", {kindt::ALLOC, 1, {}, {}, {}, {}}},
    {"posix_memalign", {kindt::ALLOC, 2, {}, {}, {}, {}}},
    {"valloc", {kindt::ALLOC, 0, {}, {}, {}, {}}},
    {"pvalloc", {kindt::ALLOC, 0, {}, {}, {}, {}}},
    {"_Znwm", {kindt::ALLOC, 0, {}, {}, {}, {}}},
    {"_Znam", {kindt::ALLOC, 0, {}, {}, {}, {}}},
    {"open", {kindt::FD_OPEN, {}, {}, {}, {}, {}}},
    {"open64", {kindt::FD_OPEN, {}, {}, {}, {}, {}}},
    {"__open_2", {kindt::FD_OPEN, {}, {}, {}, {}, {}}},
    {"__open64_2", {kindt::FD_OPEN, {}, {}, {}, {}, {}}},
    {"openat", {kindt::FD_OPEN, {}, {}, {}, {}, {}}},
    {"openat64", {kindt::FD_OPEN, {}, {}, {}, {}, {}}},
    {"__openat_2", {kindt::FD_OPEN, {}, {}, {}, {}, {}}},
    {"creat", {kindt::FD_OPEN, {}, {}, {}, {}, {}}},
    {"creat64", {kindt::FD_OPEN, {}, {}, {}, {}, {}}},
    {"fopen", {kindt::FD_OPEN, {}, {}, {}, {}, {}}},
    {"fopen64", {kindt::FD_OPEN, {}, {}, {}, {}, {}}},
    {"opendir", {kindt::FD_OPEN, {}, {}, {}, {}, {}}},
    {"dup", {kindt::FD_OPEN, {}, {}, {}, {}, {}}},
    {"dup2", {kindt::FD_OPEN, {}, {}, {}, {}, {}}},
    {"dup3", {kindt::FD_OPEN, {}, {}, {}, {}, {}}}};
  const auto entry = table.find(name);
  return entry == table.end() ? nullptr : &entry->second;
}

/// Functions that start a thread, and the argument that is the start
/// routine.
std::optional<std::size_t> thread_start_argument(const irep_idt &name)
{
  static const std::map<irep_idt, std::size_t> table = {
    {"pthread_create", 2},
    {"thrd_create", 1},
    {"clone", 0},
    {"apr_thread_create", 2},
    {"g_thread_new", 1},
    {"g_thread_try_new", 1},
    {"g_thread_create", 0},
    {"g_thread_create_full", 0},
    {"g_thread_pool_new", 0},
    {"uv_thread_create", 1},
    {"uv_thread_create_ex", 2},
    {"PR_CreateThread", 1}};
  const auto entry = table.find(name);
  if(entry != table.end())
    return entry->second;
  // std::thread's constructor starts the thread through _M_start_thread
  if(has_prefix(id2string(name), "_ZNSt6thread15_M_start_thread"))
    return 0;
  return {};
}

/// \return true if \p name waits for events (the loop that calls it is an
///   event loop)
bool is_event_wait(const irep_idt &name)
{
  static const std::set<irep_idt> names = {
    "epoll_wait",
    "epoll_pwait",
    "epoll_pwait2",
    "poll",
    "ppoll",
    "select",
    "pselect",
    "kevent",
    "accept",
    "accept4",
    "io_uring_wait_cqe",
    "io_uring_submit_and_wait",
    "apr_pollset_poll",
    "apr_pollcb_poll",
    "apr_socket_accept",
    "event_base_loop",
    "event_base_dispatch",
    "ev_run",
    "uv_run",
    "g_main_context_iteration",
    "g_main_loop_run",
    "pthread_cond_wait",
    "pthread_cond_timedwait",
    "sem_wait",
    "recv",
    "recvfrom",
    "recvmsg",
    "recvmmsg"};
  return names.count(name) != 0;
}

/// \return true if \p name reads a file into a buffer: the alternative to
///   mapping it
bool is_read(const irep_idt &name)
{
  static const std::set<irep_idt> names = {
    "read",
    "__read_chk",
    "pread",
    "pread64",
    "__pread_chk",
    "__pread64_chk",
    "readv",
    "preadv",
    "preadv2",
    "fread",
    "fread_unlocked",
    "__fread_chk",
    "apr_file_read",
    "apr_file_read_full",
    "g_input_stream_read",
    "g_input_stream_read_all",
    "g_file_get_contents"};
  return names.count(name) != 0;
}

bool is_free(const irep_idt &name)
{
  static const std::set<irep_idt> names = {
    "free", "g_free", "_ZdlPv", "_ZdaPv", "_ZdlPvm", "_ZdaPvm"};
  return names.count(name) != 0;
}

bool is_close(const irep_idt &name)
{
  static const std::set<irep_idt> names = {
    "close", "fclose", "closedir", "apr_file_close"};
  return names.count(name) != 0;
}

/// \return \p id without goto-cc's `$link<n>` suffix of renamed file-local
///   functions
std::string display_name(const irep_idt &id)
{
  const std::string name = id2string(id);
  const auto dollar = name.find("$link");
  return dollar == std::string::npos ? name : name.substr(0, dollar);
}

std::string location_text(const source_locationt &location)
{
  std::string result = id2string(location.get_file());
  const auto slash = result.rfind('/');
  if(slash != std::string::npos)
    result = result.substr(slash + 1);
  if(!location.get_line().empty())
    result += ":" + id2string(location.get_line());
  return result.empty() ? std::string{"<unknown>"} : result;
}

/// \return the words of \p name, split at underscores, other punctuation
///   and lower-to-upper case changes, in lower case
std::vector<std::string> words_of(const std::string &name)
{
  std::vector<std::string> result;
  std::string word;
  for(std::size_t i = 0; i < name.size(); ++i)
  {
    const unsigned char c = static_cast<unsigned char>(name[i]);
    if(!std::isalnum(c))
    {
      if(!word.empty())
        result.push_back(word);
      word.clear();
      continue;
    }
    if(
      std::isupper(c) && i > 0 &&
      std::islower(static_cast<unsigned char>(name[i - 1])) && !word.empty())
    {
      result.push_back(word);
      word.clear();
    }
    word += static_cast<char>(std::tolower(c));
  }
  if(!word.empty())
    result.push_back(word);
  return result;
}

/// \return true if the name \p function says it initialises or finalises
///   (as the critical-section census: TclInitSubsystems, H5_term_library)
bool is_init_name(const irep_idt &function)
{
  static const std::set<std::string> words = {
    "init",
    "initialize",
    "initialise",
    "initialization",
    "initialisation",
    "fini",
    "finalize",
    "finalise",
    "term",
    "terminate",
    "shutdown",
    "deinit",
    "uninit",
    "teardown",
    "atexit",
    "constructor",
    "destructor"};
  for(const auto &word : words_of(display_name(function)))
  {
    if(words.count(word) != 0)
      return true;
  }
  return false;
}

/// \return true if a callback registered with \p registrar runs at
///   start-up or configuration time (httpd's `ap_hook_post_config`)
/// \return true if the name of \p function says that it sets an object
///   up: it has an initialisation word (is_init_name), or its last word,
///   before qualifiers such as `internal`, `unix` or `if_necessary`, is
///   open, load, new, create, register, attach, setup, install or require
///   (also before a short object name: `_XimLocalOpenIM`); names that
///   describe a mapping (`apr_mmap_create`) are not set-up names
bool is_setup_name(const irep_idt &function)
{
  if(is_init_name(function))
    return true;
  static const std::set<std::string> setup = {
    "open",
    "load",
    "new",
    "create",
    "register",
    "attach",
    "setup",
    "install",
    "require"};
  static const std::set<std::string> qualifiers = {
    "internal", "impl",      "real",   "common", "unix",   "posix",
    "linux",    "full",      "ex",     "sync",   "locked", "unlocked",
    "priv",     "private",   "helper", "cb",     "func",   "fn",
    "if",       "necessary", "needed", "silent"};
  static const std::set<std::string> mapping = {
    "map", "mmap", "mapping", "mapped", "remap", "munmap"};
  std::vector<std::string> words = words_of(display_name(function));
  for(const auto &word : words)
  {
    if(mapping.count(word) != 0)
      return false;
  }
  while(!words.empty() &&
        (qualifiers.count(words.back()) != 0 ||
         std::isdigit(static_cast<unsigned char>(words.back()[0]))))
  {
    words.pop_back();
  }
  if(words.empty())
    return false;
  if(setup.count(words.back()) != 0)
    return true;
  return words.size() >= 2 && words.back().size() <= 3 &&
         setup.count(words[words.size() - 2]) != 0;
}

/// \return true if the name of \p function says that it manages memory
///   for an allocator: a segment cache, a pool, an arena, a slab, a garbage
///   collector, or the return of memory to the system (Erlang's
///   mseg_drop_cache_size, Boehm GC's GC_unmap_gap)
bool is_allocator_name(const irep_idt &function)
{
  static const std::set<std::string> words = {
    "mseg",
    "cache",
    "caches",
    "pool",
    "pools",
    "arena",
    "arenas",
    "slab",
    "slabs",
    "gc",
    "unmap",
    "unmapped",
    "munmap",
    "unreserve",
    "trim",
    "purge",
    "decommit"};
  for(const auto &word : words_of(display_name(function)))
  {
    if(words.count(word) != 0)
      return true;
  }
  return false;
}

bool is_init_registrar(const irep_idt &registrar)
{
  static const std::set<std::string> words = {
    "init", "config", "configure", "setup", "startup", "atexit"};
  for(const auto &word : words_of(display_name(registrar)))
  {
    if(words.count(word) != 0)
      return true;
  }
  return false;
}

/// \return \p expr without typecasts that keep its value (to a type at
///   least as wide, of the same signedness or from unsigned)
const exprt &skip_value_casts(const exprt &expr)
{
  const exprt *e = &expr;
  while(e->id() == ID_typecast)
  {
    const exprt &op = to_typecast_expr(*e).op();
    const typet &to = e->type();
    const typet &from = op.type();
    const bool to_int = to.id() == ID_signedbv || to.id() == ID_unsignedbv;
    const bool from_int = from.id() == ID_signedbv ||
                          from.id() == ID_unsignedbv || from.id() == ID_c_bool;
    if(!to_int || !from_int)
      break;
    const std::size_t to_width = to_bitvector_type(to).get_width();
    const std::size_t from_width = to_bitvector_type(from).get_width();
    const bool same = to.id() == from.id() ||
                      (from.id() != ID_signedbv && to.id() == ID_signedbv);
    if(to_width < from_width || (!same && to_width == from_width))
      break;
    if(!same && from.id() == ID_signedbv)
      break;
    e = &op;
  }
  return *e;
}

/// A bound on an integer variable, with the condition that established it.
struct boundt
{
  std::optional<mp_integer> lower;
  std::optional<mp_integer> upper;
  std::string lower_guard;
  std::string upper_guard;

  bool operator==(const boundt &other) const
  {
    return lower == other.lower && upper == other.upper;
  }
};

/// The state of the bound analysis before an instruction.
struct bound_statet
{
  std::map<irep_idt, boundt> bounds;
  /// Parameters that may have been assigned on some path.
  std::set<irep_idt> modified;
  std::size_t updates = 0;
};

/// A forward must-analysis of constant bounds on integer variables that
/// the branch conditions of one function establish (an interval analysis
/// without arithmetic, which also works on functions whose return values
/// are not removed).
class size_boundst
{
public:
  using targett = goto_programt::const_targett;

  size_boundst(
    const irep_idt &function,
    const goto_functiont &goto_function,
    const namespacet &ns)
    : function{function}, goto_function{goto_function}, ns{ns}
  {
    for(const auto &p : goto_function.parameter_identifiers)
      parameters.insert(p);
    if(goto_function.body.instructions.size() <= max_instructions)
      run();
  }

  /// \return the bounds of the value of \p expr before \p t
  boundt eval(targett t, const exprt &expr) const
  {
    const auto entry = states.find(t);
    if(entry == states.end())
      return eval(bound_statet{}, expr);
    return eval(entry->second, expr);
  }

  /// \return the parameter index if \p expr is the value of a parameter on
  ///   entry before \p t
  std::optional<std::size_t> parameter_of(targett t, const exprt &expr) const
  {
    const exprt &e = skip_value_casts(expr);
    if(e.id() != ID_symbol)
      return {};
    const irep_idt &id = to_symbol_expr(e).get_identifier();
    const auto &p = goto_function.parameter_identifiers;
    const auto it = std::find(p.begin(), p.end(), id);
    if(it == p.end())
      return {};
    const auto entry = states.find(t);
    if(entry == states.end() || entry->second.modified.count(id) != 0)
      return {};
    return static_cast<std::size_t>(it - p.begin());
  }

  /// True if the analysis ran (the function is not too large).
  bool analysed() const
  {
    return !states.empty();
  }

private:
  static const std::size_t max_instructions = 20000;
  static const std::size_t max_updates = 6;
  const irep_idt function;
  const goto_functiont &goto_function;
  const namespacet &ns;
  std::set<irep_idt> parameters;
  std::map<targett, bound_statet, goto_programt::target_less_than> states;

  static boundt type_bound(const typet &type)
  {
    boundt b;
    if(type.id() == ID_unsignedbv)
      b.lower = 0;
    return b;
  }

  std::optional<mp_integer> constant_of(const exprt &expr) const
  {
    if(expr.is_constant())
      return numeric_cast<mp_integer>(to_constant_expr(expr));
    const exprt s = simplify_expr(expr, ns);
    if(s.is_constant())
      return numeric_cast<mp_integer>(to_constant_expr(s));
    return {};
  }

  std::string name_of(const irep_idt &id) const
  {
    const symbolt *symbol = nullptr;
    if(!ns.lookup(id, symbol) && !symbol->base_name.empty())
      return id2string(symbol->base_name);
    return id2string(id);
  }

  boundt eval(const bound_statet &state, const exprt &expr) const
  {
    if(const auto c = constant_of(expr))
    {
      boundt b;
      b.lower = *c;
      b.upper = *c;
      b.lower_guard = b.upper_guard = "constant " + integer2string(*c);
      return b;
    }
    const exprt &e = skip_value_casts(expr);
    if(e.id() == ID_symbol)
    {
      boundt b = type_bound(e.type());
      const auto entry = state.bounds.find(to_symbol_expr(e).get_identifier());
      // the type's bound (an unsigned variable is at least 0) is no evidence
      b.lower.reset();
      if(entry != state.bounds.end())
      {
        if(
          entry->second.lower.has_value() && !entry->second.lower_guard.empty())
        {
          b.lower = entry->second.lower;
          b.lower_guard = entry->second.lower_guard;
        }
        if(
          entry->second.upper.has_value() && !entry->second.upper_guard.empty())
        {
          b.upper = entry->second.upper;
          b.upper_guard = entry->second.upper_guard;
        }
      }
      return b;
    }
    if(
      (e.id() == ID_mult || e.id() == ID_plus) && e.operands().size() == 2 &&
      e.type().id() == ID_unsignedbv)
    {
      const boundt a = eval(state, e.operands()[0]);
      const boundt b = eval(state, e.operands()[1]);
      boundt r;
      if(a.lower.has_value() && b.lower.has_value())
      {
        r.lower = e.id() == ID_mult ? *a.lower * *b.lower : *a.lower + *b.lower;
        r.lower_guard = a.lower_guard.empty() ? b.lower_guard : a.lower_guard;
      }
      if(a.upper.has_value() && b.upper.has_value())
      {
        r.upper = e.id() == ID_mult ? *a.upper * *b.upper : *a.upper + *b.upper;
        r.upper_guard = a.upper_guard.empty() ? b.upper_guard : a.upper_guard;
      }
      return r;
    }
    return {};
  }

  /// Add the bound that \p condition (negated if \p negated) implies.
  /// \return false if the state becomes infeasible
  bool assume(
    bound_statet &state,
    const exprt &condition,
    bool negated,
    const std::string &where) const
  {
    if(condition.id() == ID_not)
      return assume(state, to_not_expr(condition).op(), !negated, where);
    if(
      (condition.id() == ID_and && !negated) ||
      (condition.id() == ID_or && negated))
    {
      for(const auto &op : condition.operands())
      {
        if(!assume(state, op, negated, where))
          return false;
      }
      return true;
    }
    irep_idt relation = condition.id();
    if(
      relation != ID_lt && relation != ID_le && relation != ID_gt &&
      relation != ID_ge && relation != ID_equal && relation != ID_notequal)
    {
      return true;
    }
    if(condition.operands().size() != 2)
      return true;
    const exprt *variable = &skip_value_casts(condition.operands()[0]);
    std::optional<mp_integer> constant = constant_of(condition.operands()[1]);
    bool swapped = false;
    if(variable->id() != ID_symbol || !constant.has_value())
    {
      variable = &skip_value_casts(condition.operands()[1]);
      constant = constant_of(condition.operands()[0]);
      swapped = true;
    }
    if(variable->id() != ID_symbol || !constant.has_value())
      return true;
    const typet &type = variable->type();
    if(type.id() != ID_signedbv && type.id() != ID_unsignedbv)
      return true;
    // normalise to `variable <relation> constant`
    if(swapped)
    {
      if(relation == ID_lt)
        relation = ID_gt;
      else if(relation == ID_le)
        relation = ID_ge;
      else if(relation == ID_gt)
        relation = ID_lt;
      else if(relation == ID_ge)
        relation = ID_le;
    }
    if(negated)
    {
      if(relation == ID_lt)
        relation = ID_ge;
      else if(relation == ID_le)
        relation = ID_gt;
      else if(relation == ID_gt)
        relation = ID_le;
      else if(relation == ID_ge)
        relation = ID_lt;
      else if(relation == ID_equal)
        relation = ID_notequal;
      else
        relation = ID_equal;
    }
    const irep_idt &id = to_symbol_expr(*variable).get_identifier();
    boundt &b = state.bounds[id];
    const boundt initial = type_bound(type);
    if(!b.lower.has_value())
      b.lower = initial.lower;
    const std::string name = name_of(id);
    auto set_lower = [&](const mp_integer &value, const char *op)
    {
      if(!b.lower.has_value() || value > *b.lower)
      {
        b.lower = value;
        b.lower_guard = name + " " + op + " " + integer2string(*constant) +
                        " (" + where + ")";
      }
    };
    auto set_upper = [&](const mp_integer &value, const char *op)
    {
      if(!b.upper.has_value() || value < *b.upper)
      {
        b.upper = value;
        b.upper_guard = name + " " + op + " " + integer2string(*constant) +
                        " (" + where + ")";
      }
    };
    if(relation == ID_lt)
      set_upper(*constant - 1, "<");
    else if(relation == ID_le)
      set_upper(*constant, "<=");
    else if(relation == ID_gt)
      set_lower(*constant + 1, ">");
    else if(relation == ID_ge)
      set_lower(*constant, ">=");
    else if(relation == ID_equal)
    {
      set_lower(*constant, "==");
      set_upper(*constant, "==");
    }
    else if(b.lower.has_value() && *b.lower == *constant)
      set_lower(*constant + 1, "!=");
    else if(b.upper.has_value() && *b.upper == *constant)
      set_upper(*constant - 1, "!=");
    return !b.lower.has_value() || !b.upper.has_value() || *b.lower <= *b.upper;
  }

  void kill(bound_statet &state, const exprt &lhs) const
  {
    const exprt &root = perf_lhs_root(lhs);
    if(root.id() != ID_symbol)
      return;
    const irep_idt &id = to_symbol_expr(root).get_identifier();
    state.bounds.erase(id);
    if(parameters.count(id) != 0)
      state.modified.insert(id);
  }

  void assign(bound_statet &state, const exprt &lhs, const exprt &rhs) const
  {
    if(lhs.id() != ID_symbol)
    {
      kill(state, lhs);
      return;
    }
    const irep_idt &id = to_symbol_expr(lhs).get_identifier();
    if(parameters.count(id) != 0)
      state.modified.insert(id);
    const typet &type = lhs.type();
    if(type.id() != ID_signedbv && type.id() != ID_unsignedbv)
    {
      state.bounds.erase(id);
      return;
    }
    boundt b = eval(state, rhs);
    if(b.lower.has_value() || b.upper.has_value())
      state.bounds[id] = b;
    else
      state.bounds.erase(id);
  }

  /// Merge \p in into the state of \p t.
  /// \return true if the state changed
  bool merge(targett t, const bound_statet &in)
  {
    auto entry = states.find(t);
    if(entry == states.end())
    {
      states.emplace(t, in);
      return true;
    }
    bound_statet &s = entry->second;
    bool changed = false;
    const bool widen = ++s.updates > max_updates;
    for(auto it = s.bounds.begin(); it != s.bounds.end();)
    {
      const auto other = in.bounds.find(it->first);
      if(other == in.bounds.end())
      {
        it = s.bounds.erase(it);
        changed = true;
        continue;
      }
      boundt &b = it->second;
      const boundt &o = other->second;
      if(
        b.lower.has_value() &&
        (!o.lower.has_value() || *o.lower < *b.lower || widen))
      {
        if(!o.lower.has_value() || widen)
          b.lower.reset();
        else
        {
          b.lower = o.lower;
          b.lower_guard = o.lower_guard;
        }
        changed = true;
      }
      if(
        b.upper.has_value() &&
        (!o.upper.has_value() || *o.upper > *b.upper || widen))
      {
        if(!o.upper.has_value() || widen)
          b.upper.reset();
        else
        {
          b.upper = o.upper;
          b.upper_guard = o.upper_guard;
        }
        changed = true;
      }
      if(!b.lower.has_value() && !b.upper.has_value())
        it = s.bounds.erase(it);
      else
        ++it;
    }
    for(const auto &m : in.modified)
      changed |= s.modified.insert(m).second;
    return changed;
  }

  void run()
  {
    const auto &instructions = goto_function.body.instructions;
    if(instructions.empty())
      return;
    std::set<targett, goto_programt::target_less_than> worklist;
    states.emplace(instructions.begin(), bound_statet{});
    worklist.insert(instructions.begin());
    std::size_t steps = 0;
    const std::size_t max_steps = 40 * instructions.size() + 1000;
    while(!worklist.empty() && steps++ < max_steps)
    {
      const targett t = *worklist.begin();
      worklist.erase(worklist.begin());
      bound_statet s = states.at(t);
      s.updates = 0;
      const std::string where = location_text(t->source_location());
      if(t->is_goto())
      {
        const exprt &condition = t->condition();
        if(!condition.is_false())
        {
          bound_statet taken = s;
          if(
            assume(taken, condition, false, where) &&
            merge(t->get_target(), taken))
          {
            worklist.insert(t->get_target());
          }
        }
        if(!condition.is_true())
        {
          bound_statet fall = s;
          const auto next = std::next(t);
          if(
            next != instructions.end() &&
            assume(fall, condition, true, where) && merge(next, fall))
          {
            worklist.insert(next);
          }
        }
        continue;
      }
      if(t->is_end_function())
        continue;
      if(t->is_assign())
        assign(s, t->assign_lhs(), t->assign_rhs());
      else if(t->is_function_call())
      {
        if(t->call_lhs().is_not_nil())
          kill(s, t->call_lhs());
      }
      else if(t->is_decl())
        s.bounds.erase(t->decl_symbol().get_identifier());
      else if(t->is_dead())
        s.bounds.erase(t->dead_symbol().get_identifier());
      else if(t->is_assume())
      {
        if(!assume(s, t->condition(), false, where))
          continue;
      }
      if(t->is_throw())
        continue;
      const auto next = std::next(t);
      if(next != instructions.end() && merge(next, s))
        worklist.insert(next);
    }
  }
};

/// A call site: the calling function, the call, the callee and whether it
/// is a candidate of a call through a function pointer.
struct call_sitet
{
  irep_idt caller;
  goto_programt::const_targett call;
  irep_idt callee;
  bool through_pointer = false;
};

/// How a function's address is used.
struct address_uset
{
  /// Stored in a member of a struct (an operation table): `tag.member`.
  std::set<std::string> members;
  /// Passed to these functions (registration functions).
  std::set<irep_idt> registrars;
  /// Passed as the start routine to a thread-starting function, at these
  /// locations.
  std::vector<std::string> thread_starts;
  /// Other uses (assigned to a variable, compared, ...).
  bool other = false;
};

/// What the frequency search found.
struct frequencyt
{
  enum class kindt
  {
    NONE,
    EXPORTED,
    CALLBACK,
    LOOP,
    EVENT_LOOP
  };
  kindt kind = kindt::NONE;
  std::size_t depth = 0;
  /// The calls from the function where the evidence is down to the
  /// function of the operation.
  std::vector<perf_aspace_stept> path;
  /// The operation as seen in that function.
  perf_aspace_opt op;
  /// The evidence as text, and its location.
  std::string text;
  source_locationt location;
  /// Thread start routines on the path.
  std::string thread;
};

std::string as_string(frequencyt::kindt kind)
{
  switch(kind)
  {
  case frequencyt::kindt::NONE:
    return "none";
  case frequencyt::kindt::EXPORTED:
    return "exported";
  case frequencyt::kindt::CALLBACK:
    return "callback";
  case frequencyt::kindt::LOOP:
    return "loop";
  case frequencyt::kindt::EVENT_LOOP:
    return "event-loop";
  }
  UNREACHABLE;
}

/// \return how strongly the size of \p op suggests a waste: 2 if it may be
///   small, 0 if it is large, 1 if not known (for allocations: 2 if it is
///   always mapped, 1 if it is at least the threshold, 0 otherwise)
int size_rank(const perf_aspace_opt &op)
{
  if(op.kind == perf_aspace_kindt::ALLOC)
  {
    if(op.lower.has_value() && *op.lower >= perf_aspace_mmap_threshold_max)
      return 2;
    return op.lower.has_value() && *op.lower >= perf_aspace_mmap_threshold;
  }
  if(op.kind == perf_aspace_kindt::FD_OPEN)
    return 1;
  if(
    (op.lower.has_value() && *op.lower < perf_aspace_small_mapping) ||
    (op.upper.has_value() && *op.upper < perf_aspace_small_mapping))
  {
    return 2;
  }
  if(op.lower.has_value() && *op.lower >= perf_aspace_large_mapping)
    return 0;
  return 1;
}

/// The analysis of one model.
class aspace_analysist
{
public:
  using targett = goto_programt::const_targett;

  aspace_analysist(
    const goto_modelt &goto_model,
    const namespacet &ns,
    const perf_function_pointerst &function_pointers,
    const perf_summary_databaset &database)
    : goto_model{goto_model},
      ns{ns},
      function_pointers{function_pointers},
      database{database}
  {
    collect();
  }

  /// The operations a call of \p function may perform.
  const std::vector<perf_aspace_opt> &ops(const irep_idt &function);

  /// The operations of \p function that start in its own code: calls of
  /// primitives, or of functions without a body whose summary has them.
  std::vector<perf_aspace_opt> own_ops(const irep_idt &function);

  void findings(
    const std::optional<std::set<irep_idt>> &exported,
    std::vector<perf_findingt> &findings,
    std::vector<perf_findingt> &dropped,
    messaget &log);

  /// Read the client packages that start threads and call each function
  /// (lines `function<TAB>count<TAB>package,package,...`) from \p file.
  void read_threaded_clients(const std::string &file, messaget &log);

private:
  /// From read_threaded_clients: the packages per function name; whether a
  /// file was read.
  std::map<std::string, std::set<std::string>> threaded_clients;
  bool threaded_clients_known = false;
  /// \return the client packages that start threads and call an exported
  ///   function from which \p function is reached within max_depth calls
  ///   (\p function itself, and \p evidence, included), and the first such
  ///   function in \p via
  std::set<std::string> clients_with_threads(
    const irep_idt &function,
    const irep_idt &evidence,
    const std::optional<std::set<irep_idt>> &exported,
    std::string &via);
  const goto_modelt &goto_model;
  const namespacet &ns;
  const perf_function_pointerst &function_pointers;
  const perf_summary_databaset &database;

  std::map<irep_idt, std::vector<call_sitet>> call_sites;
  std::map<irep_idt, std::vector<call_sitet>> callers;
  std::map<irep_idt, address_uset> address_uses;
  /// The calls that start threads, as text.
  std::vector<std::string> thread_starts;
  std::set<irep_idt> init_only;
  bool library = false;

  std::map<irep_idt, std::vector<perf_aspace_opt>> memo;
  std::set<irep_idt> in_progress;
  /// Callbacks that release a mapping that the function registering them
  /// creates: their unmapping is part of that mapping's finding.
  std::set<irep_idt> release_callbacks;
  std::map<irep_idt, std::unique_ptr<size_boundst>> bounds_cache;
  std::map<irep_idt, std::unique_ptr<natural_loopst>> loops_cache;

  static const std::size_t max_ops = 24;
  static const std::size_t max_chain = 12;
  static const std::size_t max_fd_chain = 4;
  static const std::size_t max_depth = 6;
  static const std::size_t max_candidates = 32;

  const goto_functiont *body_of(const irep_idt &function) const
  {
    const auto &map = goto_model.goto_functions.function_map;
    const auto entry = map.find(function);
    if(entry == map.end() || !entry->second.body_available())
      return nullptr;
    return &entry->second;
  }

  const size_boundst &bounds(const irep_idt &function)
  {
    auto entry = bounds_cache.find(function);
    if(entry == bounds_cache.end())
    {
      entry =
        bounds_cache
          .emplace(
            function,
            std::make_unique<size_boundst>(function, *body_of(function), ns))
          .first;
    }
    return *entry->second;
  }

  const natural_loopst &loops(const irep_idt &function)
  {
    auto entry = loops_cache.find(function);
    if(entry == loops_cache.end())
    {
      auto l = std::make_unique<natural_loopst>();
      (*l)(body_of(function)->body);
      entry = loops_cache.emplace(function, std::move(l)).first;
    }
    return *entry->second;
  }

  /// \return the header of the innermost loop of \p function that can
  ///   iterate and contains \p t, if any
  std::optional<targett> loop_of(const irep_idt &function, targett t);

  /// \return true if the loop with header \p header waits for events
  bool event_loop(const irep_idt &function, targett header);

  /// \return the location of the loop with header \p header: the header's,
  ///   or the first one of an instruction of the loop that has a line
  source_locationt loop_location(const irep_idt &function, targett header);

  std::string text(const irep_idt &function, const exprt &expr) const
  {
    return from_expr(ns, function, expr);
  }

  /// \return the name of \p type in reports: the typedef name, or the tag
  std::string type_name(const typet &type) const
  {
    const irep_idt &typedef_name = type.get(ID_C_typedef);
    if(!typedef_name.empty())
      return id2string(typedef_name);
    if(type.id() == ID_struct_tag || type.id() == ID_union_tag)
    {
      std::string tag = id2string(to_tag_type(type).get_identifier());
      if(has_prefix(tag, "tag-#anon"))
        return "anonymous struct";
      if(has_prefix(tag, "tag-"))
        tag = tag.substr(4);
      return display_name(tag);
    }
    if(type.id() == ID_array)
      return type_name(to_array_type(type).element_type()) + "[]";
    return type.id_string();
  }

  /// \return true if \p function is not file-local
  bool is_public(const irep_idt &function) const
  {
    const symbolt *symbol = goto_model.symbol_table.lookup(function);
    return symbol != nullptr && !symbol->is_file_local;
  }

  std::string call_text(const irep_idt &function, targett call) const;

  void collect();
  void note_addresses(
    const exprt &expr,
    const std::optional<std::string> &member,
    const std::optional<irep_idt> &registrar,
    const std::string &where);
  void compute_init_only();
  /// The functions that a thread start routine may call (directly, or
  /// through function pointers with known candidates).
  std::set<irep_idt> in_threads;
  void compute_in_threads();

  std::optional<perf_aspace_opt>
  primitive_op(const irep_idt &function, targett call, const irep_idt &name);
  std::optional<perf_aspace_opt> lift(
    const perf_aspace_opt &op,
    const irep_idt &function,
    targett call,
    const irep_idt &callee,
    bool through_pointer);
  void add(std::vector<perf_aspace_opt> &ops, perf_aspace_opt op) const;

  frequencyt frequency(
    const irep_idt &function,
    targett site,
    const perf_aspace_opt &op,
    const std::optional<std::set<irep_idt>> &exported,
    std::vector<std::string> &other_evidence);
  std::vector<std::string> alternatives(
    const perf_aspace_opt &op,
    const frequencyt &frequency,
    const irep_idt &function,
    targett site);
  /// \return how a mapping that \p function makes at \p site is released
  ///   within one call of the function where \p frequency's evidence is:
  ///   a function on the path from there down to \p function also calls
  ///   a function that unmaps (libxcrypt's crypt_yescrypt_rn() maps the
  ///   region in yescrypt_kdf_body() and unmaps it in
  ///   yescrypt_free_local()), as text; empty if no function on the path
  ///   does
  std::string transient_release(
    const irep_idt &function,
    targett site,
    const frequencyt &frequency);

  /// The cache tests and change tests of a function, and its hit path.
  struct lazy_testst
  {
    std::vector<perf_cache_testt> tests;
    std::vector<std::string> texts;
    perf_target_sett hit;
  };
  std::map<irep_idt, lazy_testst> lazy_cache;
  /// \return the cache tests of \p function (perf_cache_tests.h) and its
  ///   change tests: jumps on a flag or predicate named for a change
  ///   (`if(ctrl->hw.changed)`, `if(source->vtable->needs_reopen(source))`),
  ///   whose miss edge is the one on which the flag is set; none for
  ///   functions with more than 3000 instructions
  const lazy_testst &lazy_tests(const irep_idt &function);
  /// \return why the operation that \p function performs at \p site runs
  ///   only when an object is absent or changed: a function on the path
  ///   from \p frequency's evidence down to \p function makes the call
  ///   that continues the path only on the miss side of a cache test or
  ///   the set side of a change test; empty otherwise
  std::string lazy_reason(
    const irep_idt &function,
    targett site,
    const frequencyt &frequency);
  /// \return the call of \p callee at \p location in \p function
  std::optional<targett> call_at(
    const irep_idt &function,
    const irep_idt &callee,
    const std::string &location) const;
};

std::string
aspace_analysist::call_text(const irep_idt &function, targett call) const
{
  std::string result;
  const exprt &f = call->call_function();
  if(f.id() == ID_symbol)
    result = display_name(to_symbol_expr(f).get_identifier());
  else
    result = text(function, f);
  result += '(';
  bool first = true;
  for(const auto &argument : call->call_arguments())
  {
    if(!first)
      result += ", ";
    first = false;
    result += text(function, argument);
  }
  return result + ')';
}

void aspace_analysist::note_addresses(
  const exprt &expr,
  const std::optional<std::string> &member,
  const std::optional<irep_idt> &registrar,
  const std::string &where)
{
  const exprt &e = skip_typecast(expr);
  const exprt *f = &e;
  if(f->id() == ID_address_of)
    f = &skip_typecast(to_address_of_expr(*f).object());
  if(f->id() == ID_symbol && f->type().id() == ID_code)
  {
    address_uset &use = address_uses[to_symbol_expr(*f).get_identifier()];
    if(member.has_value())
      use.members.insert(*member);
    else if(registrar.has_value())
      use.registrars.insert(*registrar);
    else
      use.other = true;
    return;
  }
  if(e.id() == ID_struct && e.type().id() == ID_struct_tag)
  {
    const struct_typet &type = ns.follow_tag(to_struct_tag_type(e.type()));
    const auto &components = type.components();
    const std::string prefix =
      (member.has_value() ? *member : type_name(e.type())) + ".";
    for(std::size_t i = 0; i < components.size() && i < e.operands().size();
        ++i)
    {
      note_addresses(
        e.operands()[i],
        prefix + id2string(components[i].get_name()),
        {},
        where);
    }
    return;
  }
  if(e.id() == ID_array && member.has_value())
  {
    for(const auto &op : e.operands())
      note_addresses(op, *member + "[]", {}, where);
    return;
  }
  if(e.id() == ID_union && e.operands().size() == 1)
  {
    note_addresses(
      e.operands().front(),
      id2string(to_union_expr(e).get_component_name()),
      {},
      where);
    return;
  }
  for(const auto &op : e.operands())
    note_addresses(op, {}, registrar, where);
}

void aspace_analysist::collect()
{
  const auto &functions = goto_model.goto_functions.function_map;
  const auto main = functions.find("main");
  library = main == functions.end() || !main->second.body_available();
  for(const auto &f : functions)
  {
    if(!f.second.body_available())
      continue;
    const auto &instructions = f.second.body.instructions;
    for(auto t = instructions.begin(); t != instructions.end(); ++t)
    {
      const std::string where = location_text(t->source_location());
      if(t->is_function_call())
      {
        const exprt &function = t->call_function();
        irep_idt callee;
        if(function.id() == ID_symbol)
        {
          callee = to_symbol_expr(function).get_identifier();
          call_sites[f.first].push_back({f.first, t, callee, false});
          callers[callee].push_back({f.first, t, callee, false});
        }
        else if(
          const auto targets =
            function_pointers.candidates(function, ns, max_candidates))
        {
          for(const auto &target : *targets)
          {
            call_sites[f.first].push_back({f.first, t, target, true});
            callers[target].push_back({f.first, t, target, true});
          }
        }
        const auto start =
          callee.empty() ? std::nullopt : thread_start_argument(callee);
        const auto &arguments = t->call_arguments();
        for(std::size_t i = 0; i < arguments.size(); ++i)
        {
          if(start.has_value() && i == *start)
          {
            const exprt *a = &skip_typecast(arguments[i]);
            if(a->id() == ID_address_of)
              a = &skip_typecast(to_address_of_expr(*a).object());
            if(a->id() == ID_symbol && a->type().id() == ID_code)
            {
              address_uses[to_symbol_expr(*a).get_identifier()]
                .thread_starts.push_back(
                  display_name(callee) + " in " + display_name(f.first) + " (" +
                  where + ")");
            }
          }
          note_addresses(
            arguments[i],
            {},
            callee.empty() ? std::optional<irep_idt>{}
                           : std::optional<irep_idt>{callee},
            where);
        }
        if(start.has_value())
        {
          thread_starts.push_back(
            display_name(callee) + " in " + display_name(f.first) + " (" +
            where + ")");
        }
      }
      else if(t->is_assign())
      {
        std::optional<std::string> member;
        const exprt &lhs = t->assign_lhs();
        if(lhs.id() == ID_member)
        {
          const exprt &compound = to_member_expr(lhs).compound();
          member = type_name(compound.type()) + "." +
                   id2string(to_member_expr(lhs).get_component_name());
        }
        note_addresses(t->assign_rhs(), member, {}, where);
      }
      else
      {
        t->apply(
          [&](const exprt &e)
          {
            e.visit_pre(
              [&](const exprt &sub)
              {
                if(sub.id() == ID_symbol && sub.type().id() == ID_code)
                  address_uses[to_symbol_expr(sub).get_identifier()].other =
                    true;
              });
          });
      }
    }
  }
  for(const auto &entry : goto_model.symbol_table.symbols)
  {
    const symbolt &symbol = entry.second;
    if(
      symbol.is_static_lifetime && !symbol.is_type &&
      symbol.type.id() != ID_code && symbol.value.is_not_nil())
    {
      note_addresses(
        symbol.value,
        display_name(symbol.base_name),
        {},
        location_text(symbol.location));
    }
  }
  compute_init_only();
  compute_in_threads();
}

void aspace_analysist::compute_in_threads()
{
  std::vector<irep_idt> work;
  for(const auto &use : address_uses)
  {
    if(!use.second.thread_starts.empty() && body_of(use.first) != nullptr)
    {
      if(in_threads.insert(use.first).second)
        work.push_back(use.first);
    }
  }
  while(!work.empty())
  {
    const irep_idt f = work.back();
    work.pop_back();
    const auto sites = call_sites.find(f);
    if(sites == call_sites.end())
      continue;
    for(const auto &s : sites->second)
    {
      if(body_of(s.callee) != nullptr && in_threads.insert(s.callee).second)
        work.push_back(s.callee);
    }
  }
}

void aspace_analysist::compute_init_only()
{
  const auto &functions = goto_model.goto_functions.function_map;
  std::vector<irep_idt> candidates;
  for(const auto &f : functions)
  {
    if(!f.second.body_available())
      continue;
    if(f.first == INITIALIZE_FUNCTION || is_init_name(f.first))
      init_only.insert(f.first);
    else if(library && is_public(f.first))
    {
      // an entry point of the library
    }
    else if(f.first != "main" && callers.count(f.first) != 0)
    {
      const auto use = address_uses.find(f.first);
      bool init_callback = false;
      if(use != address_uses.end())
      {
        // a callback only registered for start-up is init-only
        init_callback = !use->second.registrars.empty() &&
                        use->second.members.empty() && !use->second.other &&
                        use->second.thread_starts.empty() &&
                        std::all_of(
                          use->second.registrars.begin(),
                          use->second.registrars.end(),
                          is_init_registrar);
        if(!init_callback)
          continue;
      }
      if(init_callback)
        init_only.insert(f.first);
      else
        candidates.push_back(f.first);
    }
  }
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &f : candidates)
    {
      if(init_only.count(f) != 0)
        continue;
      bool all = true;
      for(const auto &site : callers.at(f))
      {
        if(init_only.count(site.caller) != 0)
          continue;
        if(site.caller == "main" && !loop_of(site.caller, site.call))
          continue;
        all = false;
        break;
      }
      if(all)
      {
        init_only.insert(f);
        changed = true;
      }
    }
  }
}

std::optional<aspace_analysist::targett>
aspace_analysist::loop_of(const irep_idt &function, targett t)
{
  const natural_loopst &l = loops(function);
  std::optional<targett> best;
  std::size_t best_size = 0;
  for(const auto &loop : l.loop_map)
  {
    if(!loop.second.contains(t))
      continue;
    bool iterates = false;
    for(const auto &i : loop.second)
    {
      if(
        i->is_backwards_goto() && i->get_target() == loop.first &&
        !simplify_expr(i->condition(), ns).is_false())
      {
        iterates = true;
        break;
      }
    }
    if(!iterates)
      continue;
    if(!best.has_value() || loop.second.size() < best_size)
    {
      best = loop.first;
      best_size = loop.second.size();
    }
  }
  return best;
}

bool aspace_analysist::event_loop(const irep_idt &function, targett header)
{
  const natural_loopst &l = loops(function);
  const auto loop = l.loop_map.find(header);
  if(loop == l.loop_map.end())
    return false;
  for(const auto &t : loop->second)
  {
    if(
      t->is_function_call() && t->call_function().id() == ID_symbol &&
      is_event_wait(to_symbol_expr(t->call_function()).get_identifier()))
    {
      return true;
    }
  }
  return false;
}

source_locationt
aspace_analysist::loop_location(const irep_idt &function, targett header)
{
  if(!header->source_location().get_line().empty())
    return header->source_location();
  const natural_loopst &l = loops(function);
  const auto loop = l.loop_map.find(header);
  if(loop == l.loop_map.end())
    return header->source_location();
  std::optional<targett> first;
  for(const auto &t : loop->second)
  {
    if(
      !t->source_location().get_line().empty() &&
      (!first.has_value() || t->location_number < (*first)->location_number))
    {
      first = t;
    }
  }
  return first.has_value() ? (*first)->source_location()
                           : header->source_location();
}

std::optional<perf_aspace_opt> aspace_analysist::primitive_op(
  const irep_idt &function,
  targett call,
  const irep_idt &name)
{
  const primitivet *p = primitive_of(name);
  if(p == nullptr)
    return {};
  const auto &arguments = call->call_arguments();
  perf_aspace_opt op;
  op.kind = p->kind;
  op.primitive = name;
  op.chain.push_back(
    {function, name, location_text(call->source_location()), false});
  auto constant_argument = [&](std::size_t i) -> std::optional<mp_integer>
  {
    if(i >= arguments.size())
      return {};
    const exprt s = simplify_expr(arguments[i], ns);
    if(!s.is_constant())
      return {};
    return numeric_cast<mp_integer>(to_constant_expr(s));
  };
  if(p->advice.has_value())
  {
    // MADV_DONTNEED, MADV_FREE, MADV_REMOVE drop pages: TLB shoot-downs
    const auto advice = constant_argument(*p->advice);
    if(!advice.has_value() || (*advice != 4 && *advice != 8 && *advice != 9))
      return {};
    op.notes.push_back("advice " + integer2string(*advice));
  }
  if(p->kind == perf_aspace_kindt::MAP && p->fd.has_value())
  {
    const auto fd = constant_argument(*p->fd);
    const auto flags = constant_argument(*p->flags);
    // MAP_ANONYMOUS is 0x20 on Linux
    op.file_backed = !(fd.has_value() && *fd == -1) &&
                     !(flags.has_value() && (*flags / 32) % 2 == 1);
  }
  if(p->size.has_value() && *p->size < arguments.size())
  {
    const size_boundst &b = bounds(function);
    exprt size = arguments[*p->size];
    if(p->factor.has_value() && *p->factor < arguments.size())
      size = mult_exprt{
        typecast_exprt::conditional_cast(size, size_type()),
        typecast_exprt::conditional_cast(arguments[*p->factor], size_type())};
    else
      op.size_parameter = b.parameter_of(call, size);
    const boundt bound = b.eval(call, size);
    op.lower = bound.lower;
    op.upper = bound.upper;
    for(const auto *g : {&bound.lower_guard, &bound.upper_guard})
    {
      if(!g->empty() && !has_prefix(*g, "constant "))
        op.guards.push_back(display_name(function) + ": " + *g);
    }
    op.size_text = text(function, size);
  }
  if(
    op.kind == perf_aspace_kindt::ALLOC && !op.size_parameter.has_value() &&
    !(op.lower.has_value() && *op.lower >= perf_aspace_mmap_threshold))
  {
    // served by the arena, not by mmap
    return {};
  }
  if(
    op.kind == perf_aspace_kindt::BRK && op.upper.has_value() &&
    *op.upper == 0 && op.lower.has_value() && *op.lower == 0)
  {
    // sbrk(0) reads the break; glibc answers it without a system call
    return {};
  }
  return op;
}

std::optional<perf_aspace_opt> aspace_analysist::lift(
  const perf_aspace_opt &op,
  const irep_idt &function,
  targett call,
  const irep_idt &callee,
  bool through_pointer)
{
  if(op.chain.size() >= max_chain)
    return {};
  if(op.kind == perf_aspace_kindt::FD_OPEN && op.chain.size() >= max_fd_chain)
    return {};
  perf_aspace_opt result = op;
  result.chain.insert(
    result.chain.begin(),
    perf_aspace_stept{
      function,
      callee,
      location_text(call->source_location()),
      through_pointer});
  if(op.size_parameter.has_value())
  {
    const auto &arguments = call->call_arguments();
    result.size_parameter.reset();
    if(*op.size_parameter < arguments.size())
    {
      const exprt &argument = arguments[*op.size_parameter];
      const size_boundst &b = bounds(function);
      const boundt bound = b.eval(call, argument);
      if(
        bound.lower.has_value() &&
        (!result.lower.has_value() || *bound.lower >= *result.lower))
      {
        result.lower = bound.lower;
        if(
          !bound.lower_guard.empty() &&
          !has_prefix(bound.lower_guard, "constant "))
        {
          result.guards.push_back(
            display_name(function) + ": " + bound.lower_guard);
        }
      }
      if(
        bound.upper.has_value() &&
        (!result.upper.has_value() || *bound.upper <= *result.upper))
      {
        result.upper = bound.upper;
        if(
          !bound.upper_guard.empty() &&
          !has_prefix(bound.upper_guard, "constant "))
        {
          result.guards.push_back(
            display_name(function) + ": " + bound.upper_guard);
        }
      }
      result.size_parameter = b.parameter_of(call, argument);
      result.size_text = text(function, argument);
    }
    else
      result.size_text.clear();
  }
  if(
    result.lower.has_value() && result.upper.has_value() &&
    *result.lower > *result.upper)
  {
    return {};
  }
  if(
    result.kind == perf_aspace_kindt::ALLOC &&
    !result.size_parameter.has_value() &&
    !(result.lower.has_value() && *result.lower >= perf_aspace_mmap_threshold))
  {
    return {};
  }
  return result;
}

void aspace_analysist::add(
  std::vector<perf_aspace_opt> &ops,
  perf_aspace_opt op) const
{
  if(ops.size() >= max_ops)
    return;
  for(const auto &o : ops)
  {
    if(!(o < op) && !(op < o))
      return;
  }
  ops.push_back(std::move(op));
}

std::vector<perf_aspace_opt> aspace_analysist::own_ops(const irep_idt &function)
{
  std::vector<perf_aspace_opt> result;
  const auto sites = call_sites.find(function);
  if(sites == call_sites.end())
    return result;
  for(const auto &site : sites->second)
  {
    if(site.through_pointer)
      continue;
    if(auto op = primitive_op(function, site.call, site.callee))
    {
      add(result, std::move(*op));
      continue;
    }
    if(body_of(site.callee) != nullptr)
      continue;
    if(const auto *summary = database.find(site.callee))
    {
      for(const auto &o : summary->address_space_ops)
      {
        if(auto lifted = lift(o, function, site.call, site.callee, false))
          add(result, std::move(*lifted));
      }
    }
  }
  return result;
}

const std::vector<perf_aspace_opt> &
aspace_analysist::ops(const irep_idt &function)
{
  static const std::vector<perf_aspace_opt> none;
  const auto done = memo.find(function);
  if(done != memo.end())
    return done->second;
  if(body_of(function) == nullptr || !in_progress.insert(function).second)
    return none;
  std::vector<perf_aspace_opt> result = own_ops(function);
  const auto sites = call_sites.find(function);
  if(sites != call_sites.end())
  {
    for(const auto &site : sites->second)
    {
      if(primitive_of(site.callee) != nullptr)
        continue;
      if(body_of(site.callee) == nullptr)
      {
        if(!site.through_pointer)
          continue;
        if(const auto *summary = database.find(site.callee))
        {
          for(const auto &o : summary->address_space_ops)
          {
            if(auto lifted = lift(o, function, site.call, site.callee, true))
              add(result, std::move(*lifted));
          }
        }
        continue;
      }
      // copy: ops() may add to memo
      const std::vector<perf_aspace_opt> callee_ops = ops(site.callee);
      for(const auto &o : callee_ops)
      {
        if(
          auto lifted =
            lift(o, function, site.call, site.callee, site.through_pointer))
        {
          add(result, std::move(*lifted));
        }
      }
    }
  }
  // a mapping that a callback registered here releases (a pool cleanup)
  for(auto &op : result)
  {
    if(
      op.kind != perf_aspace_kindt::MAP || op.chain.size() != 1 ||
      sites == call_sites.end())
    {
      continue;
    }
    for(const auto &site : sites->second)
    {
      for(const auto &argument : site.call->call_arguments())
      {
        const exprt *a = &skip_typecast(argument);
        if(a->id() == ID_address_of)
          a = &skip_typecast(to_address_of_expr(*a).object());
        if(a->id() != ID_symbol || a->type().id() != ID_code)
          continue;
        const irep_idt &callback = to_symbol_expr(*a).get_identifier();
        if(callback == function)
          continue;
        for(const auto &o : ops(callback))
        {
          if(o.kind == perf_aspace_kindt::UNMAP)
          {
            release_callbacks.insert(callback);
            op.notes.push_back(
              "released by " + display_name(callback) + " (" +
              id2string(o.primitive) + " at " + o.chain.back().location +
              "), registered with " + display_name(site.callee) + " at " +
              location_text(site.call->source_location()));
            break;
          }
        }
      }
    }
  }
  in_progress.erase(function);
  return memo.emplace(function, std::move(result)).first->second;
}

frequencyt aspace_analysist::frequency(
  const irep_idt &function,
  targett site,
  const perf_aspace_opt &op,
  const std::optional<std::set<irep_idt>> &exported,
  std::vector<std::string> &other_evidence)
{
  frequencyt best;
  auto add_evidence = [&other_evidence](const std::string &text)
  {
    if(
      other_evidence.size() < 5 &&
      std::find(other_evidence.begin(), other_evidence.end(), text) ==
        other_evidence.end())
    {
      other_evidence.push_back(text);
    }
  };
  auto consider = [&](frequencyt candidate)
  {
    // an allocation counts on a path where it is at least the threshold
    if(
      op.kind == perf_aspace_kindt::ALLOC &&
      !(candidate.op.lower.has_value() &&
        *candidate.op.lower >= perf_aspace_mmap_threshold))
    {
      return;
    }
    // by the kind of evidence, then the smallest size, then the depth
    const int size = size_rank(candidate.op);
    const int best_size = size_rank(best.op);
    if(
      candidate.kind > best.kind ||
      (candidate.kind == best.kind &&
       candidate.kind != frequencyt::kindt::NONE &&
       (size > best_size ||
        (size == best_size && candidate.depth < best.depth))))
    {
      if(best.kind != frequencyt::kindt::NONE)
        add_evidence(best.text);
      best = std::move(candidate);
    }
    else
      add_evidence(candidate.text);
  };
  struct nodet
  {
    irep_idt function;
    perf_aspace_opt op;
    std::size_t depth;
    std::vector<perf_aspace_stept> path;
  };
  std::vector<nodet> queue{{function, op, 0, {}}};
  // a function is visited again if the size is bounded differently there
  using visitt = std::tuple<
    irep_idt,
    std::optional<std::size_t>,
    std::optional<mp_integer>,
    std::optional<mp_integer>>;
  std::set<visitt> seen{{function, op.size_parameter, op.lower, op.upper}};
  std::string thread;
  auto loop_evidence = [&](
                         const irep_idt &f,
                         targett t,
                         const perf_aspace_opt &o,
                         std::size_t depth,
                         const std::vector<perf_aspace_stept> &path)
  {
    const auto header = loop_of(f, t);
    if(!header.has_value())
      return;
    frequencyt candidate;
    candidate.kind = event_loop(f, *header) ? frequencyt::kindt::EVENT_LOOP
                                            : frequencyt::kindt::LOOP;
    candidate.depth = depth;
    candidate.path = path;
    candidate.op = o;
    candidate.location = loop_location(f, *header);
    candidate.text =
      std::string{
        candidate.kind == frequencyt::kindt::EVENT_LOOP
          ? "in the event loop of "
          : "in the loop of "} +
      display_name(f) + " at " + location_text(candidate.location);
    consider(std::move(candidate));
  };
  loop_evidence(function, site, op, 0, {});
  for(std::size_t next = 0; next < queue.size() && next < 400; ++next)
  {
    // copy: the queue grows
    const nodet node = queue[next];
    const auto use = address_uses.find(node.function);
    if(use != address_uses.end())
    {
      if(!use->second.thread_starts.empty() && thread.empty())
      {
        thread = display_name(node.function) + " is the start routine of " +
                 use->second.thread_starts.front();
      }
      std::string as;
      if(!use->second.members.empty())
        as = "stored in " + *use->second.members.begin();
      else
      {
        for(const auto &registrar : use->second.registrars)
        {
          if(thread_start_argument(registrar).has_value())
            continue;
          as = "passed to " + display_name(registrar);
          break;
        }
      }
      if(!as.empty() && init_only.count(node.function) == 0)
      {
        frequencyt candidate;
        candidate.kind = frequencyt::kindt::CALLBACK;
        candidate.depth = node.depth;
        candidate.path = node.path;
        candidate.op = node.op;
        const goto_functiont *body = body_of(node.function);
        if(body != nullptr && !body->body.instructions.empty())
          candidate.location =
            body->body.instructions.front().source_location();
        candidate.text =
          "callback " + display_name(node.function) + " (" + as + ")";
        consider(std::move(candidate));
      }
    }
    if(
      library &&
      (exported.has_value() ? exported->count(node.function) != 0
                            : is_public(node.function)) &&
      init_only.count(node.function) == 0)
    {
      frequencyt candidate;
      candidate.kind = frequencyt::kindt::EXPORTED;
      candidate.depth = node.depth;
      candidate.path = node.path;
      candidate.op = node.op;
      const goto_functiont *body = body_of(node.function);
      if(body != nullptr && !body->body.instructions.empty())
        candidate.location = body->body.instructions.front().source_location();
      candidate.text = "exported " + display_name(node.function);
      consider(std::move(candidate));
    }
    if(node.depth >= max_depth)
      continue;
    const auto sites = callers.find(node.function);
    if(sites == callers.end())
      continue;
    for(const auto &s : sites->second)
    {
      if(init_only.count(s.caller) != 0)
        continue;
      if(s.caller == "main" && !loop_of(s.caller, s.call).has_value())
        continue;
      auto lifted =
        lift(node.op, s.caller, s.call, node.function, s.through_pointer);
      if(!lifted.has_value())
        continue;
      std::vector<perf_aspace_stept> path = node.path;
      path.insert(path.begin(), lifted->chain.front());
      loop_evidence(s.caller, s.call, *lifted, node.depth + 1, path);
      if(seen
           .insert(
             {s.caller, lifted->size_parameter, lifted->lower, lifted->upper})
           .second)
      {
        queue.push_back({s.caller, *lifted, node.depth + 1, std::move(path)});
      }
    }
  }
  best.thread = thread;
  return best;
}

std::vector<std::string> aspace_analysist::alternatives(
  const perf_aspace_opt &op,
  const frequencyt &frequency,
  const irep_idt &function,
  targett site)
{
  std::vector<std::string> result;
  std::vector<irep_idt> functions{function};
  for(const auto &step : frequency.path)
    functions.push_back(step.function);
  for(const auto &step : op.chain)
  {
    if(body_of(step.function) != nullptr)
      functions.push_back(step.function);
  }
  std::set<irep_idt> done;
  for(const auto &f : functions)
  {
    if(!done.insert(f).second || body_of(f) == nullptr)
      continue;
    const auto sites = call_sites.find(f);
    if(sites == call_sites.end())
      continue;
    for(const auto &s : sites->second)
    {
      if(s.through_pointer)
        continue;
      const bool read = op.kind == perf_aspace_kindt::MAP && op.file_backed &&
                        is_read(s.callee);
      const bool freed = op.kind == perf_aspace_kindt::ALLOC && f == function &&
                         is_free(s.callee);
      const bool closed = op.kind == perf_aspace_kindt::FD_OPEN &&
                          f == function && is_close(s.callee);
      if(!read && !freed && !closed)
        continue;
      result.push_back(
        std::string{
          read    ? "the code also reads: "
          : freed ? "freed in the same function (a buffer could be reused): "
                  : "closed in the same function (a descriptor cache would "
                    "avoid both): "} +
        display_name(s.callee) + " in " + display_name(f) + " at " +
        location_text(s.call->source_location()));
      if(result.size() >= 3)
        return result;
    }
  }
  // a pool to allocate from
  if(op.kind == perf_aspace_kindt::ALLOC)
  {
    const symbolt *symbol = nullptr;
    if(!ns.lookup(function, symbol) && symbol->type.id() == ID_code)
    {
      for(const auto &p : to_code_type(symbol->type).parameters())
      {
        if(
          p.type().id() == ID_pointer &&
          to_pointer_type(p.type()).base_type().id() == ID_struct_tag)
        {
          const std::string tag =
            id2string(to_struct_tag_type(to_pointer_type(p.type()).base_type())
                        .get_identifier());
          if(tag.find("pool") != std::string::npos)
          {
            result.push_back(
              "a pool is passed in (parameter " + id2string(p.get_base_name()) +
              ")");
            break;
          }
        }
      }
    }
  }
  (void)site;
  return result;
}

std::string aspace_analysist::transient_release(
  const irep_idt &function,
  targett site,
  const frequencyt &frequency)
{
  // the functions on the path, each with its call that continues the path
  std::vector<std::pair<irep_idt, std::optional<targett>>> levels;
  for(const auto &step : frequency.path)
  {
    levels.emplace_back(
      step.function, call_at(step.function, step.callee, step.location));
  }
  levels.emplace_back(function, site);
  const std::string evidence = display_name(levels.front().first);
  for(const auto &level : levels)
  {
    const goto_functiont *body = body_of(level.first);
    const auto sites = call_sites.find(level.first);
    if(
      body == nullptr || !level.second.has_value() || sites == call_sites.end())
    {
      continue;
    }
    // the calls of the function that unmap, with a description
    std::map<targett, std::string, goto_programt::target_less_than> unmaps;
    for(const auto &s : sites->second)
    {
      if(s.call == *level.second)
        continue;
      const std::string where = display_name(level.first) + " calls " +
                                display_name(s.callee) + " at " +
                                location_text(s.call->source_location());
      const primitivet *p = primitive_of(display_name(s.callee));
      if(p != nullptr)
      {
        if(p->kind == perf_aspace_kindt::UNMAP)
          unmaps.emplace(s.call, where);
        continue;
      }
      std::vector<perf_aspace_opt> callee_ops;
      if(body_of(s.callee) != nullptr)
        callee_ops = ops(s.callee);
      else if(const auto *summary = database.find(s.callee))
        callee_ops = summary->address_space_ops;
      for(const auto &o : callee_ops)
      {
        if(o.kind == perf_aspace_kindt::UNMAP)
        {
          unmaps.emplace(
            s.call,
            where + " (" + id2string(o.primitive) + " at " +
              o.chain.back().location + ")");
          break;
        }
      }
    }
    if(unmaps.empty())
      continue;
    // every path from the call to the end of the function unmaps (an
    // unmapping on error paths only, as a cleanup after a failed check,
    // does not make the mapping transient)
    std::set<targett, goto_programt::target_less_than> visited;
    std::vector<targett> work{std::next(*level.second)};
    bool escapes = false;
    std::string first;
    while(!work.empty() && !escapes)
    {
      const targett t = work.back();
      work.pop_back();
      if(t == body->body.instructions.end() || !visited.insert(t).second)
        continue;
      const auto u = unmaps.find(t);
      if(u != unmaps.end())
      {
        if(first.empty())
          first = u->second;
        continue;
      }
      if(t->is_end_function())
      {
        escapes = true;
        break;
      }
      for(const auto &next : body->body.get_successors(t))
        work.push_back(next);
    }
    if(!escapes && !first.empty())
      return "unmapped before " + evidence + " returns: " + first;
  }
  return {};
}

/// \return true if the identifier \p name has a word that names a change
///   of what a mapping holds (changed, dirty, invalid, stale, reopen,
///   reload, flagged, expired, outdated, needs)
bool is_change_name(const std::string &name)
{
  static const std::set<std::string> words = {
    "changed",
    "dirty",
    "invalid",
    "invalidated",
    "stale",
    "reopen",
    "reload",
    "flagged",
    "expired",
    "outdated",
    "needs"};
  for(const auto &word : words_of(name))
  {
    if(words.count(word) != 0)
      return true;
  }
  return false;
}

/// \return the successor of the conditional jump \p t on which the flag
///   or predicate that its condition tests is set (non-zero), if the
///   condition is such a test
std::optional<goto_programt::const_targett>
set_edge(goto_programt::const_targett t)
{
  bool negated = false;
  const exprt *c = &skip_typecast(t->condition());
  while(c->id() == ID_not)
  {
    negated = !negated;
    c = &skip_typecast(to_not_expr(*c).op());
  }
  bool set_if_true = true;
  if(c->id() == ID_equal || c->id() == ID_notequal)
  {
    const auto &r = to_binary_relation_expr(*c);
    const exprt &lhs = skip_typecast(r.lhs());
    const exprt &rhs = skip_typecast(r.rhs());
    if(
      !(lhs.is_constant() && lhs.is_zero()) &&
      !(rhs.is_constant() && rhs.is_zero()))
    {
      return {};
    }
    set_if_true = c->id() == ID_notequal;
  }
  else if(
    c->id() != ID_symbol && c->id() != ID_member && c->id() != ID_dereference)
  {
    return {};
  }
  if(negated)
    set_if_true = !set_if_true;
  return set_if_true ? t->get_target() : std::next(t);
}

const aspace_analysist::lazy_testst &
aspace_analysist::lazy_tests(const irep_idt &function)
{
  const auto known = lazy_cache.find(function);
  if(known != lazy_cache.end())
    return known->second;
  lazy_testst result;
  const goto_functiont *f = body_of(function);
  if(
    f != nullptr && !f->body.instructions.empty() &&
    f->body.instructions.size() <= 3000)
  {
    const auto &body = f->body;
    // (lock operations and reports fill nothing)
    const auto no_fill = [](targett t)
    {
      const exprt &callee = t->call_function();
      if(callee.id() != ID_symbol)
        return false;
      const std::string name =
        display_name(to_symbol_expr(callee).identifier());
      for(const auto &word : words_of(name))
      {
        if(
          word == "lock" || word == "unlock" || word == "log" ||
          word == "printf")
          return true;
      }
      return false;
    };
    result.tests = perf_find_cache_tests(
      body, nullptr, body.instructions.begin(), ns, no_fill);
    for(const auto &test : result.tests)
      result.texts.push_back(
        "cache test " + perf_cache_test_text(test, ns, function));
    // the local variables that hold the result of a call of a function, or
    // a function pointer member, named for a change
    std::set<irep_idt> change_results;
    for(const auto &t : body.instructions)
    {
      if(!t.is_function_call() || t.call_lhs().id() != ID_symbol)
        continue;
      bool change = false;
      t.call_function().visit_pre(
        [&change](const exprt &e)
        {
          if(e.id() == ID_symbol)
            change |=
              is_change_name(display_name(to_symbol_expr(e).identifier()));
          else if(e.id() == ID_member)
            change |=
              is_change_name(id2string(to_member_expr(e).get_component_name()));
        });
      if(change)
        change_results.insert(to_symbol_expr(t.call_lhs()).identifier());
    }
    for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
    {
      if(!t->is_goto() || t->condition().is_true())
        continue;
      bool change = false;
      t->condition().visit_pre(
        [&](const exprt &e)
        {
          if(e.id() == ID_member)
            change |=
              is_change_name(id2string(to_member_expr(e).get_component_name()));
          else if(e.id() == ID_symbol)
          {
            const irep_idt &id = to_symbol_expr(e).identifier();
            change |=
              change_results.count(id) != 0 ||
              (e.type().id() != ID_code && is_change_name(display_name(id)));
          }
        });
      if(!change)
        continue;
      const auto set = set_edge(t);
      if(!set.has_value() || *set == body.instructions.end())
        continue;
      result.tests.push_back({t, *set, t});
      result.texts.push_back(
        "change test " + text(function, t->condition()) + " (" +
        location_text(t->source_location()) + ")");
    }
    if(!result.tests.empty())
    {
      result.hit =
        perf_hit_path(body, nullptr, body.instructions.begin(), result.tests);
    }
  }
  return lazy_cache[function] = std::move(result);
}

void aspace_analysist::read_threaded_clients(
  const std::string &file,
  messaget &log)
{
  std::ifstream in{file};
  if(!in)
  {
    log.warning() << "perf-findings: cannot read threaded clients from '"
                  << file << "'" << messaget::eom;
    return;
  }
  threaded_clients_known = true;
  std::string line;
  while(std::getline(in, line))
  {
    std::istringstream fields{line};
    std::string function, count, packages;
    if(!std::getline(fields, function, '\t') || function.empty())
      continue;
    std::getline(fields, count, '\t');
    std::getline(fields, packages, '\t');
    auto &set = threaded_clients[function];
    std::istringstream names{packages};
    std::string name;
    while(std::getline(names, name, ','))
    {
      if(!name.empty())
        set.insert(name);
    }
    if(set.empty())
    {
      const long n = std::strtol(count.c_str(), nullptr, 10);
      for(long i = 0; i < n; ++i)
        set.insert("#" + std::to_string(i + 1));
    }
    if(set.empty())
      threaded_clients.erase(function);
  }
}

std::set<std::string> aspace_analysist::clients_with_threads(
  const irep_idt &function,
  const irep_idt &evidence,
  const std::optional<std::set<irep_idt>> &exported,
  std::string &via)
{
  std::set<std::string> result;
  // (by the goto name: libraries that rename their functions internally
  // export them under other ELF names, which the client file maps)
  auto note = [&](const irep_idt &f)
  {
    if(!is_public(f) && !(exported.has_value() && exported->count(f) != 0))
      return;
    const auto clients = threaded_clients.find(display_name(f));
    if(clients == threaded_clients.end())
      return;
    if(via.empty())
      via = display_name(f);
    result.insert(clients->second.begin(), clients->second.end());
  };
  note(evidence);
  std::set<irep_idt> seen{function};
  std::vector<std::pair<irep_idt, std::size_t>> queue{{function, 0}};
  for(std::size_t next = 0; next < queue.size() && next < 400; ++next)
  {
    const irep_idt f = queue[next].first;
    note(f);
    if(queue[next].second >= max_depth)
      continue;
    const auto sites = callers.find(f);
    if(sites == callers.end())
      continue;
    for(const auto &s : sites->second)
    {
      if(seen.insert(s.caller).second)
        queue.emplace_back(s.caller, queue[next].second + 1);
    }
  }
  return result;
}

std::optional<goto_programt::const_targett> aspace_analysist::call_at(
  const irep_idt &function,
  const irep_idt &callee,
  const std::string &location) const
{
  const auto sites = call_sites.find(function);
  if(sites == call_sites.end())
    return {};
  for(const auto &s : sites->second)
  {
    if(
      s.callee == callee &&
      location_text(s.call->source_location()) == location)
    {
      return s.call;
    }
  }
  return {};
}

std::string aspace_analysist::lazy_reason(
  const irep_idt &function,
  targett site,
  const frequencyt &frequency)
{
  std::vector<std::pair<irep_idt, std::optional<targett>>> levels;
  for(const auto &step : frequency.path)
  {
    levels.emplace_back(
      step.function, call_at(step.function, step.callee, step.location));
  }
  levels.emplace_back(function, site);
  for(const auto &level : levels)
  {
    if(!level.second.has_value())
      continue;
    const lazy_testst &lazy = lazy_tests(level.first);
    if(lazy.tests.empty() || lazy.hit.count(*level.second) != 0)
      continue;
    return display_name(level.first) + " makes the call at " +
           location_text((*level.second)->source_location()) +
           " only on a miss or a change: " + lazy.texts.front();
  }
  return {};
}

/// \return the size of \p op as text
std::string size_text(const perf_aspace_opt &op)
{
  if(op.kind == perf_aspace_kindt::FD_OPEN)
    return "a file descriptor";
  std::string result = op.size_text.empty() ? std::string{"an unknown number"}
                                            : "`" + op.size_text + "`";
  result += " bytes";
  if(op.lower.has_value() && op.upper.has_value())
  {
    result += " (" + integer2string(*op.lower) +
              " <= size <= " + integer2string(*op.upper) + ")";
  }
  else if(op.lower.has_value())
    result += " (size >= " + integer2string(*op.lower) + ")";
  else if(op.upper.has_value())
    result += " (size <= " + integer2string(*op.upper) + ")";
  return result;
}

/// \return the path from the evidence's function down to the primitive
std::string path_text(const frequencyt &frequency, const perf_aspace_opt &op)
{
  std::string result;
  std::vector<perf_aspace_stept> steps = frequency.path;
  steps.insert(steps.end(), op.chain.begin(), op.chain.end());
  if(steps.empty())
    return result;
  result = display_name(steps.front().function);
  for(const auto &s : steps)
  {
    result += " -> " + display_name(s.callee) + " (" + s.location +
              (s.through_pointer ? ", through a function pointer" : "") + ")";
  }
  return result;
}

/// The rank of a finding: larger is more important.
int rank_of(
  const perf_aspace_opt &op,
  frequencyt::kindt frequency,
  perf_size_categoryt category,
  bool library)
{
  // a mapping first: its release is usually elsewhere and reported too
  int kind = 1;
  switch(op.kind)
  {
  case perf_aspace_kindt::MAP:
    kind = 5;
    break;
  case perf_aspace_kindt::REMAP:
  case perf_aspace_kindt::PROTECT:
  case perf_aspace_kindt::ADVISE:
  case perf_aspace_kindt::BRK:
    kind = 4;
    break;
  case perf_aspace_kindt::ALLOC:
    kind = 3;
    break;
  case perf_aspace_kindt::UNMAP:
    kind = 2;
    break;
  case perf_aspace_kindt::FD_OPEN:
    kind = 1;
    break;
  }
  const int size = category == perf_size_categoryt::LARGE     ? 3
                   : category == perf_size_categoryt::UNKNOWN ? 2
                                                              : 1;
  return kind * 1000 + size * 100 + static_cast<int>(frequency) * 10 +
         (library ? 0 : 1);
}
} // namespace

void aspace_analysist::findings(
  const std::optional<std::set<irep_idt>> &exported,
  std::vector<perf_findingt> &findings_out,
  std::vector<perf_findingt> &dropped,
  messaget &log)
{
  struct rankedt
  {
    double rank;
    std::string key;
    perf_findingt record;
  };
  std::vector<rankedt> ranked;
  std::size_t operations = 0;
  std::size_t unreported = 0;
  // find the callbacks that release mappings first
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!f.second.body_available())
      continue;
    for(const auto &op : own_ops(f.first))
    {
      if(op.kind == perf_aspace_kindt::MAP)
      {
        ops(f.first);
        break;
      }
    }
  }
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!f.second.body_available())
      continue;
    // the bodies of primitives (glibc's fortified inline `open`) are the
    // primitive
    if(primitive_of(display_name(f.first)) != nullptr)
      continue;
    const std::vector<perf_aspace_opt> own = own_ops(f.first);
    // an unmapping in a function that also maps is part of that finding
    std::vector<std::string> unmaps;
    bool maps = false;
    for(const auto &op : own)
    {
      if(op.kind == perf_aspace_kindt::UNMAP)
      {
        unmaps.push_back(
          display_name(op.chain.front().callee) + " at " +
          op.chain.front().location);
      }
      maps |= op.kind == perf_aspace_kindt::MAP;
    }
    for(const auto &op : own)
    {
      ++operations;
      if(
        op.kind == perf_aspace_kindt::UNMAP &&
        (maps || release_callbacks.count(f.first) != 0))
      {
        continue;
      }
      const bool map_like = op.kind != perf_aspace_kindt::ALLOC &&
                            op.kind != perf_aspace_kindt::FD_OPEN;
      if(!library && thread_starts.empty() && !map_like)
      {
        ++unreported;
        continue;
      }
      // the call site of the operation in this function
      targett site = f.second.body.instructions.begin();
      for(const auto &s : call_sites.at(f.first))
      {
        if(
          s.callee == op.chain.front().callee &&
          location_text(s.call->source_location()) == op.chain.front().location)
        {
          site = s.call;
          break;
        }
      }
      // with the notes of ops(), which looks for the release
      perf_aspace_opt full = op;
      for(const auto &o : ops(f.first))
      {
        if(!(o < op) && !(op < o))
          full.notes = o.notes;
      }
      std::vector<std::string> other_evidence;
      frequencyt frequency;
      if(library || !thread_starts.empty())
      {
        frequency =
          this->frequency(f.first, site, full, exported, other_evidence);
      }
      if(frequency.kind == frequencyt::kindt::NONE && !map_like)
      {
        // allocations below the threshold, wrappers and descriptors
        // without per-request evidence are only counted
        ++unreported;
        continue;
      }
      perf_findingt record;
      record.finding_class = "P1";
      record.function = display_name(f.first);
      record.site_location = site->source_location();
      record.loop_location = frequency.location;
      record.callee = display_name(op.chain.front().callee);
      record.operation = call_text(f.first, site);
      const perf_aspace_opt &seen =
        frequency.kind == frequencyt::kindt::NONE ? full : frequency.op;
      record.notes.push_back("kind: " + as_string(op.kind));
      record.notes.push_back("path: " + path_text(frequency, full));
      record.notes.push_back(
        "frequency: " + as_string(frequency.kind) + ": " +
        (frequency.text.empty() ? std::string{"none"} : frequency.text));
      for(const auto &e : other_evidence)
      {
        if(e != frequency.text)
          record.notes.push_back("other frequency evidence: " + e);
      }
      if(!frequency.thread.empty())
        record.notes.push_back("thread: " + frequency.thread);
      record.notes.push_back("size: " + size_text(seen));
      for(const auto &g : seen.guards)
        record.notes.push_back("size guard: " + g);
      if(op.kind == perf_aspace_kindt::MAP)
      {
        record.notes.push_back(
          std::string{"mapping: "} +
          (full.file_backed ? "of a file" : "anonymous"));
      }
      for(const auto &n : full.notes)
        record.notes.push_back("pairing: " + n);
      if(op.kind == perf_aspace_kindt::MAP)
      {
        for(const auto &u : unmaps)
          record.notes.push_back(
            "pairing: unmapped in the same function: " + u);
      }
      for(const auto &a : alternatives(full, frequency, f.first, site))
        record.notes.push_back("alternative: " + a);
      // threads
      if(library)
      {
        record.evidence = perf_evidencet::ASSUMED;
        std::string clients_text;
        if(thread_starts.empty())
        {
          std::string via;
          const irep_idt evidence =
            frequency.path.empty() ? f.first : frequency.path.front().function;
          const std::set<std::string> clients =
            clients_with_threads(f.first, evidence, exported, via);
          if(!clients.empty())
          {
            clients_text = "; " + std::to_string(clients.size()) +
                           " client packages that start threads call " + via +
                           " (";
            std::size_t shown = 0;
            for(const auto &c : clients)
            {
              if(shown++ == 5)
              {
                clients_text += ", ...";
                break;
              }
              clients_text += (shown == 1 ? "" : ", ") + c;
            }
            clients_text += ")";
          }
          else if(threaded_clients_known)
          {
            record.notes.push_back(
              "threads: conditional: a library that starts no threads, and "
              "no client package that starts threads calls a function on "
              "the path");
            record.reason =
              "a library that starts no threads, and no client package "
              "that starts threads calls a function on the path";
            dropped.push_back(std::move(record));
            continue;
          }
          else
            clients_text = "; the library starts no threads (clients unknown)";
        }
        record.notes.push_back(
          std::string{"threads: conditional: a library; the kernel lock is "
                      "contended only if a client runs this on several "
                      "threads"} +
          (thread_starts.empty()
             ? clients_text
             : "; the library starts threads (" + thread_starts.front() + ")"));
      }
      else if(thread_starts.empty())
      {
        record.reason = "the program starts no threads";
        dropped.push_back(std::move(record));
        continue;
      }
      else
      {
        record.evidence = perf_evidencet::PROVEN;
        record.notes.push_back(
          "threads: the program starts threads (" + thread_starts.front() +
          ")" +
          (in_threads.count(f.first) != 0
             ? std::string{"; a thread start routine reaches this function"}
             : std::string{"; no thread start routine reaches this function "
                           "(it may run in the main thread only)"}));
      }
      if(frequency.kind == frequencyt::kindt::NONE)
      {
        record.reason =
          init_only.count(f.first) != 0
            ? "only called during initialisation or from main outside its "
              "loops"
            : "no per-request evidence within " + std::to_string(max_depth) +
                " calls (no loop, callback or exported function)";
        dropped.push_back(std::move(record));
        continue;
      }
      // size gating
      perf_size_gatet gate;
      gate.trip_count = "per request: " + frequency.text;
      gate.work = id2string(op.primitive) + " of " + size_text(seen);
      gate.evidence = seen.guards;
      if(map_like)
      {
        gate.saving = "one " + id2string(op.primitive) +
                      " per request (kernel address space lock) -> none";
        if(
          (seen.lower.has_value() && *seen.lower < perf_aspace_small_mapping) ||
          (seen.upper.has_value() && *seen.upper < perf_aspace_small_mapping))
        {
          gate.category = perf_size_categoryt::LARGE;
          gate.reason =
            "the size may be as small as " +
            integer2string(seen.lower.has_value() ? *seen.lower : *seen.upper) +
            " bytes";
        }
        else if(
          seen.lower.has_value() && *seen.lower >= perf_aspace_large_mapping)
        {
          gate.category = perf_size_categoryt::SMALL;
          gate.reason = "at least " + integer2string(*seen.lower) +
                        " bytes per call: the cost is amortised over the data";
        }
        else
        {
          gate.category = perf_size_categoryt::UNKNOWN;
          gate.reason = "the size is not bounded on the path";
        }
      }
      else if(op.kind == perf_aspace_kindt::ALLOC)
      {
        gate.saving = "an mmap and munmap per request -> none";
        if(!seen.lower.has_value() || *seen.lower < perf_aspace_mmap_threshold)
        {
          record.reason =
            "the allocation may be below glibc's mmap threshold "
            "(128 KiB)";
          dropped.push_back(std::move(record));
          continue;
        }
        if(*seen.lower >= perf_aspace_mmap_threshold_max)
        {
          gate.category = perf_size_categoryt::LARGE;
          gate.reason = "at least 32 MiB: glibc maps it on every call";
        }
        else
        {
          gate.category = perf_size_categoryt::UNKNOWN;
          gate.reason =
            "between 128 KiB and 32 MiB: mapped per call unless "
            "glibc's dynamic threshold has risen above it (after a "
            "free of a larger mapped block) or another allocator "
            "is used";
        }
      }
      else
      {
        gate.saving =
          "an open and close per request (descriptor table lock) "
          "-> none";
        gate.category = perf_size_categoryt::UNKNOWN;
        gate.reason =
          "the descriptor table lock is contended only at high "
          "request rates";
      }
      // in a program, operations that only the main thread runs contend
      // with the other threads' page faults, not with each other
      if(
        !library && in_threads.count(f.first) == 0 &&
        gate.category == perf_size_categoryt::LARGE)
      {
        gate.category = perf_size_categoryt::UNKNOWN;
        gate.reason += "; but no thread start routine reaches it";
      }
      record.size = gate;
      record.size_expression = gate.trip_count + ": " +
                               id2string(op.primitive) + " of " +
                               size_text(seen);
      if(op.kind == perf_aspace_kindt::MAP && full.file_backed)
      {
        record.fix =
          "read data that fits in one read into a buffer instead "
          "of mapping it, and map only above a cutoff, or keep "
          "the mapping across requests";
      }
      else if(map_like)
      {
        record.fix =
          "keep the memory across requests (a per-thread cache or "
          "a pool) instead of mapping and unmapping it per request";
      }
      else if(op.kind == perf_aspace_kindt::ALLOC)
      {
        record.fix =
          "reuse a per-thread buffer or allocate from a pool, or "
          "raise M_MMAP_THRESHOLD";
      }
      else
        record.fix = "cache open descriptors across requests";
      // the rank, with factors for what the frequency evidence does not
      // say
      double rank = rank_of(op, frequency.kind, gate.category, library);
      std::vector<std::string> factors;
      // (a mapping made and unmapped within one call is per call; one kept
      // across calls may be made once)
      if(op.kind == perf_aspace_kindt::MAP)
      {
        const std::string transient =
          transient_release(f.first, site, frequency);
        if(!transient.empty())
        {
          record.notes.push_back("transient: " + transient);
          rank *= 2;
          factors.push_back("transient x2");
        }
      }
      std::vector<irep_idt> on_path;
      for(const auto &step : frequency.path)
        on_path.push_back(step.function);
      on_path.push_back(f.first);
      // (set-up of an object: a function on the path opens, loads,
      // creates, registers or attaches it)
      for(const auto &g : on_path)
      {
        if(is_setup_name(g))
        {
          record.notes.push_back(
            "set-up: on the path through " + display_name(g) +
            ", which sets an object up");
          rank *= 0.3;
          factors.push_back("set-up x0.3");
          break;
        }
      }
      // (an allocator's cache of segments exists to avoid mappings per
      // call; its own mappings and advice are its management)
      for(const auto &g : on_path)
      {
        if(is_allocator_name(g))
        {
          record.notes.push_back(
            "allocator: on the path through " + display_name(g) +
            ", which manages a cache or pool of memory");
          rank *= 0.3;
          factors.push_back("allocator x0.3");
          break;
        }
      }
      // (lazy initialisation and re-mapping after a change run once per
      // object or change, not per request)
      const std::string lazy = lazy_reason(f.first, site, frequency);
      if(!lazy.empty())
      {
        record.notes.push_back("lazy: " + lazy);
        rank *= 0.3;
        factors.push_back("lazy x0.3");
      }
      std::string rank_text =
        "rank: " + std::to_string(static_cast<long long>(rank));
      for(std::size_t i = 0; i < factors.size(); ++i)
        rank_text += (i == 0 ? " (" : ", ") + factors[i];
      record.notes.push_back(rank_text + (factors.empty() ? "" : ")"));
      ranked.push_back(
        {rank,
         as_string(op.kind) + " " + id2string(op.primitive) + " " +
           op.chain.back().location + " " + as_string(gate.category),
         std::move(record)});
    }
  }
  std::stable_sort(
    ranked.begin(),
    ranked.end(),
    [](const rankedt &a, const rankedt &b) { return a.rank > b.rank; });
  // one finding per primitive call site (in this model or in a library
  // whose summary has it) and size category: the best ranked, with the
  // other functions that reach it named in a note
  std::map<std::string, std::size_t> group_of;
  std::vector<std::vector<std::string>> others;
  std::vector<perf_findingt> grouped;
  // and one per call site in this model (the primitive may be reached on
  // several ways through a library)
  std::set<std::string> sites;
  for(auto &r : ranked)
  {
    if(!sites
          .insert(
            r.key.substr(0, r.key.find(' ')) + " " +
            id2string(r.record.function) + " " +
            location_text(r.record.site_location) + " " +
            r.key.substr(r.key.rfind(' ') + 1))
          .second)
    {
      continue;
    }
    const auto entry = group_of.find(r.key);
    if(entry == group_of.end())
    {
      group_of.emplace(r.key, grouped.size());
      grouped.push_back(std::move(r.record));
      others.emplace_back();
      continue;
    }
    std::vector<std::string> &o = others[entry->second];
    const std::string name = id2string(r.record.function) + " (" +
                             location_text(r.record.site_location) + ")";
    if(std::find(o.begin(), o.end(), name) == o.end())
      o.push_back(name);
  }
  for(std::size_t i = 0; i < grouped.size(); ++i)
  {
    if(others[i].empty())
      continue;
    std::string text = std::to_string(others[i].size()) +
                       " other call sites reach the same operation:";
    for(std::size_t j = 0; j < others[i].size() && j < 5; ++j)
      text += (j == 0 ? " " : ", ") + others[i][j];
    if(others[i].size() > 5)
      text += ", ...";
    grouped[i].notes.push_back("group: " + text);
  }
  for(auto &g : grouped)
    findings_out.push_back(std::move(g));
  log.status() << "perf-findings: address space: " << operations
               << " operations, " << ranked.size() << " reachable per request, "
               << grouped.size() << " P1 findings, " << unreported
               << " not reported (allocations, descriptors), "
               << thread_starts.size() << " thread starts" << messaget::eom;
}

void perf_address_space_summaries(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const perf_function_pointerst &function_pointers,
  const perf_summary_databaset &database,
  std::map<irep_idt, function_summaryt> &summaries)
{
  aspace_analysist analysis{goto_model, ns, function_pointers, database};
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!f.second.body_available())
      continue;
    const auto entry = summaries.find(f.first);
    if(entry == summaries.end() || !entry->second.from_model())
      continue;
    entry->second.address_space_ops = analysis.ops(f.first);
  }
}

void perf_address_space_findings(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const perf_function_pointerst &function_pointers,
  const perf_summary_databaset &database,
  const std::optional<std::set<irep_idt>> &exported,
  const std::string &threaded_clients_file,
  std::vector<perf_findingt> &findings,
  std::vector<perf_findingt> &dropped,
  messaget &log)
{
  aspace_analysist analysis{goto_model, ns, function_pointers, database};
  if(!threaded_clients_file.empty())
    analysis.read_threaded_clients(threaded_clients_file, log);
  analysis.findings(exported, findings, dropped, log);
}

std::string perf_aspace_display_name(const irep_idt &id)
{
  return display_name(id);
}

std::string perf_aspace_location_text(const source_locationt &location)
{
  return location_text(location);
}

std::vector<std::string> perf_aspace_name_words(const std::string &name)
{
  return words_of(name);
}

bool perf_aspace_is_init_name(const irep_idt &function)
{
  return is_init_name(function);
}

bool perf_aspace_is_setup_name(const irep_idt &function)
{
  return is_setup_name(function);
}

bool perf_aspace_is_init_registrar(const irep_idt &registrar)
{
  return is_init_registrar(registrar);
}

bool perf_aspace_is_event_wait(const irep_idt &name)
{
  return is_event_wait(name);
}

std::optional<std::size_t>
perf_aspace_thread_start_argument(const irep_idt &name)
{
  return thread_start_argument(name);
}
