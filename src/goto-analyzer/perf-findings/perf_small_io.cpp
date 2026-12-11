/*******************************************************************\

Module: Performance findings: small input/output system calls per element

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings, class S1: the operations of the functions, the
/// facts about descriptors and streams, and the ranking (see
/// perf_small_io.h).

#include "perf_small_io.h"

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/expr_util.h>
#include <util/json.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/simplify_expr.h>
#include <util/std_expr.h>
#include <util/string2int.h>
#include <util/string_constant.h>
#include <util/symbol.h>

#include <goto-programs/goto_model.h>

#include <langapi/language_util.h>

#include "perf_findings.h"
#include "perf_function_pointers.h"
#include "perf_util.h"

#include <algorithm>
#include <cctype>
#include <functional>
#include <limits>
#include <tuple>

std::string as_string(perf_s1_kindt kind)
{
  switch(kind)
  {
  case perf_s1_kindt::READ:
    return "read";
  case perf_s1_kindt::WRITE:
    return "write";
  case perf_s1_kindt::SYNC:
    return "sync";
  case perf_s1_kindt::FLUSH:
    return "flush";
  case perf_s1_kindt::STDIO_WRITE:
    return "stdio-write";
  }
  UNREACHABLE;
}

std::string as_string(perf_s1_channelt channel)
{
  switch(channel)
  {
  case perf_s1_channelt::UNKNOWN:
    return "unknown";
  case perf_s1_channelt::FILE:
    return "file";
  case perf_s1_channelt::STANDARD:
    return "standard";
  case perf_s1_channelt::SOCKET:
    return "socket";
  case perf_s1_channelt::PIPE:
    return "pipe";
  case perf_s1_channelt::WAKEUP:
    return "wake-up";
  case perf_s1_channelt::TERMINAL:
    return "terminal";
  case perf_s1_channelt::PROCESS:
    return "process";
  case perf_s1_channelt::MEMORY:
    return "memory";
  }
  UNREACHABLE;
}

namespace
{
using targett = goto_programt::const_targett;

/// A primitive operation: a C library function whose calls are system
/// calls of class S1.
struct primitivet
{
  perf_s1_kindt kind;
  /// The argument with the descriptor or stream; -1 for standard output
  /// (putchar).
  int descriptor;
  /// The argument with the size in bytes (fwrite: the size of an item);
  /// -1 if none.
  int size;
  /// fwrite: the argument with the number of items; -1 if none; -2 if the
  /// argument `size` is a string, whose size is bounded by its buffer
  /// (fputs).
  int count;
  /// The bytes per call if fixed (putc: 1); -1 otherwise.
  int fixed_bytes;
  /// The descriptor is a socket (send, recv).
  bool socket;
  /// The descriptor is a stdio stream.
  bool stream;
  /// A wrapper of a primitive (gnulib's safe_write): a primitive only if
  /// the model has no body for it.
  bool wrapper;
};

/// \return the primitive of S1 named \p name, or nullptr
const primitivet *primitive_of(const std::string &name)
{
  using kt = perf_s1_kindt;
  static const std::map<std::string, primitivet> table = {
    {"read", {kt::READ, 0, 2, -1, -1, false, false, false}},
    {"__read_chk", {kt::READ, 0, 2, -1, -1, false, false, false}},
    {"pread", {kt::READ, 0, 2, -1, -1, false, false, false}},
    {"pread64", {kt::READ, 0, 2, -1, -1, false, false, false}},
    {"__pread_chk", {kt::READ, 0, 2, -1, -1, false, false, false}},
    {"__pread64_chk", {kt::READ, 0, 2, -1, -1, false, false, false}},
    {"recv", {kt::READ, 0, 2, -1, -1, true, false, false}},
    {"__recv_chk", {kt::READ, 0, 2, -1, -1, true, false, false}},
    {"write", {kt::WRITE, 0, 2, -1, -1, false, false, false}},
    {"pwrite", {kt::WRITE, 0, 2, -1, -1, false, false, false}},
    {"pwrite64", {kt::WRITE, 0, 2, -1, -1, false, false, false}},
    {"send", {kt::WRITE, 0, 2, -1, -1, true, false, false}},
    {"fsync", {kt::SYNC, 0, -1, -1, -1, false, false, false}},
    {"fdatasync", {kt::SYNC, 0, -1, -1, -1, false, false, false}},
    {"fflush", {kt::FLUSH, 0, -1, -1, -1, false, true, false}},
    {"fflush_unlocked", {kt::FLUSH, 0, -1, -1, -1, false, true, false}},
    {"_IO_fflush", {kt::FLUSH, 0, -1, -1, -1, false, true, false}},
    {"fputc", {kt::STDIO_WRITE, 1, -1, -1, 1, false, true, false}},
    {"putc", {kt::STDIO_WRITE, 1, -1, -1, 1, false, true, false}},
    {"_IO_putc", {kt::STDIO_WRITE, 1, -1, -1, 1, false, true, false}},
    {"fputc_unlocked", {kt::STDIO_WRITE, 1, -1, -1, 1, false, true, false}},
    {"putc_unlocked", {kt::STDIO_WRITE, 1, -1, -1, 1, false, true, false}},
    {"putchar", {kt::STDIO_WRITE, -1, -1, -1, 1, false, true, false}},
    {"putchar_unlocked", {kt::STDIO_WRITE, -1, -1, -1, 1, false, true, false}},
    {"fwrite", {kt::STDIO_WRITE, 3, 1, 2, -1, false, true, false}},
    {"fwrite_unlocked", {kt::STDIO_WRITE, 3, 1, 2, -1, false, true, false}},
    {"fputs", {kt::STDIO_WRITE, 1, 0, -2, -1, false, true, false}},
    {"fputs_unlocked", {kt::STDIO_WRITE, 1, 0, -2, -1, false, true, false}},
    {"safe_read", {kt::READ, 0, 2, -1, -1, false, false, true}},
    {"full_read", {kt::READ, 0, 2, -1, -1, false, false, true}},
    {"safe_write", {kt::WRITE, 0, 2, -1, -1, false, false, true}},
    {"full_write", {kt::WRITE, 0, 2, -1, -1, false, false, true}}};
  const auto entry = table.find(name);
  return entry == table.end() ? nullptr : &entry->second;
}

/// \return \p name without the suffix `$link<n>` that goto-cc's linker adds
///   to file-local functions of the same name (glibc's fortified inline
///   `read` of each translation unit becomes `read$link4`)
std::string unlinked(const irep_idt &name)
{
  const std::string &s = id2string(name);
  return s.substr(0, s.find("$link"));
}

/// \return "file:line" of \p location
std::string location_text(const source_locationt &location)
{
  std::string result = id2string(location.get_file());
  if(!location.get_line().empty())
    result += ":" + id2string(location.get_line());
  return result.empty() ? "<unknown>" : result;
}

/// \return the words of the identifier \p name: split at characters that
///   are not letters or digits and before an upper-case letter that follows
///   a lower-case one, in lower case (`tevent_common_wakeup_fd`: tevent,
///   common, wakeup, fd)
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

/// \return the first word of \p names that is in \p words, or nothing
std::optional<std::string> word_in(
  const std::vector<std::string> &names,
  const std::set<std::string> &words)
{
  for(const auto &name : names)
  {
    for(const auto &word : words_of(name))
    {
      if(words.count(word) != 0)
        return name;
    }
  }
  return {};
}

/// \return the name that marks a wake-up (samba's
///   tevent_common_wakeup_fd, bird's pipe_kick, GStreamer's wake_event),
///   if one of \p names has a word for waking or notifying
std::optional<std::string> wake_name(const std::vector<std::string> &names)
{
  static const std::set<std::string> words = {
    "wake",    "wakeup",   "waker",    "wakefd",   "wakeups", "woken",
    "kick",    "notify",   "notifier", "notifyfd", "efd",     "evfd",
    "eventfd", "selfpipe", "sigpipe",  "signalfd", "sigfd",   "interrupt",
    "intr",    "poke",     "doorbell", "timerfd",  "tfd",     "wakeuppipe"};
  return word_in(names, words);
}

/// \return the name that marks terminal input or output, if one of
///   \p names has a word for a terminal or a passphrase
std::optional<std::string> terminal_name(const std::vector<std::string> &names)
{
  static const std::set<std::string> words = {
    "tty",
    "pty",
    "terminal",
    "console",
    "passphrase",
    "password",
    "passwd",
    "getpass",
    "readpass",
    "readpassphrase",
    "pinentry",
    "prompt",
    "keyboard",
    "kbd",
    "interactive",
    "readline"};
  return word_in(names, words);
}

/// \return the name that marks diagnostic output (staden's verror, the
///   Vulkan loader's loader_log), if one of \p names has a word for errors,
///   warnings, logging, tracing or debugging
std::optional<std::string>
diagnostic_name(const std::vector<std::string> &names)
{
  static const std::set<std::string> words = {
    "error",      "errors", "err",   "verror", "perror",  "warn",    "warning",
    "warnings",   "vwarn",  "log",   "logs",   "logger",  "logging", "vlog",
    "syslog",     "debug",  "dbg",   "trace",  "tracing", "verbose", "diag",
    "diagnostic", "fatal",  "panic", "die",    "assert"};
  return word_in(names, words);
}

/// \return the name that marks progress output (mtpaint's add_stars,
///   progress_update), if one of \p names has a word for a progress
///   indicator
std::optional<std::string> progress_name(const std::vector<std::string> &names)
{
  static const std::set<std::string> words = {
    "progress",
    "progressbar",
    "pbar",
    "spinner",
    "throbber",
    "stars",
    "percent",
    "percentage"};
  return word_in(names, words);
}

/// \return true if \p file (a source path) or \p function names test
///   code: a directory test, tests, testsuite or unittest, a file whose name
///   starts with test or ends in test.c, or a function with the word test
bool test_code(const std::string &file, const std::string &function)
{
  static const std::set<std::string> directories = {
    "test", "tests", "testsuite", "testsuites", "unittest", "unittests"};
  std::string component;
  std::vector<std::string> components;
  for(const char c : file)
  {
    if(c == '/')
    {
      components.push_back(component);
      component.clear();
    }
    else
      component += c;
  }
  for(const auto &d : components)
  {
    if(directories.count(d) != 0)
      return true;
  }
  const std::string base = component.substr(0, component.rfind('.'));
  if(
    base.rfind("test", 0) == 0 ||
    (base.size() > 4 && base.compare(base.size() - 4, 4, "test") == 0))
  {
    return true;
  }
  static const std::set<std::string> words = {
    "test", "tests", "testing", "selftest", "unittest"};
  return word_in({function}, words).has_value();
}

/// \return true if the name \p function says that it initialises, sets up
///   or configures: a word for initialisation or finalisation (as the
///   critical-section census), or its last word, after qualifiers, is
///   open, load, new, create, register, attach, setup, install or require
///   (as P1), or a word for configuration
bool setup_name(const std::string &function)
{
  static const std::set<std::string> init = {
    "init",   "initialize", "initialise",    "initialization", "initialisation",
    "fini",   "finalize",   "finalise",      "shutdown",       "deinit",
    "uninit", "teardown",   "atexit",        "constructor",    "destructor",
    "config", "configure",  "configuration", "conf",           "cfg",
    "setup",  "startup",    "settings",      "rcfile"};
  static const std::set<std::string> setup = {
    "open",
    "load",
    "new",
    "create",
    "register",
    "attach",
    "install",
    "require"};
  static const std::set<std::string> qualifiers = {
    "internal", "impl",      "real",   "common", "unix",   "posix",
    "linux",    "full",      "ex",     "sync",   "locked", "unlocked",
    "priv",     "private",   "helper", "cb",     "func",   "fn",
    "if",       "necessary", "needed", "silent"};
  std::vector<std::string> words = words_of(function);
  for(const auto &word : words)
  {
    if(init.count(word) != 0)
      return true;
  }
  while(!words.empty() &&
        (qualifiers.count(words.back()) != 0 ||
         std::isdigit(static_cast<unsigned char>(words.back()[0]))))
  {
    words.pop_back();
  }
  return !words.empty() && setup.count(words.back()) != 0;
}

/// The size of a transfer: a constant bound, or the value of a parameter
/// on entry as a bound.
struct size_boundt
{
  std::optional<mp_integer> bytes;
  std::optional<std::size_t> parameter;
  bool size_of = false;
};

/// \return the join of \p a and \p b: the larger constant, or the same
///   parameter; nothing otherwise
std::optional<size_boundt> join_sizes(
  const std::optional<size_boundt> &a,
  const std::optional<size_boundt> &b)
{
  if(!a.has_value() || !b.has_value())
    return {};
  size_boundt result;
  result.size_of = a->size_of && b->size_of;
  if(a->bytes.has_value() && b->bytes.has_value())
  {
    result.bytes = std::max(*a->bytes, *b->bytes);
    return result;
  }
  if(
    a->parameter.has_value() && b->parameter.has_value() &&
    *a->parameter == *b->parameter)
  {
    result.parameter = a->parameter;
    return result;
  }
  return {};
}

/// \return true if \p expr has a `sizeof` annotation (the C front end marks
///   the constants it computes for `sizeof`), also below casts
bool is_sizeof(const exprt &expr)
{
  const exprt *e = &expr;
  while(true)
  {
    if(e->find(ID_C_c_sizeof_type).is_not_nil())
      return true;
    if(e->id() != ID_typecast)
      return false;
    e = &to_typecast_expr(*e).op();
  }
}

/// \return true if \p type can be that of a descriptor or a stream: an
///   integer of at most 64 bits or a pointer (assignments of other types,
///   such as the byte updates of large constant arrays in the
///   initialisation of globals, are not simplified)
bool descriptor_type(const typet &type)
{
  if(type.id() == ID_pointer)
    return true;
  return (type.id() == ID_signedbv || type.id() == ID_unsignedbv ||
          type.id() == ID_c_enum_tag) &&
         (type.id() == ID_c_enum_tag ||
          to_bitvector_type(type).get_width() <= 64);
}

/// The channel of a descriptor with its evidence.
struct channel_factt
{
  perf_s1_channelt channel;
  std::string evidence;
};

/// \return the join of the channels of \p facts (empty: unknown): one
///   channel, or files and standard streams (a file or standard input:
///   both data streams), or pipes and wake-ups (wake-up); otherwise
///   unknown
channel_factt join_channels(const std::vector<channel_factt> &facts)
{
  if(facts.empty())
    return {perf_s1_channelt::UNKNOWN, ""};
  std::set<perf_s1_channelt> channels;
  std::string evidence;
  for(const auto &f : facts)
  {
    if(channels.insert(f.channel).second && !f.evidence.empty())
      evidence += (evidence.empty() ? "" : ", ") + f.evidence;
  }
  if(channels.size() == 1)
    return {*channels.begin(), evidence};
  using ct = perf_s1_channelt;
  const auto only = [&channels](std::initializer_list<ct> allowed)
  {
    for(const auto c : channels)
    {
      if(std::find(allowed.begin(), allowed.end(), c) == allowed.end())
        return false;
    }
    return true;
  };
  if(only({ct::FILE, ct::STANDARD}))
    return {ct::FILE, evidence};
  if(only({ct::PIPE, ct::WAKEUP}))
    return {ct::WAKEUP, evidence};
  return {ct::UNKNOWN, "assigned from: " + evidence};
}

/// The size of the buffer that a pointer points into.
struct buffer_boundt
{
  std::optional<mp_integer> bytes;
  /// What the buffer is (`the buffer \`line\` has 256 bytes`).
  std::string text;
  /// The pointer is the value of this parameter on entry.
  std::optional<std::size_t> parameter;
};

/// A condition that holds once per K passes (perf_s1_batcht).
struct batch_conditiont
{
  mp_integer per;
  /// For a comparison of a counter with K: the counter, which the guarded
  /// code must reset to a constant below K; nil for `x % K == r`.
  exprt counter;
  /// For `x % K == r` and `(x & (K - 1)) == r`: x, a variable or member
  /// that must change between the passes; nil otherwise.
  exprt operand;
};

/// \return \p condition as a condition that holds once per K passes:
///   `x % K == r`, `(x & (K - 1)) == r` (K a power of two), or a comparison
///   `x == K`, `x >= K`, `x > K - 1` of a variable or member x (a counter,
///   if the guarded code resets it), with K at least 2
std::optional<batch_conditiont> batch_condition(const exprt &condition)
{
  const exprt &c = skip_typecast(condition);
  if(c.operands().size() != 2)
    return {};
  const auto constant = [](const exprt &e) -> std::optional<mp_integer>
  {
    if(!e.is_constant())
      return {};
    return numeric_cast<mp_integer>(e);
  };
  const auto counter = [](const exprt &e)
  {
    const exprt &x = skip_typecast(e);
    return x.id() == ID_symbol || x.id() == ID_member;
  };
  const exprt &a = c.operands()[0];
  const exprt &b = c.operands()[1];
  if(c.id() == ID_equal)
  {
    for(const auto &order : {std::make_pair(&a, &b), std::make_pair(&b, &a)})
    {
      if(!constant(*order.second).has_value())
        continue;
      const exprt &x = skip_typecast(*order.first);
      if((x.id() == ID_mod || x.id() == ID_bitand) && x.operands().size() == 2)
      {
        const auto k = constant(skip_typecast(x.operands()[1]));
        const exprt &operand = skip_typecast(x.operands()[0]);
        // (a counter, not a field of a value: `(version >> 12 & 0x3ff) == 0`)
        if(!k.has_value() || !counter(operand))
          continue;
        if(x.id() == ID_mod && *k >= 2)
          return batch_conditiont{*k, nil_exprt{}, operand};
        // (a mask of the low bits: K - 1 with K a power of two)
        const mp_integer per = *k + 1;
        if(x.id() == ID_bitand && *k >= 1 && bitwise_and(per, *k) == 0)
          return batch_conditiont{per, nil_exprt{}, operand};
        continue;
      }
      const auto k = constant(*order.second);
      if(counter(x) && *k >= 2)
        return batch_conditiont{*k, skip_typecast(x), nil_exprt{}};
    }
    return {};
  }
  // x >= K, x > K - 1, K <= x, K - 1 < x
  std::optional<mp_integer> k;
  const exprt *x = nullptr;
  if((c.id() == ID_ge || c.id() == ID_gt) && constant(b).has_value())
  {
    k = *constant(b) + (c.id() == ID_gt ? 1 : 0);
    x = &a;
  }
  else if((c.id() == ID_le || c.id() == ID_lt) && constant(a).has_value())
  {
    k = *constant(a) + (c.id() == ID_lt ? 1 : 0);
    x = &b;
  }
  if(!k.has_value() || *k < 2 || !counter(*x))
    return {};
  return batch_conditiont{*k, skip_typecast(*x), nil_exprt{}};
}

/// The natural loops of one function, and which of them only retry.
struct function_loopst
{
  natural_loopst loops;
  /// Headers (location numbers) of loops whose back edge can be taken.
  std::set<unsigned> iterating;
  /// Headers of iterating loops that only retry their system calls.
  std::map<unsigned, std::string> retry;
  /// Location numbers of the instructions in an iterating loop that does
  /// not only retry.
  std::set<unsigned> in_data_loop;
};
} // namespace

/// The implementation of perf_small_iot.
class perf_small_io_implt
{
public:
  perf_small_io_implt(
    const goto_modelt &goto_model,
    const namespacet &ns,
    const perf_function_pointerst &function_pointers)
    : goto_model{goto_model},
      functions{goto_model.goto_functions.function_map},
      ns{ns},
      function_pointers{function_pointers}
  {
    collect_facts();
  }

  const goto_modelt &goto_model;
  const goto_functionst::function_mapt &functions;
  const namespacet &ns;
  const perf_function_pointerst &function_pointers;

  /// The channels of descriptors and streams by key (key_of), from the
  /// calls that produce them and the assignments of the model.
  std::map<std::string, std::vector<channel_factt>> facts;
  /// The keys of streams that the model gives no buffer.
  std::set<std::string> unbuffered;
  /// The direct calls of each function: caller and call.
  std::map<irep_idt, std::vector<std::pair<irep_idt, targett>>> callers;
  /// Functions whose address is taken (they may have other callers).
  std::set<irep_idt> address_taken;

  /// Per function, computed on demand: the operations performed once per
  /// call, the definitions of each symbol, the symbols whose address is
  /// taken, the instructions that end the program, and the loops.
  mutable std::map<irep_idt, std::vector<perf_s1_opt>> per_call;
  mutable std::set<irep_idt> in_progress;
  mutable std::map<irep_idt, std::map<irep_idt, std::vector<targett>>>
    definitions_of;
  mutable std::map<irep_idt, std::set<irep_idt>> dirty_of;
  mutable std::map<irep_idt, std::set<unsigned>> cold_of;
  mutable std::map<irep_idt, std::unique_ptr<function_loopst>> loops_of;

  const goto_functiont *body_of(const irep_idt &function) const
  {
    const auto f = functions.find(function);
    return f == functions.end() || !f->second.body_available() ? nullptr
                                                               : &f->second;
  }

  void collect_facts();
  /// \return the key of the object that \p expr names, for facts that the
  ///   model's assignments and calls record: `member:<tag>.<component>`,
  ///   `symbol:<identifier>`; the elements of an array and the object a
  ///   pointer is taken of have the key of the array or the object
  std::string key_of(const exprt &expr) const;
  void add_fact(const std::string &key, perf_s1_channelt c, std::string e)
  {
    if(!key.empty())
      facts[key].push_back({c, std::move(e)});
  }
  /// \return the channel of the result of call \p t in \p function, if its
  ///   callee produces descriptors or streams
  std::optional<channel_factt>
  producer(const irep_idt &function, targett t, std::size_t depth) const;
  /// \return what \p expr, evaluated at \p t in \p function, is connected
  ///   to (depth: how many definitions of local variables to follow); with
  ///   \p describe, also its source text and the names it has
  perf_s1_descriptort classify(
    const irep_idt &function,
    targett t,
    const exprt &expr,
    std::size_t depth,
    bool describe = false) const;
  /// \return the descriptor that the calls of \p function pass as its
  ///   parameter \p index (up to \p depth levels of callers)
  perf_s1_descriptort resolve_parameter(
    const irep_idt &function,
    std::size_t index,
    std::size_t depth) const;
  /// \return the bound on the size \p expr, evaluated in \p function
  std::optional<size_boundt>
  size_of(const irep_idt &function, const exprt &expr, std::size_t depth) const;
  /// \return the size of the buffer that the pointer \p expr, evaluated in
  ///   \p function, points into (an array, a struct, a string literal), as
  ///   bytes with a description, or the parameter whose value it is, or
  ///   neither (following \p depth definitions of local variables)
  buffer_boundt buffer_bound(
    const irep_idt &function,
    const exprt &expr,
    std::size_t depth) const;
  const std::map<irep_idt, std::vector<targett>> &
  definitions(const irep_idt &function) const;
  const std::set<irep_idt> &dirty(const irep_idt &function) const;
  const std::set<unsigned> &cold(const irep_idt &function) const;
  const function_loopst &loops(const irep_idt &function) const;
  /// \return the index of parameter \p identifier of \p function, if it is
  ///   one
  std::optional<std::size_t>
  parameter_index(const irep_idt &function, const irep_idt &identifier) const;
  /// \return the functions that \p call may call: the callee, or the
  ///   candidates of a call through a function pointer (with
  ///   \p through_pointer set)
  std::vector<irep_idt> targets(targett call, bool &through_pointer) const;
  /// \return the operations of a call of \p target at \p call in
  ///   \p function, in terms of \p function
  std::vector<perf_s1_opt> target_ops(
    const irep_idt &function,
    targett call,
    const irep_idt &target,
    bool through_pointer) const;
  /// \return the operations of a call of the primitive \p primitive at
  ///   \p call in \p function
  std::optional<perf_s1_opt> primitive_op(
    const irep_idt &function,
    targett call,
    const irep_idt &name,
    const primitivet &primitive,
    bool through_pointer) const;
  /// \return the operations that a call of \p function performs once per
  ///   call
  const std::vector<perf_s1_opt> &ops(const irep_idt &function) const;
  std::vector<perf_s1_opt>
  call_ops(const irep_idt &function, targett call) const;
  /// \return a description if \p loop only retries its system calls: it
  ///   calls nothing but functions with operations and `__errno_location`
  ///   (and calls that), and assigns nothing but the results of its calls
  ///   and temporaries
  std::optional<std::string> is_retry(const natural_loopst::loopt &loop) const;
  /// \return a description if \p loop (of \p function) discards what it
  ///   reads: its calls are reads of more than perf_s1_tiny_bytes bytes per
  ///   call into character buffers, comparisons (strncmp, memcmp, ...) and
  ///   waits (poll, usleep, gettimeofday, ...), and it assigns nothing but
  ///   the results of its calls, temporaries and the buffers read into: a
  ///   loop that drains a descriptor or waits for an expected reply, not a
  ///   loop over data
  std::optional<std::string>
  discards(const irep_idt &function, const natural_loopst::loopt &loop) const;
  /// \return the value that \p call returns when it succeeds, if it is a
  ///   call of a primitive with a known one: the constant size of a read or
  ///   write, 0 for a sync or flush
  std::optional<exprt> success_value(targett call) const;
  /// \return false if \p loop (of \p function, with header \p header)
  ///   cannot reach its header again from \p call when the call returns
  ///   success_value: the loop then repeats the call only when it fails or
  ///   moves nothing (a retry or poll loop). The result and its copies in
  ///   the loop are replaced by the value in the conditions of the loop;
  ///   conditions that still depend on other values may go either way.
  bool continues_after_success(
    const irep_idt &function,
    targett header,
    const natural_loopst::loopt &loop,
    targett call) const;
  /// \return true if \p identifier is a variable of static lifetime
  bool is_static(const irep_idt &identifier) const
  {
    const symbolt *symbol = nullptr;
    return !ns.lookup(identifier, symbol) && symbol->is_static_lifetime;
  }
  /// \return true if \p target is reachable from \p start in \p body without
  ///   taking an edge for which \p skip holds; within \p loop and without
  ///   coming back to \p start if \p loop is set
  bool reaches(
    const goto_programt &body,
    targett start,
    targett target,
    const natural_loopst::loopt *loop,
    const std::function<bool(targett, targett)> &skip) const;
  /// \return the guard that lets \p target run once per K passes from
  ///   \p start only (perf_s1_batcht): every path from \p start to
  ///   \p target (in \p loop if set, else in the whole body of \p function)
  ///   takes an edge of a conditional jump whose condition holds once per K
  ///   passes
  std::optional<perf_s1_batcht> batch_guard(
    const irep_idt &function,
    targett start,
    const natural_loopst::loopt *loop,
    targett target) const;
  /// An edge of a conditional jump whose condition holds once per K
  /// passes.
  struct batch_edget
  {
    targett from;
    targett to;
    batch_conditiont condition;
    std::string text;
  };
  /// Per function, computed on demand: its batch edges.
  mutable std::map<irep_idt, std::vector<batch_edget>> batch_edges_of;
  const std::vector<batch_edget> &batch_edges(const irep_idt &function) const;
  /// \return the bytes that \p call moves if it is a call of a block read
  ///   or write (read, pread, recv, recvfrom, write, pwrite, send, fread,
  ///   fwrite and their variants) with a constant size of more than
  ///   perf_s1_short_bytes bytes
  std::optional<mp_integer> chunk_bytes(targett call) const;
};

std::string perf_small_io_implt::key_of(const exprt &expr) const
{
  const exprt &e = skip_typecast(expr);
  if(e.id() == ID_address_of)
    return key_of(to_address_of_expr(e).object());
  if(e.id() == ID_index)
    return key_of(to_index_expr(e).array());
  if(e.id() == ID_member)
  {
    const member_exprt &member = to_member_expr(e);
    const typet &type = member.struct_op().type();
    irep_idt tag;
    if(type.id() == ID_struct_tag || type.id() == ID_union_tag)
      tag = to_tag_type(type).get_identifier();
    else if(type.id() == ID_struct || type.id() == ID_union)
      tag = to_struct_union_type(type).get_tag();
    if(tag.empty())
      return {};
    return "member:" + id2string(tag) + "." +
           id2string(member.get_component_name());
  }
  if(e.id() == ID_symbol)
    return "symbol:" + id2string(to_symbol_expr(e).identifier());
  if(e.id() == ID_plus && e.operands().size() == 2)
    return key_of(to_plus_expr(e).op0());
  return {};
}

std::vector<irep_idt>
perf_small_io_implt::targets(targett call, bool &through_pointer) const
{
  through_pointer = false;
  const exprt &function = call->call_function();
  if(function.id() == ID_symbol)
    return {to_symbol_expr(function).identifier()};
  if(const auto candidates = function_pointers.candidates(function, ns, 8))
  {
    through_pointer = true;
    return *candidates;
  }
  return {};
}

std::optional<std::size_t> perf_small_io_implt::parameter_index(
  const irep_idt &function,
  const irep_idt &identifier) const
{
  const goto_functiont *f = body_of(function);
  if(f == nullptr)
    return {};
  const auto &parameters = f->parameter_identifiers;
  const auto k = std::find(parameters.begin(), parameters.end(), identifier);
  if(k == parameters.end())
    return {};
  return static_cast<std::size_t>(k - parameters.begin());
}

const std::map<irep_idt, std::vector<targett>> &
perf_small_io_implt::definitions(const irep_idt &function) const
{
  const auto known = definitions_of.find(function);
  if(known != definitions_of.end())
    return known->second;
  std::map<irep_idt, std::vector<targett>> result;
  if(const goto_functiont *f = body_of(function))
  {
    const auto &instructions = f->body.instructions;
    for(auto t = instructions.begin(); t != instructions.end(); ++t)
    {
      const exprt *lhs = t->is_assign()          ? &t->assign_lhs()
                         : t->is_function_call() ? &t->call_lhs()
                                                 : nullptr;
      if(lhs != nullptr && lhs->id() == ID_symbol)
        result[to_symbol_expr(*lhs).identifier()].push_back(t);
    }
  }
  return definitions_of[function] = std::move(result);
}

const std::set<irep_idt> &
perf_small_io_implt::dirty(const irep_idt &function) const
{
  const auto known = dirty_of.find(function);
  if(known != dirty_of.end())
    return known->second;
  std::set<irep_idt> result;
  std::function<void(const exprt &)> collect = [&](const exprt &e)
  {
    if(e.id() == ID_address_of)
    {
      const exprt &root = perf_lhs_root(to_address_of_expr(e).object());
      if(root.id() == ID_symbol)
        result.insert(to_symbol_expr(root).identifier());
    }
    for(const auto &op : e.operands())
      collect(op);
  };
  if(const goto_functiont *f = body_of(function))
  {
    for(const auto &instruction : f->body.instructions)
    {
      for(const auto &e : perf_read_expressions(instruction))
        collect(e);
      if(instruction.is_function_call())
      {
        for(const auto &a : instruction.call_arguments())
          collect(a);
      }
    }
  }
  return dirty_of[function] = std::move(result);
}

const std::set<unsigned> &
perf_small_io_implt::cold(const irep_idt &function) const
{
  const auto known = cold_of.find(function);
  if(known != cold_of.end())
    return known->second;
  std::set<unsigned> result;
  if(const goto_functiont *f = body_of(function))
  {
    // the least fixpoint: a call that does not return, or an instruction
    // all of whose successors are cold (as the critical-section census)
    const auto &instructions = f->body.instructions;
    for(bool changed = true; changed;)
    {
      changed = false;
      for(auto it = instructions.end(); it != instructions.begin();)
      {
        --it;
        if(result.count(it->location_number) != 0)
          continue;
        bool is_cold = it->is_function_call() && perf_does_not_return(*it, ns);
        if(!is_cold && !it->is_end_function())
        {
          const auto successors = f->body.get_successors(it);
          is_cold = !successors.empty();
          for(const auto &next : successors)
          {
            if(
              next == instructions.end() ||
              result.count(next->location_number) == 0)
            {
              is_cold = false;
              break;
            }
          }
        }
        if(is_cold)
        {
          result.insert(it->location_number);
          changed = true;
        }
      }
    }
  }
  return cold_of[function] = std::move(result);
}

std::optional<channel_factt> perf_small_io_implt::producer(
  const irep_idt &function,
  targett t,
  std::size_t depth) const
{
  const exprt &f = t->call_function();
  if(f.id() != ID_symbol)
    return {};
  const std::string name = unlinked(to_symbol_expr(f).identifier());
  const auto &arguments = t->call_arguments();
  const auto where = [&name, &t]()
  { return name + " at " + location_text(t->source_location()); };
  using ct = perf_s1_channelt;
  // (the argument with the path)
  static const std::map<std::string, std::size_t> files = {
    {"open", 0},     {"open64", 0},    {"__open_2", 0},   {"__open64_2", 0},
    {"openat", 1},   {"openat64", 1},  {"__openat_2", 1}, {"__openat64_2", 1},
    {"creat", 0},    {"creat64", 0},   {"fopen", 0},      {"fopen64", 0},
    {"freopen", 0},  {"freopen64", 0}, {"mkstemp", 0},    {"mkstemp64", 0},
    {"mkostemp", 0}, {"mkostemps", 0}, {"mkstemps", 0},   {"tmpfile", 9},
    {"tmpfile64", 9}};
  const auto file = files.find(name);
  if(file != files.end())
  {
    if(file->second < arguments.size())
    {
      if(const auto path = perf_string_literal(arguments[file->second]))
      {
        if(
          *path == "/dev/tty" || path->rfind("/dev/pts", 0) == 0 ||
          path->rfind("/dev/tty", 0) == 0 || *path == "/dev/console" ||
          *path == "/dev/ptmx")
        {
          return channel_factt{ct::TERMINAL, where() + " of \"" + *path + "\""};
        }
        return channel_factt{ct::FILE, where() + " of \"" + *path + "\""};
      }
    }
    return channel_factt{ct::FILE, where()};
  }
  static const std::set<std::string> sockets = {
    "socket", "accept", "accept4", "__accept", "__accept4"};
  if(sockets.count(name) != 0)
    return channel_factt{ct::SOCKET, where()};
  static const std::set<std::string> wakeups = {
    "eventfd", "signalfd", "timerfd_create", "inotify_init", "inotify_init1"};
  if(wakeups.count(name) != 0)
    return channel_factt{ct::WAKEUP, where()};
  if(name == "popen")
    return channel_factt{ct::PROCESS, where()};
  static const std::set<std::string> memory = {
    "fmemopen", "open_memstream", "open_wmemstream"};
  if(memory.count(name) != 0)
    return channel_factt{ct::MEMORY, where()};
  // (a descriptor or stream over another one)
  static const std::set<std::string> through = {
    "fileno", "fileno_unlocked", "dup", "fdopen"};
  if(through.count(name) != 0 && !arguments.empty() && depth > 0)
  {
    const perf_s1_descriptort d =
      classify(function, t, arguments[0], depth - 1);
    if(d.channel == ct::UNKNOWN)
      return {};
    return channel_factt{
      d.channel, where() + (d.evidence.empty() ? "" : " of " + d.evidence)};
  }
  return {};
}

void perf_small_io_implt::collect_facts()
{
  using ct = perf_s1_channelt;
  // the functions whose address is taken: they may be called through
  // pointers, with arguments that no direct call shows
  std::function<void(const exprt &)> code_symbols = [&](const exprt &e)
  {
    if(e.id() == ID_symbol && e.type().id() == ID_code)
      address_taken.insert(to_symbol_expr(e).identifier());
    for(const auto &op : e.operands())
      code_symbols(op);
  };
  for(const auto &entry : functions)
  {
    for(const auto &instruction : entry.second.body.instructions)
    {
      for(const auto &e : perf_read_expressions(instruction))
      {
        // (not the callee of a direct call)
        if(
          instruction.is_function_call() && e.id() == ID_symbol &&
          e == instruction.call_function())
        {
          continue;
        }
        code_symbols(e);
      }
    }
  }
  for(const auto &entry : goto_model.symbol_table.symbols)
  {
    if(!entry.second.is_type && entry.second.type.id() != ID_code)
      code_symbols(entry.second.value);
  }
  // pass 1: descriptors and streams produced by calls, pipes, buffers
  for(const auto &entry : functions)
  {
    const auto &instructions = entry.second.body.instructions;
    for(auto t = instructions.begin(); t != instructions.end(); ++t)
    {
      if(!t->is_function_call())
        continue;
      const exprt &f = t->call_function();
      if(f.id() == ID_symbol)
        callers[to_symbol_expr(f).identifier()].emplace_back(entry.first, t);
      if(f.id() != ID_symbol)
        continue;
      const std::string name = unlinked(to_symbol_expr(f).identifier());
      const auto &arguments = t->call_arguments();
      const auto where = [&name, &t]()
      { return name + " at " + location_text(t->source_location()); };
      if((name == "pipe" || name == "pipe2") && !arguments.empty())
        add_fact(key_of(arguments[0]), ct::PIPE, where());
      else if(name == "socketpair" && arguments.size() >= 4)
        add_fact(key_of(arguments[3]), ct::PIPE, where());
      else if(name == "setvbuf" && arguments.size() >= 3)
      {
        // _IONBF is 2 in glibc and musl
        const auto mode =
          numeric_cast<mp_integer>(simplify_expr(arguments[2], ns));
        if(mode.has_value() && *mode == 2)
          unbuffered.insert(key_of(arguments[0]));
      }
      else if(name == "setbuf" && arguments.size() >= 2)
      {
        const exprt b = simplify_expr(arguments[1], ns);
        if(b.is_zero() || (b.is_constant() && b.type().id() == ID_pointer))
          unbuffered.insert(key_of(arguments[0]));
      }
      const exprt &lhs = t->call_lhs();
      if(lhs.is_nil())
        continue;
      if(const auto p = producer(entry.first, t, 0))
        add_fact(key_of(lhs), p->channel, p->evidence);
    }
  }
  // pass 2: members and globals assigned descriptors that their function
  // classifies (with the facts of pass 1)
  std::vector<std::pair<std::string, channel_factt>> found;
  for(const auto &entry : functions)
  {
    const auto &instructions = entry.second.body.instructions;
    for(auto t = instructions.begin(); t != instructions.end(); ++t)
    {
      const exprt *lhs = t->is_assign() ? &t->assign_lhs() : nullptr;
      if(lhs == nullptr)
        continue;
      const exprt &root = perf_lhs_root(*lhs);
      const bool member = lhs->id() == ID_member ||
                          (lhs->id() == ID_index &&
                           to_index_expr(*lhs).array().id() == ID_member);
      const bool global =
        root.id() == ID_symbol &&
        !parameter_index(entry.first, to_symbol_expr(root).identifier())
           .has_value() &&
        is_static(to_symbol_expr(root).identifier());
      if(!member && !global)
        continue;
      if(!descriptor_type(lhs->type()))
        continue;
      const exprt rhs = simplify_expr(t->assign_rhs(), ns);
      if(const auto value = numeric_cast<mp_integer>(rhs))
      {
        // (0 and -1 are often "no descriptor yet")
        if(*value == 1 || *value == 2)
        {
          found.emplace_back(
            key_of(*lhs),
            channel_factt{
              ct::STANDARD,
              "descriptor " + integer2string(*value) + " at " +
                location_text(t->source_location())});
        }
        continue;
      }
      const perf_s1_descriptort d = classify(entry.first, t, rhs, 2);
      if(d.channel != ct::UNKNOWN)
        found.emplace_back(key_of(*lhs), channel_factt{d.channel, d.evidence});
    }
  }
  for(auto &f : found)
    add_fact(f.first, f.second.channel, std::move(f.second.evidence));
}

perf_s1_descriptort perf_small_io_implt::classify(
  const irep_idt &function,
  targett t,
  const exprt &expr,
  std::size_t depth,
  bool describe) const
{
  using ct = perf_s1_channelt;
  perf_s1_descriptort result;
  if(describe)
    result.text = from_expr(ns, function, expr);
  if(!descriptor_type(expr.type()))
    return result;
  std::function<void(const exprt &)> names = [&](const exprt &e)
  {
    if(e.id() == ID_symbol)
    {
      const symbolt *symbol = nullptr;
      if(!ns.lookup(to_symbol_expr(e).identifier(), symbol))
        result.names.push_back(id2string(symbol->base_name));
    }
    else if(e.id() == ID_member)
      result.names.push_back(id2string(to_member_expr(e).get_component_name()));
    for(const auto &op : e.operands())
      names(op);
  };
  if(describe)
    names(expr);
  const exprt simplified = simplify_expr(expr, ns);
  if(simplified.is_constant())
  {
    const auto value = numeric_cast<mp_integer>(simplified);
    if(value.has_value() && *value >= 0 && *value <= 2)
    {
      static const char *const standard[] = {
        "standard input", "standard output", "standard error"};
      result.channel = ct::STANDARD;
      result.evidence = standard[value->to_long()];
    }
    else if(simplified.type().id() == ID_pointer)
      result.evidence = "all streams";
    return result;
  }
  const exprt &e = skip_typecast(expr);
  if(e.id() == ID_if && depth > 0)
  {
    // (`fd == 1 ? stdout : stderr`)
    const perf_s1_descriptort a =
      classify(function, t, to_if_expr(e).true_case(), depth - 1);
    const perf_s1_descriptort b =
      classify(function, t, to_if_expr(e).false_case(), depth - 1);
    if(!a.parameter.has_value() && !b.parameter.has_value())
    {
      const channel_factt joined =
        join_channels({{a.channel, a.evidence}, {b.channel, b.evidence}});
      if(a.channel != ct::UNKNOWN && b.channel != ct::UNKNOWN)
      {
        result.channel = joined.channel;
        result.evidence = joined.evidence;
      }
      result.unbuffered = a.unbuffered && b.unbuffered;
    }
    return result;
  }
  const std::string key = key_of(e);
  if(unbuffered.count(key) != 0)
    result.unbuffered = true;
  if(
    describe && e.id() == ID_symbol &&
    id2string(to_symbol_expr(e).identifier()).find("return_value") !=
      std::string::npos)
  {
    // (the temporary of a nested call, `fsync(fileno(log))`: show the call)
    const auto defs =
      definitions(function).find(to_symbol_expr(e).identifier());
    if(
      defs != definitions(function).end() && defs->second.size() == 1 &&
      defs->second.front()->is_function_call())
    {
      const targett call = defs->second.front();
      std::string text = from_expr(ns, function, call->call_function()) + "(";
      bool first = true;
      for(const auto &a : call->call_arguments())
      {
        text += (first ? "" : ", ") + from_expr(ns, function, a);
        first = false;
      }
      result.text = text + ")";
    }
  }
  if(e.id() == ID_symbol)
  {
    const irep_idt &identifier = to_symbol_expr(e).identifier();
    const std::string &name = id2string(identifier);
    if(name == "stdin" || name == "stdout" || name == "stderr")
    {
      result.channel = ct::STANDARD;
      result.evidence = name;
      result.unbuffered |= name == "stderr";
      return result;
    }
  }
  std::vector<channel_factt> found;
  const auto fact = facts.find(key);
  if(fact != facts.end())
    found = fact->second;
  if(e.id() == ID_symbol)
  {
    const irep_idt &identifier = to_symbol_expr(e).identifier();
    const auto parameter = parameter_index(function, identifier);
    const auto defs = definitions(function).find(identifier);
    const bool assigned = defs != definitions(function).end();
    if(parameter.has_value() && !assigned && found.empty())
    {
      result.parameter = parameter;
      return result;
    }
    const bool local = !is_static(identifier);
    if(local && assigned && depth > 0 && dirty(function).count(identifier) == 0)
    {
      for(const auto &d : defs->second)
      {
        if(d->is_function_call())
        {
          if(const auto p = producer(function, d, depth))
            found.push_back(*p);
          else
            found.push_back({ct::UNKNOWN, ""});
          continue;
        }
        const exprt rhs = simplify_expr(d->assign_rhs(), ns);
        const auto value = numeric_cast<mp_integer>(rhs);
        // (`fd = -1`, `f = NULL`: no descriptor yet)
        if(
          (value.has_value() && *value < 0) ||
          (rhs.is_constant() && rhs.type().id() == ID_pointer))
        {
          continue;
        }
        const perf_s1_descriptort r = classify(function, d, rhs, depth - 1);
        if(r.parameter.has_value() && !result.parameter.has_value())
          result.parameter = r.parameter;
        result.unbuffered |= r.unbuffered;
        found.push_back({r.channel, r.evidence});
      }
      // a local that is a copy of a parameter (`int fd = out;`)
      if(result.parameter.has_value())
      {
        bool only_parameter = true;
        for(const auto &f : found)
          only_parameter &= f.channel == ct::UNKNOWN;
        if(only_parameter)
          return result;
        result.parameter.reset();
      }
    }
  }
  const channel_factt joined = join_channels(found);
  for(const auto &f : found)
  {
    // (a definition of unknown origin makes the join unknown)
    if(f.channel == ct::UNKNOWN && joined.channel != ct::UNKNOWN)
    {
      result.channel = ct::UNKNOWN;
      return result;
    }
  }
  result.channel = joined.channel;
  result.evidence = joined.evidence;
  return result;
}

perf_s1_descriptort perf_small_io_implt::resolve_parameter(
  const irep_idt &function,
  std::size_t index,
  std::size_t depth) const
{
  using ct = perf_s1_channelt;
  perf_s1_descriptort result;
  const auto sites = callers.find(function);
  if(
    address_taken.count(function) != 0 || sites == callers.end() ||
    sites->second.empty())
  {
    return result;
  }
  std::vector<channel_factt> found;
  bool unbuffered = true;
  for(const auto &site : sites->second)
  {
    const auto &arguments = site.second->call_arguments();
    if(index >= arguments.size())
      return result;
    perf_s1_descriptort d =
      classify(site.first, site.second, arguments[index], 2);
    if(d.parameter.has_value() && depth > 0 && site.first != function)
    {
      const perf_s1_descriptort up =
        resolve_parameter(site.first, *d.parameter, depth - 1);
      d.channel = up.channel;
      d.evidence = up.evidence;
      d.unbuffered = up.unbuffered;
    }
    if(d.channel == ct::UNKNOWN)
      return result;
    unbuffered &= d.unbuffered;
    found.push_back(
      {d.channel,
       d.evidence + " (from " + id2string(site.first) + " at " +
         location_text(site.second->source_location()) + ")"});
  }
  const channel_factt joined = join_channels(found);
  result.channel = joined.channel;
  result.evidence = joined.evidence;
  result.unbuffered = unbuffered;
  return result;
}

std::optional<size_boundt> perf_small_io_implt::size_of(
  const irep_idt &function,
  const exprt &expr,
  std::size_t depth) const
{
  const exprt simplified = simplify_expr(expr, ns);
  if(simplified.is_constant())
  {
    const auto value = numeric_cast<mp_integer>(simplified);
    if(!value.has_value() || *value < 0)
      return {};
    size_boundt result;
    result.bytes = *value;
    result.size_of = is_sizeof(expr);
    return result;
  }
  const exprt &e = skip_typecast(expr);
  if(e.id() == ID_minus)
  {
    // (`n - done`: at most n, for sizes)
    return size_of(function, to_minus_expr(e).op0(), depth);
  }
  if(e.id() == ID_if)
  {
    const if_exprt &ite = to_if_expr(e);
    return join_sizes(
      size_of(function, ite.true_case(), depth),
      size_of(function, ite.false_case(), depth));
  }
  if(e.id() != ID_symbol || depth == 0)
    return {};
  const irep_idt &identifier = to_symbol_expr(e).identifier();
  if(dirty(function).count(identifier) != 0)
    return {};
  const auto parameter = parameter_index(function, identifier);
  if(!parameter.has_value() && is_static(identifier))
    return {};
  // the definitions of the variable, other than decrements (`n -= done`)
  std::optional<size_boundt> result;
  if(parameter.has_value())
  {
    result = size_boundt{};
    result->parameter = parameter;
  }
  const auto defs = definitions(function).find(identifier);
  bool any = parameter.has_value();
  if(defs != definitions(function).end())
  {
    for(const auto &d : defs->second)
    {
      if(d->is_function_call())
        return {};
      const exprt &rhs = skip_typecast(d->assign_rhs());
      if(rhs.id() == ID_minus && skip_typecast(to_minus_expr(rhs).op0()) == e)
      {
        continue;
      }
      const auto s = size_of(function, rhs, depth - 1);
      result = any ? join_sizes(result, s) : s;
      any = true;
      if(!result.has_value())
        return {};
    }
  }
  return any ? result : std::optional<size_boundt>{};
}

buffer_boundt perf_small_io_implt::buffer_bound(
  const irep_idt &function,
  const exprt &expr,
  std::size_t depth) const
{
  buffer_boundt result;
  const exprt &e = skip_typecast(expr);
  const auto object_bound = [&](const exprt &object)
  {
    // (an element: the bound is the whole array)
    const exprt &whole =
      object.id() == ID_index ? to_index_expr(object).array() : object;
    if(whole.id() == ID_string_constant)
    {
      result.bytes = to_string_constant(whole).value().size() + 1;
      result.text = "a string literal";
      return;
    }
    const auto size = pointer_offset_size(whole.type(), ns);
    if(size.has_value() && size->get() > 0)
    {
      result.bytes = size->get();
      result.text = "the buffer `" + from_expr(ns, function, whole) + "` has " +
                    integer2string(size->get()) + " bytes";
    }
  };
  if(e.id() == ID_address_of)
  {
    object_bound(to_address_of_expr(e).object());
    return result;
  }
  if(e.id() == ID_string_constant)
  {
    object_bound(e);
    return result;
  }
  if(e.id() != ID_symbol || depth == 0)
    return result;
  const irep_idt &identifier = to_symbol_expr(e).identifier();
  const auto defs = definitions(function).find(identifier);
  const bool assigned = defs != definitions(function).end();
  const auto parameter = parameter_index(function, identifier);
  if(parameter.has_value() && !assigned)
  {
    result.parameter = parameter;
    return result;
  }
  if(
    !assigned || parameter.has_value() || is_static(identifier) ||
    dirty(function).count(identifier) != 0)
  {
    return result;
  }
  // a local pointer: the largest of the buffers of its definitions
  for(const auto &d : defs->second)
  {
    if(d->is_function_call())
      return {};
    const buffer_boundt b = buffer_bound(function, d->assign_rhs(), depth - 1);
    if(!b.bytes.has_value())
      return {};
    if(!result.bytes.has_value() || *b.bytes > *result.bytes)
    {
      result.bytes = b.bytes;
      result.text = b.text;
    }
  }
  return result;
}

const function_loopst &
perf_small_io_implt::loops(const irep_idt &function) const
{
  const auto known = loops_of.find(function);
  if(known != loops_of.end())
    return *known->second;
  // (entered before it is computed: is_retry may come back here through
  // the operations of the loop's callees)
  std::unique_ptr<function_loopst> &slot = loops_of[function];
  slot = std::make_unique<function_loopst>();
  function_loopst &l = *slot;
  const goto_functiont *f = body_of(function);
  if(f == nullptr)
    return l;
  l.loops(f->body);
  for(const auto &loop : l.loops.loop_map)
  {
    bool iterates = false;
    for(const auto &t : loop.second)
    {
      if(
        t->is_goto() && t->get_target() == loop.first &&
        !simplify_expr(t->condition(), ns).is_false())
      {
        iterates = true;
      }
    }
    if(!iterates)
      continue;
    l.iterating.insert(loop.first->location_number);
    if(const auto retry = is_retry(loop.second))
    {
      l.retry.emplace(loop.first->location_number, *retry);
      continue;
    }
    if(const auto discarding = discards(function, loop.second))
    {
      l.retry.emplace(loop.first->location_number, *discarding);
      continue;
    }
    for(const auto &t : loop.second)
    {
      // (a call that the loop repeats only when it fails is not repeated
      // per item)
      if(
        t->is_function_call() &&
        !continues_after_success(function, loop.first, loop.second, t))
      {
        continue;
      }
      l.in_data_loop.insert(t->location_number);
    }
  }
  return l;
}

std::optional<exprt> perf_small_io_implt::success_value(targett call) const
{
  const exprt &f = call->call_function();
  if(f.id() != ID_symbol || call->call_lhs().is_nil())
    return {};
  const primitivet *p = primitive_of(unlinked(to_symbol_expr(f).identifier()));
  const typet &type = call->call_lhs().type();
  if(p == nullptr || (type.id() != ID_signedbv && type.id() != ID_unsignedbv))
    return {};
  if(p->kind == perf_s1_kindt::SYNC || p->kind == perf_s1_kindt::FLUSH)
    return from_integer(0, type);
  if(
    (p->kind != perf_s1_kindt::READ && p->kind != perf_s1_kindt::WRITE) ||
    static_cast<std::size_t>(p->size) >= call->call_arguments().size())
  {
    return {};
  }
  const auto size = numeric_cast<mp_integer>(
    simplify_expr(call->call_arguments()[p->size], ns));
  if(!size.has_value())
    return {};
  return from_integer(*size, type);
}

bool perf_small_io_implt::continues_after_success(
  const irep_idt &function,
  targett header,
  const natural_loopst::loopt &loop,
  targett call) const
{
  const auto success = success_value(call);
  const goto_functiont *f = body_of(function);
  if(!success.has_value() || f == nullptr || call->call_lhs().id() != ID_symbol)
    return true;
  // the result and its copies, if the loop assigns them nothing else
  std::set<irep_idt> result{to_symbol_expr(call->call_lhs()).identifier()};
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &t : loop)
    {
      if(
        t->is_assign() && t->assign_lhs().id() == ID_symbol &&
        skip_typecast(t->assign_rhs()).id() == ID_symbol &&
        result.count(
          to_symbol_expr(skip_typecast(t->assign_rhs())).identifier()) != 0)
      {
        changed |=
          result.insert(to_symbol_expr(t->assign_lhs()).identifier()).second;
      }
    }
  }
  for(const auto &t : loop)
  {
    const exprt *lhs = t->is_assign()          ? &t->assign_lhs()
                       : t->is_function_call() ? &t->call_lhs()
                                               : nullptr;
    if(lhs == nullptr || lhs->id() != ID_symbol || t == call)
      continue;
    const exprt &rhs = t->is_assign() ? skip_typecast(t->assign_rhs())
                                      : static_cast<exprt>(*lhs);
    if(
      result.count(to_symbol_expr(*lhs).identifier()) != 0 &&
      !(t->is_assign() && rhs.id() == ID_symbol &&
        result.count(to_symbol_expr(rhs).identifier()) != 0))
    {
      result.erase(to_symbol_expr(*lhs).identifier());
    }
  }
  // \return the condition with the result replaced by the success value,
  //   simplified, if it then depends on constants only
  const auto decide = [&](const exprt &condition) -> std::optional<bool>
  {
    exprt c = condition;
    std::function<void(exprt &)> substitute = [&](exprt &e)
    {
      if(
        e.id() == ID_symbol &&
        result.count(to_symbol_expr(e).identifier()) != 0)
      {
        e = typecast_exprt::conditional_cast(*success, e.type());
        return;
      }
      for(auto &op : e.operands())
        substitute(op);
    };
    substitute(c);
    c = simplify_expr(c, ns);
    if(c.is_true())
      return true;
    if(c.is_false())
      return false;
    return {};
  };
  std::set<unsigned> visited;
  std::vector<targett> work{call};
  while(!work.empty())
  {
    const targett t = work.back();
    work.pop_back();
    if(t->is_function_call() && perf_does_not_return(*t, ns))
      continue;
    std::vector<targett> next;
    if(t->is_goto() && t->has_condition())
    {
      const auto taken = decide(t->condition());
      if(!taken.has_value() || *taken)
        next.push_back(t->get_target());
      if(!taken.has_value() || !*taken)
        next.push_back(std::next(t));
    }
    else
    {
      for(const auto &successor : f->body.get_successors(t))
        next.push_back(successor);
    }
    for(const auto &n : next)
    {
      if(n == header)
        return true;
      if(
        n == f->body.instructions.end() || !loop.contains(n) ||
        !visited.insert(n->location_number).second)
      {
        continue;
      }
      work.push_back(n);
    }
  }
  return false;
}

std::optional<std::string>
perf_small_io_implt::is_retry(const natural_loopst::loopt &loop) const
{
  std::set<irep_idt> results;
  std::optional<std::string> errno_read;
  bool io = false;
  for(const auto &t : loop)
  {
    if(!t->is_function_call())
      continue;
    const std::string callee = unlinked(perf_callee_name(t->call_function()));
    if(t->call_lhs().id() == ID_symbol)
      results.insert(to_symbol_expr(t->call_lhs()).identifier());
    if(callee == "__errno_location")
    {
      errno_read = "errno at " + location_text(t->source_location());
      continue;
    }
    bool through_pointer;
    bool has_ops = false;
    for(const auto &target : targets(t, through_pointer))
    {
      const primitivet *p = primitive_of(unlinked(target));
      has_ops |= p != nullptr ||
                 (body_of(target) != nullptr &&
                  in_progress.count(target) == 0 && !ops(target).empty());
    }
    if(!has_ops)
      return {};
    io = true;
  }
  if(!io || !errno_read.has_value())
    return {};
  for(const auto &t : loop)
  {
    if(!t->is_assign())
      continue;
    const exprt &lhs = t->assign_lhs();
    if(lhs.id() != ID_symbol)
      return {};
    const irep_idt &identifier = to_symbol_expr(lhs).identifier();
    const std::string &name = id2string(identifier);
    // (the temporaries of conditions)
    if(
      results.count(identifier) == 0 &&
      name.find("::$tmp::") == std::string::npos &&
      name.find("tmp_if_expr") == std::string::npos)
    {
      return {};
    }
  }
  return "the loop retries its system calls after errors (it reads " +
         *errno_read + " and stores nothing but their results)";
}

/// \return true if \p expr, below casts, points to characters (a buffer of
///   bytes, not a record)
static bool character_data(const exprt &expr)
{
  const exprt &e = skip_typecast(expr);
  if(e.type().id() != ID_pointer)
    return false;
  const typet &base = to_pointer_type(e.type()).base_type();
  return (base.id() == ID_signedbv || base.id() == ID_unsignedbv) &&
         to_bitvector_type(base).get_width() == 8;
}

std::optional<std::string> perf_small_io_implt::discards(
  const irep_idt &function,
  const natural_loopst::loopt &loop) const
{
  static const std::set<std::string> compare = {
    "strcmp",
    "strncmp",
    "strcasecmp",
    "strncasecmp",
    "memcmp",
    "bcmp",
    "strstr",
    "strcasestr",
    "memchr",
    "strchr",
    "strrchr",
    "memmem",
    "__builtin_memcmp",
    "__builtin_strcmp",
    "__builtin_strncmp",
    "strlen"};
  static const std::set<std::string> wait = {
    "__errno_location",
    "poll",
    "usleep",
    "sleep",
    "nanosleep",
    "clock_nanosleep",
    "sched_yield",
    "gettimeofday",
    "clock_gettime",
    "time"};
  std::set<irep_idt> results;
  std::set<std::string> buffers;
  std::optional<std::string> read;
  for(const auto &t : loop)
  {
    if(!t->is_function_call())
      continue;
    if(t->call_lhs().id() == ID_symbol)
      results.insert(to_symbol_expr(t->call_lhs()).identifier());
    const std::string callee = unlinked(perf_callee_name(t->call_function()));
    if(compare.count(callee) != 0 || wait.count(callee) != 0)
      continue;
    const std::vector<perf_s1_opt> found = call_ops(function, t);
    if(found.empty())
      return {};
    for(const auto &op : found)
    {
      // (a byte at a time is a scan for a delimiter, which is per byte)
      if(
        op.kind != perf_s1_kindt::READ ||
        (op.bytes.has_value() && *op.bytes <= perf_s1_tiny_bytes))
      {
        return {};
      }
    }
    bool characters = false;
    for(const auto &a : t->call_arguments())
    {
      if(character_data(a))
      {
        characters = true;
        buffers.insert(key_of(a));
      }
    }
    if(!characters)
      return {};
    read = callee + " at " + location_text(t->source_location());
  }
  if(!read.has_value())
    return {};
  for(const auto &t : loop)
  {
    if(!t->is_assign())
      continue;
    const exprt &lhs = t->assign_lhs();
    if(lhs.id() == ID_symbol)
    {
      const irep_idt &identifier = to_symbol_expr(lhs).identifier();
      const std::string &name = id2string(identifier);
      if(
        results.count(identifier) != 0 ||
        name.find("::$tmp::") != std::string::npos ||
        name.find("tmp_if_expr") != std::string::npos)
      {
        continue;
      }
    }
    const std::string key = lhs.id() == ID_dereference
                              ? key_of(to_dereference_expr(lhs).pointer())
                              : key_of(lhs);
    if(key.empty() || buffers.count(key) == 0)
      return {};
  }
  return "the loop discards what it reads (" + *read +
         "): it stores nothing but the results and into the buffer read "
         "into, and only compares the data; it drains a descriptor or waits "
         "for an expected reply";
}

bool perf_small_io_implt::reaches(
  const goto_programt &body,
  targett start,
  targett target,
  const natural_loopst::loopt *loop,
  const std::function<bool(targett, targett)> &skip) const
{
  std::set<unsigned> visited{start->location_number};
  std::vector<targett> work{start};
  while(!work.empty())
  {
    const targett t = work.back();
    work.pop_back();
    if(t == target)
      return true;
    for(const auto &n : body.get_successors(t))
    {
      if(
        n == body.instructions.end() || skip(t, n) ||
        (loop != nullptr && (n == start || !loop->contains(n))))
      {
        continue;
      }
      if(visited.insert(n->location_number).second)
        work.push_back(n);
    }
  }
  return false;
}

const std::vector<perf_small_io_implt::batch_edget> &
perf_small_io_implt::batch_edges(const irep_idt &function) const
{
  const auto known = batch_edges_of.find(function);
  if(known != batch_edges_of.end())
    return known->second;
  std::vector<batch_edget> result;
  if(const goto_functiont *f = body_of(function))
  {
    const auto &instructions = f->body.instructions;
    for(auto g = instructions.begin(); g != instructions.end(); ++g)
    {
      if(
        !g->is_goto() || !g->has_condition() || g->get_target() == std::next(g))
      {
        continue;
      }
      // the two edges of the jump with their conditions
      const std::pair<targett, exprt> edges[] = {
        {g->get_target(), simplify_expr(g->condition(), ns)},
        {std::next(g), simplify_expr(not_exprt{g->condition()}, ns)}};
      for(const auto &edge : edges)
      {
        if(const auto condition = batch_condition(edge.second))
        {
          result.push_back(
            {g,
             edge.first,
             *condition,
             "`" + from_expr(ns, function, edge.second) + "` at " +
               location_text(g->source_location())});
        }
      }
    }
  }
  return batch_edges_of[function] = std::move(result);
}

std::optional<mp_integer> perf_small_io_implt::chunk_bytes(targett call) const
{
  const std::string name = unlinked(perf_callee_name(call->call_function()));
  // (the arguments with the size and the number of items)
  static const std::map<std::string, std::pair<std::size_t, int>> blocks = {
    {"read", {2, -1}},
    {"__read_chk", {2, -1}},
    {"pread", {2, -1}},
    {"pread64", {2, -1}},
    {"__pread_chk", {2, -1}},
    {"__pread64_chk", {2, -1}},
    {"recv", {2, -1}},
    {"__recv_chk", {2, -1}},
    {"recvfrom", {2, -1}},
    {"__recvfrom_chk", {2, -1}},
    {"write", {2, -1}},
    {"pwrite", {2, -1}},
    {"pwrite64", {2, -1}},
    {"send", {2, -1}},
    {"sendto", {2, -1}},
    {"safe_read", {2, -1}},
    {"full_read", {2, -1}},
    {"safe_write", {2, -1}},
    {"full_write", {2, -1}},
    {"fread", {1, 2}},
    {"fread_unlocked", {1, 2}},
    {"__fread_chk", {2, 3}},
    {"__fread_unlocked_chk", {2, 3}},
    {"fwrite", {1, 2}},
    {"fwrite_unlocked", {1, 2}}};
  const auto block = blocks.find(name);
  const auto &arguments = call->call_arguments();
  if(block == blocks.end() || block->second.first >= arguments.size())
    return {};
  auto bytes =
    numeric_cast<mp_integer>(simplify_expr(arguments[block->second.first], ns));
  if(block->second.second >= 0 && bytes.has_value())
  {
    const std::size_t index = static_cast<std::size_t>(block->second.second);
    const auto count =
      index < arguments.size()
        ? numeric_cast<mp_integer>(simplify_expr(arguments[index], ns))
        : std::optional<mp_integer>{};
    bytes = count.has_value() ? *bytes * *count : std::optional<mp_integer>{};
  }
  if(!bytes.has_value() || *bytes <= perf_s1_short_bytes)
    return {};
  return bytes;
}

std::optional<perf_s1_batcht> perf_small_io_implt::batch_guard(
  const irep_idt &function,
  targett start,
  const natural_loopst::loopt *loop,
  targett target) const
{
  const goto_functiont *f = body_of(function);
  if(f == nullptr || start == target)
    return {};
  const goto_programt &body = f->body;
  for(const auto &edge : batch_edges(function))
  {
    const auto behind = [&edge](targett from, targett to)
    { return from == edge.from && to == edge.to; };
    if(
      (loop != nullptr && !loop->contains(edge.from)) ||
      reaches(body, start, target, loop, behind))
    {
      continue;
    }
    // (the exit of a nested loop, `for(i = 0; i < 256; i++)`, is taken on
    // every pass)
    bool exit = false;
    for(const auto &other : loops(function).loops.loop_map)
      exit |=
        other.second.contains(edge.from) && !other.second.contains(edge.to);
    if(exit)
      continue;
    if(edge.condition.operand.is_not_nil())
    {
      // x of `x % K == r` changes between the passes: it is assigned in the
      // region, or it is a parameter of a function called per item
      const exprt &x = edge.condition.operand;
      bool changes =
        loop == nullptr && x.id() == ID_symbol &&
        parameter_index(function, to_symbol_expr(x).identifier()).has_value();
      for(auto t = body.instructions.begin();
          t != body.instructions.end() && !changes;
          ++t)
      {
        const exprt *lhs = t->is_assign()          ? &t->assign_lhs()
                           : t->is_function_call() ? &t->call_lhs()
                                                   : nullptr;
        changes = lhs != nullptr && (loop == nullptr || loop->contains(t)) &&
                  skip_typecast(*lhs) == x;
      }
      if(!changes)
        continue;
    }
    if(edge.condition.counter.is_not_nil())
    {
      // a counter: the code behind the edge resets it below K
      bool reset = false;
      for(auto t = body.instructions.begin();
          t != body.instructions.end() && !reset;
          ++t)
      {
        if(
          !t->is_assign() || (loop != nullptr && !loop->contains(t)) ||
          skip_typecast(t->assign_lhs()) != edge.condition.counter)
        {
          continue;
        }
        const auto value =
          numeric_cast<mp_integer>(simplify_expr(t->assign_rhs(), ns));
        reset = value.has_value() && *value < edge.condition.per &&
                !reaches(body, start, t, loop, behind);
      }
      if(!reset)
        continue;
    }
    return perf_s1_batcht{edge.condition.per, edge.text};
  }
  return {};
}

std::optional<perf_s1_opt> perf_small_io_implt::primitive_op(
  const irep_idt &function,
  targett call,
  const irep_idt &name,
  const primitivet &primitive,
  bool through_pointer) const
{
  using kt = perf_s1_kindt;
  const auto &arguments = call->call_arguments();
  perf_s1_opt op;
  op.kind = primitive.kind;
  op.primitive = name;
  op.chain.push_back(
    {function, name, location_text(call->source_location()), through_pointer});
  // a size that is not a constant: at most the size of the buffer moved
  const auto bound_by_buffer = [&](std::size_t index)
  {
    const buffer_boundt b = buffer_bound(function, arguments[index], 2);
    if(b.bytes.has_value())
    {
      op.bytes = b.bytes;
      op.bounded_by = b.text;
    }
    else if(b.parameter.has_value())
      op.buffer_parameter = b.parameter;
    else
      op.variable = true;
  };
  if(primitive.kind == kt::READ || primitive.kind == kt::WRITE)
  {
    if(static_cast<std::size_t>(primitive.size) >= arguments.size())
      return {};
    const auto size = size_of(function, arguments[primitive.size], 3);
    if(size.has_value())
    {
      op.bytes = size->bytes;
      op.size_parameter = size->parameter;
      op.size_of = size->size_of;
      // (a size that is a parameter may be variable in the callers)
      if(size->parameter.has_value())
        op.buffer_parameter = buffer_bound(function, arguments[1], 2).parameter;
    }
    else
      bound_by_buffer(1);
  }
  else if(primitive.kind == kt::STDIO_WRITE)
  {
    if(primitive.fixed_bytes > 0)
      op.bytes = primitive.fixed_bytes;
    else if(primitive.count == -2)
    {
      if(static_cast<std::size_t>(primitive.size) >= arguments.size())
        return {};
      bound_by_buffer(static_cast<std::size_t>(primitive.size));
    }
    else
    {
      if(static_cast<std::size_t>(primitive.count) >= arguments.size())
        return {};
      const auto size = size_of(function, arguments[primitive.size], 3);
      const auto count = size_of(function, arguments[primitive.count], 3);
      if(
        !size.has_value() || !count.has_value() || !size->bytes.has_value() ||
        !count->bytes.has_value())
      {
        return {};
      }
      op.bytes = *size->bytes * *count->bytes;
      op.size_of = size->size_of;
    }
  }
  if(op.bytes.has_value())
  {
    const std::size_t limit =
      primitive.kind == kt::STDIO_WRITE && !op.bounded_by.has_value()
        ? perf_s1_tiny_bytes
        : perf_s1_short_bytes;
    if(*op.bytes > limit || *op.bytes == 0)
      return {};
  }
  if(primitive.descriptor < 0)
  {
    op.descriptor.channel = perf_s1_channelt::STANDARD;
    op.descriptor.text = "stdout";
    op.descriptor.evidence = "stdout";
    op.descriptor.unbuffered = unbuffered.count("symbol:stdout") != 0;
  }
  else if(static_cast<std::size_t>(primitive.descriptor) < arguments.size())
  {
    op.descriptor =
      classify(function, call, arguments[primitive.descriptor], 3, true);
  }
  else
    return {};
  if(primitive.socket && op.descriptor.channel == perf_s1_channelt::UNKNOWN)
  {
    op.descriptor.channel = perf_s1_channelt::SOCKET;
    op.descriptor.evidence = id2string(name);
  }
  if(
    primitive.kind == kt::STDIO_WRITE && !op.descriptor.unbuffered &&
    !op.descriptor.parameter.has_value())
  {
    return {};
  }
  return op;
}

std::vector<perf_s1_opt> perf_small_io_implt::target_ops(
  const irep_idt &function,
  targett call,
  const irep_idt &target,
  bool through_pointer) const
{
  // (a body for a primitive's name, glibc's fortified inline read, is the
  // primitive)
  const irep_idt name{unlinked(target)};
  const primitivet *primitive = primitive_of(id2string(name));
  if(
    primitive != nullptr && (!primitive->wrapper || body_of(target) == nullptr))
  {
    if(
      const auto op =
        primitive_op(function, call, name, *primitive, through_pointer))
    {
      return {*op};
    }
    return {};
  }
  if(body_of(target) == nullptr || in_progress.count(target) != 0)
    return {};
  std::vector<perf_s1_opt> result;
  const auto &arguments = call->call_arguments();
  for(const auto &callee_op : ops(target))
  {
    if(callee_op.chain.size() >= perf_s1_max_chain)
      continue;
    perf_s1_opt op = callee_op;
    op.chain.insert(
      op.chain.begin(),
      perf_s1_stept{
        function,
        target,
        location_text(call->source_location()),
        through_pointer});
    if(callee_op.size_parameter.has_value())
    {
      if(*callee_op.size_parameter >= arguments.size())
        continue;
      const auto size =
        size_of(function, arguments[*callee_op.size_parameter], 3);
      // (a size that is not a constant here may be bounded by the buffer)
      if(!size.has_value() && !callee_op.buffer_parameter.has_value())
        continue;
      op.bytes.reset();
      op.size_parameter.reset();
      if(size.has_value())
      {
        op.bytes = size->bytes;
        op.size_parameter = size->parameter;
        op.size_of = size->size_of;
      }
      const std::size_t limit = op.kind == perf_s1_kindt::STDIO_WRITE
                                  ? perf_s1_tiny_bytes
                                  : perf_s1_short_bytes;
      if(op.bytes.has_value() && (*op.bytes > limit || *op.bytes == 0))
        continue;
    }
    if(
      callee_op.buffer_parameter.has_value() && !op.bytes.has_value() &&
      !op.size_parameter.has_value())
    {
      // (a size bounded by the buffer that the caller passes)
      if(*callee_op.buffer_parameter >= arguments.size())
        continue;
      const buffer_boundt b =
        buffer_bound(function, arguments[*callee_op.buffer_parameter], 2);
      op.buffer_parameter = b.parameter;
      if(b.bytes.has_value())
      {
        if(*b.bytes > perf_s1_short_bytes)
          continue;
        op.bytes = b.bytes;
        op.bounded_by = b.text;
      }
      else if(!b.parameter.has_value())
        op.variable = true;
    }
    if(callee_op.descriptor.parameter.has_value())
    {
      if(*callee_op.descriptor.parameter >= arguments.size())
        continue;
      op.descriptor = classify(
        function, call, arguments[*callee_op.descriptor.parameter], 3, true);
      if(
        op.descriptor.channel == perf_s1_channelt::UNKNOWN &&
        callee_op.descriptor.channel != perf_s1_channelt::UNKNOWN)
      {
        op.descriptor.channel = callee_op.descriptor.channel;
        op.descriptor.evidence = callee_op.descriptor.evidence;
      }
      op.descriptor.names.insert(
        op.descriptor.names.end(),
        callee_op.descriptor.names.begin(),
        callee_op.descriptor.names.end());
      if(
        op.kind == perf_s1_kindt::STDIO_WRITE && !op.descriptor.unbuffered &&
        !op.descriptor.parameter.has_value())
      {
        continue;
      }
    }
    result.push_back(std::move(op));
  }
  return result;
}

std::vector<perf_s1_opt>
perf_small_io_implt::call_ops(const irep_idt &function, targett call) const
{
  std::vector<perf_s1_opt> result;
  bool through_pointer;
  for(const auto &target : targets(call, through_pointer))
  {
    auto ops = target_ops(function, call, target, through_pointer);
    for(auto &op : ops)
      result.push_back(std::move(op));
  }
  return result;
}

const std::vector<perf_s1_opt> &
perf_small_io_implt::ops(const irep_idt &function) const
{
  const auto known = per_call.find(function);
  if(known != per_call.end())
    return known->second;
  static const std::vector<perf_s1_opt> none;
  const goto_functiont *f = body_of(function);
  // (the bodies of primitives, glibc's fortified inline read, are the
  // primitive)
  const primitivet *p = primitive_of(unlinked(function));
  if(f == nullptr || (p != nullptr && !p->wrapper))
    return none;
  in_progress.insert(function);
  std::vector<perf_s1_opt> result;
  const std::set<unsigned> &ends = cold(function);
  const function_loopst &l = loops(function);
  std::set<std::string> seen;
  const auto &instructions = f->body.instructions;
  for(auto t = instructions.begin(); t != instructions.end(); ++t)
  {
    if(!t->is_function_call() || ends.count(t->location_number) != 0)
      continue;
    const bool repeated = l.in_data_loop.count(t->location_number) != 0;
    std::vector<perf_s1_opt> call_result = call_ops(function, t);
    // (a call that the function makes once per K calls of it only)
    const auto guard =
      call_result.empty()
        ? std::optional<perf_s1_batcht>{}
        : batch_guard(function, instructions.begin(), nullptr, t);
    for(auto &op : call_result)
    {
      op.batch = combine_batches(op.batch, guard);
      // an operation that a loop of this function over data repeats is
      // reported at that loop, unless its size is a parameter (a loop
      // that completes a partial transfer)
      if(repeated && (!op.size_parameter.has_value() || op.bytes.has_value()))
      {
        continue;
      }
      std::string key = as_string(op.kind) + " " + op.chain.back().location +
                        " " + op.chain.front().location;
      if(result.size() >= 16 || !seen.insert(key).second)
        continue;
      result.push_back(std::move(op));
    }
  }
  in_progress.erase(function);
  return per_call[function] = std::move(result);
}

std::optional<perf_s1_batcht> combine_batches(
  const std::optional<perf_s1_batcht> &a,
  const std::optional<perf_s1_batcht> &b)
{
  if(!a.has_value())
    return b;
  if(!b.has_value())
    return a;
  return perf_s1_batcht{a->per * b->per, a->text + ", " + b->text};
}

perf_small_iot::perf_small_iot(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const perf_function_pointerst &function_pointers)
  : impl{
      std::make_unique<perf_small_io_implt>(goto_model, ns, function_pointers)}
{
}

perf_small_iot::~perf_small_iot() = default;

std::vector<perf_s1_opt> perf_small_iot::call_ops(
  const irep_idt &function,
  goto_programt::const_targett call) const
{
  std::vector<perf_s1_opt> result = impl->call_ops(function, call);
  // (a size or descriptor that is still a parameter is not known here: the
  // descriptor is resolved from the callers, a size must be constant)
  result.erase(
    std::remove_if(
      result.begin(),
      result.end(),
      [](const perf_s1_opt &op)
      { return op.size_parameter.has_value() && !op.bytes.has_value(); }),
    result.end());
  for(auto &op : result)
  {
    if(op.buffer_parameter.has_value() && !op.bytes.has_value())
    {
      op.buffer_parameter.reset();
      op.variable = true;
    }
  }
  for(auto &op : result)
  {
    if(!op.descriptor.parameter.has_value())
      continue;
    const perf_s1_descriptort up =
      impl->resolve_parameter(function, *op.descriptor.parameter, 2);
    if(up.channel != perf_s1_channelt::UNKNOWN)
    {
      op.descriptor.channel = up.channel;
      op.descriptor.evidence = up.evidence;
      op.descriptor.unbuffered |= up.unbuffered;
    }
    else if(op.descriptor.evidence.empty())
    {
      const goto_functiont *f = impl->body_of(function);
      const symbolt *symbol = nullptr;
      if(
        f != nullptr &&
        *op.descriptor.parameter < f->parameter_identifiers.size() &&
        !impl->ns.lookup(
          f->parameter_identifiers[*op.descriptor.parameter], symbol))
      {
        op.descriptor.evidence = "parameter `" + id2string(symbol->base_name) +
                                 "` of " + id2string(function);
      }
    }
  }
  // stdio output needs a stream without a buffer
  result.erase(
    std::remove_if(
      result.begin(),
      result.end(),
      [](const perf_s1_opt &op) {
        return op.kind == perf_s1_kindt::STDIO_WRITE &&
               !op.descriptor.unbuffered;
      }),
    result.end());
  return result;
}

bool perf_small_iot::has_candidates(const irep_idt &function) const
{
  const goto_functiont *f = impl->body_of(function);
  if(f == nullptr)
    return false;
  bool loops = false;
  for(const auto &instruction : f->body.instructions)
    loops |= instruction.is_backwards_goto();
  if(!loops)
    return false;
  const auto &instructions = f->body.instructions;
  for(auto t = instructions.begin(); t != instructions.end(); ++t)
  {
    if(t->is_function_call() && !impl->call_ops(function, t).empty())
      return true;
  }
  return false;
}

std::optional<std::string> perf_small_iot::retry_loop(
  const irep_idt &function,
  goto_programt::const_targett header,
  goto_programt::const_targett call) const
{
  const function_loopst &l = impl->loops(function);
  const auto retry = l.retry.find(header->location_number);
  if(retry != l.retry.end())
    return retry->second;
  const auto loop = l.loops.loop_map.find(header);
  if(
    loop != l.loops.loop_map.end() &&
    !impl->continues_after_success(function, header, loop->second, call))
  {
    return "the loop repeats the call only when it fails or moves nothing "
           "(a retry or poll loop)";
  }
  return {};
}

std::optional<perf_s1_batcht> perf_small_iot::batch_guard(
  const irep_idt &function,
  goto_programt::const_targett header,
  const natural_loopst::loopt &loop,
  goto_programt::const_targett call) const
{
  return impl->batch_guard(function, header, &loop, call);
}

std::optional<std::string> perf_small_iot::chunk_transfer(
  const irep_idt &function,
  goto_programt::const_targett header,
  const natural_loopst::loopt &loop,
  goto_programt::const_targett call) const
{
  const goto_functiont *f = impl->body_of(function);
  if(f == nullptr)
    return {};
  for(const auto &t : loop)
  {
    if(!t->is_function_call() || t == call)
      continue;
    const auto bytes = impl->chunk_bytes(t);
    if(!bytes.has_value())
      continue;
    // the transfer is on every path from the header to the call or from
    // the call back to the header
    const auto into = [&t](targett, targett to) { return to == t; };
    if(
      t == header || !impl->reaches(f->body, header, call, &loop, into) ||
      !impl->reaches(f->body, call, header, &loop, into))
    {
      return "per chunk: the loop moves " + integer2string(*bytes) +
             " bytes per iteration (" +
             unlinked(perf_callee_name(t->call_function())) + " at " +
             location_text(t->source_location()) + ")";
    }
  }
  return {};
}

std::optional<std::string>
perf_small_iot::terminal_evidence(const irep_idt &function) const
{
  static const std::set<std::string> names = {
    "isatty",
    "tcgetattr",
    "tcsetattr",
    "cfmakeraw",
    "ttyname",
    "ttyname_r",
    "getpass",
    "tcflush",
    "tcgetpgrp"};
  const goto_functiont *f = impl->body_of(function);
  if(f == nullptr)
    return {};
  for(const auto &instruction : f->body.instructions)
  {
    if(!instruction.is_function_call())
      continue;
    const std::string callee =
      unlinked(perf_callee_name(instruction.call_function()));
    if(names.count(callee) != 0)
    {
      return callee + " in " + id2string(function) + " at " +
             location_text(instruction.source_location());
    }
  }
  return {};
}

bool perf_small_iot::reads_standard_input(
  const irep_idt &function,
  goto_programt::const_targett call) const
{
  const std::string callee = unlinked(perf_callee_name(call->call_function()));
  static const std::set<std::string> always = {
    "getchar",
    "getchar_unlocked",
    "gets",
    "scanf",
    "vscanf",
    "__isoc99_scanf",
    "__isoc23_scanf",
    "readline"};
  if(always.count(callee) != 0)
    return true;
  // the argument with the stream or descriptor
  static const std::map<std::string, std::size_t> stream = {
    {"fgets", 2},
    {"fgets_unlocked", 2},
    {"__fgets_chk", 3},
    {"getline", 2},
    {"getdelim", 3},
    {"fgetc", 0},
    {"getc", 0},
    {"_IO_getc", 0},
    {"fgetc_unlocked", 0},
    {"getc_unlocked", 0},
    {"fscanf", 0},
    {"__isoc99_fscanf", 0},
    {"__isoc23_fscanf", 0}};
  const auto entry = stream.find(callee);
  if(entry == stream.end() || entry->second >= call->call_arguments().size())
    return false;
  const perf_s1_descriptort d =
    impl->classify(function, call, call->call_arguments()[entry->second], 2);
  return d.channel == perf_s1_channelt::STANDARD &&
         (d.evidence == "stdin" || d.evidence == "standard input");
}

perf_s1_judgementt perf_small_iot::judge(
  const irep_idt &function,
  const natural_loopst::loopt &loop,
  const perf_s1_opt &op) const
{
  using ct = perf_s1_channelt;
  using kt = perf_s1_kindt;
  perf_s1_judgementt result;
  const perf_s1_descriptort &d = op.descriptor;
  // the functions on the path, from the loop's to the primitive's
  std::vector<irep_idt> path;
  for(const auto &step : op.chain)
    path.push_back(step.function);
  std::vector<std::string> names = d.names;
  for(const auto &f : path)
    names.push_back(id2string(f));
  const std::string where = d.evidence.empty() ? "" : " (" + d.evidence + ")";
  if(d.channel == ct::MEMORY)
  {
    result.drop = "a stream in memory: no system call" + where;
    return result;
  }
  if(d.channel == ct::WAKEUP)
  {
    result.drop = "wake-up: an eventfd, signalfd or timerfd" + where;
    return result;
  }
  if(d.channel == ct::PIPE && op.bytes.has_value() && *op.bytes <= 8)
  {
    result.drop =
      "wake-up: a pipe or socket pair that moves at most 8 bytes per call" +
      where;
    return result;
  }
  if(
    (d.channel == ct::UNKNOWN || d.channel == ct::PIPE) &&
    (op.kind == kt::READ || op.kind == kt::WRITE))
  {
    if(const auto name = wake_name(names))
    {
      result.drop = "wake-up: `" + *name + "` is named for waking or notifying";
      return result;
    }
  }
  if(d.channel == ct::TERMINAL)
  {
    result.drop = "terminal" + where;
    return result;
  }
  if(d.channel == ct::STANDARD || d.channel == ct::UNKNOWN)
  {
    for(const auto &f : path)
    {
      if(const auto evidence = terminal_evidence(f))
      {
        result.drop = "terminal: " + *evidence;
        return result;
      }
    }
    if(const auto name = terminal_name(names))
    {
      result.drop =
        "terminal: `" + *name + "` is named for a terminal or a passphrase";
      return result;
    }
  }
  if(d.channel == ct::STANDARD && op.kind != kt::READ && op.kind != kt::SYNC)
  {
    for(const auto &t : loop)
    {
      if(t->is_function_call() && reads_standard_input(function, t))
      {
        const std::string text =
          "the loop also reads standard input (" +
          id2string(perf_callee_name(t->call_function())) + " at " +
          location_text(t->source_location()) + ")";
        result.not_large = "interactive: " + text;
        result.notes.push_back("interactive: " + text);
        result.factors.emplace_back("interactive", 0.1);
        break;
      }
    }
    if(!result.not_large.has_value() && op.kind == kt::FLUSH)
    {
      result.not_large =
        "a flush of `" + d.text + "`: a terminal, a pipe or a file at run time";
    }
  }
  // diagnostics: standard error, or a function or descriptor on the path
  // named for errors, warnings or logging
  std::optional<std::string> diagnostics;
  if(
    d.channel == ct::STANDARD &&
    (d.evidence == "stderr" || d.evidence == "standard error"))
  {
    diagnostics = "the output goes to standard error";
  }
  else if(const auto name = diagnostic_name(names))
  {
    diagnostics = "`" + *name + "` is named for errors, warnings or logging";
  }
  if(diagnostics.has_value() && op.kind != kt::READ)
  {
    result.notes.push_back("diagnostics: " + *diagnostics);
    result.factors.emplace_back("diagnostics", 0.3);
  }
  // progress indicators: most update once per percent or per star, not per
  // item
  std::vector<std::string> functions;
  for(const auto &f : path)
    functions.push_back(id2string(f));
  if(op.kind != kt::READ)
  {
    if(const auto name = progress_name(functions))
    {
      result.notes.push_back(
        "progress: `" + *name + "` is named for progress output");
      result.factors.emplace_back("progress", 0.1);
    }
  }
  // test code
  for(const auto &step : op.chain)
  {
    const std::string file = step.location.substr(0, step.location.rfind(':'));
    if(test_code(file, id2string(step.function)))
    {
      result.notes.push_back(
        "test code: " + id2string(step.function) + " at " + step.location);
      result.factors.emplace_back("test code", 0.3);
      break;
    }
  }
  if(op.kind == kt::SYNC)
  {
    result.notes.push_back(
      "durability: a sync per record may be intended (databases, mail "
      "spools, journals); check whether each record must be durable on its "
      "own");
    result.factors.emplace_back("durability", 0.5);
  }
  // set-up: by name on the path, or every caller of the loop's function
  std::optional<std::string> setup;
  for(const auto &f : path)
  {
    if(setup_name(id2string(f)))
    {
      setup = "on the path through " + id2string(f) +
              ", which sets up, loads or configures";
      break;
    }
  }
  const auto sites = impl->callers.find(function);
  if(
    !setup.has_value() && impl->address_taken.count(function) == 0 &&
    sites != impl->callers.end() && !sites->second.empty())
  {
    bool all = true;
    std::set<std::string> names_of_callers;
    for(const auto &site : sites->second)
    {
      all &= setup_name(id2string(site.first));
      names_of_callers.insert(id2string(site.first));
    }
    if(all)
    {
      std::string list;
      for(const auto &n : names_of_callers)
        list += (list.empty() ? "" : ", ") + n;
      setup = id2string(function) + " is only called by set-up functions (" +
              list + ")";
    }
  }
  if(setup.has_value())
  {
    result.notes.push_back("set-up: " + *setup);
    result.factors.emplace_back("set-up", 0.3);
  }
  return result;
}

/// \return the position of \p location in the source, for an order: the
///   file, the line and the column (locations without a line or column
///   after those with one)
static std::tuple<std::string, std::size_t, std::size_t>
source_position(const source_locationt &location)
{
  const std::size_t none = std::numeric_limits<std::size_t>::max();
  return {
    id2string(location.get_file()),
    string2optional_size_t(id2string(location.get_line())).value_or(none),
    string2optional_size_t(id2string(location.get_column())).value_or(none)};
}

void perf_small_io_rank(std::vector<perf_findingt> &findings)
{
  using ct = perf_s1_channelt;
  std::vector<perf_findingt> result;
  struct rankedt
  {
    double rank;
    std::string key;
    perf_findingt record;
  };
  std::vector<rankedt> ranked;
  for(auto &f : findings)
  {
    if(f.finding_class != "S1" || !f.details.is_object())
    {
      result.push_back(std::move(f));
      continue;
    }
    const json_objectt &details = to_json_object(f.details);
    const std::string kind = details["kind"].value;
    const std::string channel = details["channel"].value;
    const std::string bytes = details["bytes"].value;
    const perf_size_categoryt category =
      f.size.has_value() ? f.size->category : perf_size_categoryt::UNKNOWN;
    const bool data = channel == as_string(ct::FILE) ||
                      channel == as_string(ct::STANDARD) ||
                      channel == as_string(ct::UNKNOWN);
    // data streams whose trip count grows with the input, then sockets,
    // then the rest
    const int tier = category == perf_size_categoryt::SMALL           ? 0
                     : category == perf_size_categoryt::LARGE && data ? 3
                     : channel == as_string(ct::SOCKET)               ? 2
                                                                      : 1;
    const bool tiny =
      kind == as_string(perf_s1_kindt::SYNC) ||
      (!bytes.empty() && std::stoul(bytes) <= perf_s1_tiny_bytes);
    const int size = tiny ? 2 : 1;
    const int operation = kind == as_string(perf_s1_kindt::FLUSH) ||
                              kind == as_string(perf_s1_kindt::STDIO_WRITE)
                            ? 1
                            : 2;
    const int stream =
      channel == as_string(ct::FILE)       ? 4
      : channel == as_string(ct::STANDARD) ? 3
      : channel == as_string(ct::UNKNOWN) || channel == as_string(ct::SOCKET)
        ? 2
        : 1;
    double rank = tier * 1000 + size * 100 + operation * 10 + stream;
    std::string factors;
    for(const auto &factor : to_json_array(details["factors"]))
    {
      const json_objectt &o = to_json_object(factor);
      rank *= std::stod(o["factor"].value);
      factors += (factors.empty() ? " (" : ", ") + o["name"].value + " x" +
                 o["factor"].value;
    }
    if(!factors.empty())
      factors += ")";
    f.notes.push_back(
      "rank: " + std::to_string(static_cast<long long>(rank)) + factors);
    f.score = rank;
    ranked.push_back(
      {rank,
       kind + " " + details["site"].value + " " + as_string(category),
       std::move(f)});
  }
  // (findings of equal rank in the order of their loops and calls in the
  // source: the detector visits the calls of a loop in the order of the
  // instructions' addresses, which differs between builds)
  std::stable_sort(
    ranked.begin(),
    ranked.end(),
    [](const rankedt &a, const rankedt &b)
    {
      if(a.rank != b.rank)
        return a.rank > b.rank;
      return std::make_pair(
               source_position(a.record.loop_location),
               source_position(a.record.site_location)) <
             std::make_pair(
               source_position(b.record.loop_location),
               source_position(b.record.site_location));
    });
  // one finding per system call site, kind and size category
  std::map<std::string, std::size_t> group_of;
  std::vector<std::vector<std::string>> others;
  const std::size_t first = result.size();
  for(auto &r : ranked)
  {
    const auto entry = group_of.find(r.key);
    if(entry == group_of.end())
    {
      group_of.emplace(r.key, others.size());
      others.emplace_back();
      result.push_back(std::move(r.record));
      continue;
    }
    const std::string name = id2string(r.record.function) + " (loop at " +
                             location_text(r.record.loop_location) + ")";
    std::vector<std::string> &o = others[entry->second];
    if(std::find(o.begin(), o.end(), name) == o.end())
      o.push_back(name);
  }
  for(std::size_t i = 0; i < others.size(); ++i)
  {
    if(others[i].empty())
      continue;
    std::string text = std::to_string(others[i].size()) +
                       " other loops reach the same system call:";
    for(std::size_t j = 0; j < others[i].size() && j < 5; ++j)
      text += (j == 0 ? " " : ", ") + others[i][j];
    if(others[i].size() > 5)
      text += ", ...";
    result[first + i].notes.push_back("group: " + text);
  }
  findings = std::move(result);
}
