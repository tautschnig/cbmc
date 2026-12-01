/*******************************************************************\

Module: Performance findings: input dependence of quantities

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: input dependence of quantities

#include "perf_input.h"

#include <util/arith_tools.h>
#include <util/expr_util.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/std_expr.h>
#include <util/symbol.h>

#include <goto-programs/goto_model.h>

#include <linking/static_lifetime_init.h>

#include "perf_library.h"
#include "perf_util.h"

/// At most this many pieces of evidence of each kind are kept.
static const std::size_t max_evidence = 3;

/// Parameters are resolved through at most this many levels of callers.
static const std::size_t max_caller_depth = 3;

/// At most this many function facts are computed in a nested way (through
/// return values, globals and callers); deeper requests give unknown.
static const std::size_t max_construction_depth = 12;

/// `x % k` and `x & k` with a constant k up to this value are small.
static const mp_integer max_small_modulus = 65536;

/// Add \p items to \p dest, keeping at most max_evidence distinct entries.
/// \return true if \p dest changed
static bool add_evidence(
  std::vector<std::string> &dest,
  const std::vector<std::string> &items)
{
  bool changed = false;
  for(const auto &item : items)
  {
    if(dest.size() >= max_evidence)
      break;
    if(std::find(dest.begin(), dest.end(), item) == dest.end())
    {
      dest.push_back(item);
      changed = true;
    }
  }
  return changed;
}

bool perf_provenancet::join(const perf_provenancet &other)
{
  bool changed = false;
  if(other.input && !input)
  {
    input = true;
    changed = true;
  }
  if(other.unknown && !unknown)
  {
    unknown = true;
    changed = true;
  }
  for(const auto p : other.parameters)
    changed |= parameters.insert(p).second;
  if(other.command_line && !command_line)
  {
    command_line = true;
    changed = true;
  }
  // Evidence alone does not count as a change (the fixpoint is over the
  // flags and parameters).
  add_evidence(input_evidence, other.input_evidence);
  add_evidence(unknown_evidence, other.unknown_evidence);
  add_evidence(small_evidence, other.small_evidence);
  return changed;
}

perf_provenancet perf_provenancet::make_input(const std::string &why)
{
  perf_provenancet result;
  result.input = true;
  result.input_evidence.push_back(why);
  return result;
}

perf_provenancet perf_provenancet::make_unknown(const std::string &why)
{
  perf_provenancet result;
  result.unknown = true;
  result.unknown_evidence.push_back(why);
  return result;
}

perf_provenancet perf_provenancet::make_small(const std::string &why)
{
  perf_provenancet result;
  result.small_evidence.push_back(why);
  return result;
}

perf_provenancet perf_provenancet::make_command_line(const std::string &why)
{
  perf_provenancet result = make_small(why);
  result.command_line = true;
  return result;
}

perf_provenancet perf_provenancet::make_parameter(std::size_t index)
{
  perf_provenancet result;
  result.parameters.insert(index);
  return result;
}

/// \return \p items joined by "; "
static std::string join_text(const std::vector<std::string> &items)
{
  std::string result;
  for(const auto &item : items)
    result += (result.empty() ? "" : "; ") + item;
  return result;
}

std::string perf_provenancet::to_string() const
{
  if(input)
    return "input: " + join_text(input_evidence);
  if(unknown || !parameters.empty())
    return "unknown: " + join_text(unknown_evidence);
  return "small: " + (small_evidence.empty() ? std::string{"constant"}
                                             : join_text(small_evidence));
}

/// Functions that read input, with the arguments they write the data to.
struct input_functiont
{
  /// The result is the amount read or the data (a character, a line).
  bool result = true;
  std::vector<std::size_t> written;
  /// Write through all arguments from this index on (scanf), if not 0.
  std::size_t written_from = 0;
};

static const std::map<irep_idt, input_functiont> &input_functions()
{
  // clang-format off
  static const std::map<irep_idt, input_functiont> map = {
    {"read", {true, {1}}}, {"__read_chk", {true, {1}}},
    {"pread", {true, {1}}}, {"pread64", {true, {1}}},
    {"readv", {true, {1}}},
    {"fread", {true, {0}}}, {"fread_unlocked", {true, {0}}},
    {"__fread_chk", {true, {0}}}, {"__fread_unlocked_chk", {true, {0}}},
    {"recv", {true, {1}}}, {"__recv_chk", {true, {1}}},
    {"recvfrom", {true, {1}}}, {"__recvfrom_chk", {true, {1}}},
    {"recvmsg", {true, {1}}},
    {"getline", {true, {0, 1}}}, {"getdelim", {true, {0, 1}}},
    {"__getdelim", {true, {0, 1}}},
    {"fgets", {true, {0}}}, {"fgets_unlocked", {true, {0}}},
    {"__fgets_chk", {true, {0}}}, {"__fgets_unlocked_chk", {true, {0}}},
    {"fgetws", {true, {0}}},
    {"fgetc", {true, {}}}, {"getc", {true, {}}}, {"getchar", {true, {}}},
    {"_IO_getc", {true, {}}}, {"fgetc_unlocked", {true, {}}},
    {"getc_unlocked", {true, {}}}, {"getchar_unlocked", {true, {}}},
    {"fgetwc", {true, {}}}, {"getwc", {true, {}}}, {"getwchar", {true, {}}},
    {"fscanf", {true, {}, 2}}, {"__isoc99_fscanf", {true, {}, 2}},
    {"__isoc23_fscanf", {true, {}, 2}},
    {"scanf", {true, {}, 1}}, {"__isoc99_scanf", {true, {}, 1}},
    {"__isoc23_scanf", {true, {}, 1}},
    {"readline", {true, {}}},
    {"readdir", {true, {}}}, {"readdir64", {true, {}}},
    {"mmap", {true, {}}}, {"mmap64", {true, {}}},
    {"gzread", {true, {1}}}, {"gzgets", {true, {1}}}, {"gzgetc", {true, {}}},
    {"gzfread", {true, {0}}},
    {"BIO_read", {true, {1}}}, {"BIO_read_ex", {true, {1}}},
    {"BIO_gets", {true, {1}}},
    {"SSL_read", {true, {1}}}, {"SSL_read_ex", {true, {1}}},
    {"gnutls_record_recv", {true, {1}}},
    {"g_io_channel_read_chars", {true, {1}}},
    {"g_io_channel_read_line", {true, {1}}},
    {"g_input_stream_read", {true, {1}}},
    {"g_file_get_contents", {true, {1, 2}}},
  };
  // clang-format on
  return map;
}

bool perf_input_analysist::is_input_function(const irep_idt &name)
{
  return input_functions().count(name) != 0;
}

/// Library functions whose result is computed from their arguments' values
/// or the contents of the objects they point to (lengths, conversions,
/// copies, allocations of that size).
static bool result_from_arguments(const irep_idt &name)
{
  // clang-format off
  static const std::set<irep_idt> set = {
    "atoi", "atol", "atoll", "atof", "strtol", "strtoul", "strtoll",
    "strtoull", "strtod", "strtof", "strtoimax", "strtoumax",
    "__isoc23_strtol", "__isoc23_strtoul", "__isoc23_strtoll",
    "__isoc23_strtoull",
    "strdup", "strndup", "xstrdup", "xstrndup", "xmemdup", "g_strdup",
    "g_strndup", "xmlStrdup", "xmlStrndup", "CRYPTO_strdup", "Curl_cstrdup",
    "malloc", "calloc", "realloc", "reallocarray", "xmalloc", "xcalloc",
    "xzalloc", "xrealloc", "xnrealloc", "xreallocarray", "ximalloc",
    "xirealloc", "xireallocarray", "ireallocarray", "rpl_realloc",
    "g_malloc", "g_malloc0", "g_realloc", "g_realloc_n", "g_try_malloc",
    "g_try_realloc", "xmlMalloc", "xmlMallocAtomic", "xmlRealloc",
    "CRYPTO_malloc", "CRYPTO_zalloc", "CRYPTO_realloc", "sqlite3_malloc",
    "sqlite3_malloc64", "sqlite3Malloc", "sqlite3_realloc",
    "sqlite3_realloc64", "Curl_cmalloc", "Curl_ccalloc", "Curl_crealloc",
    "Curl_saferealloc", "__builtin_alloca", "alloca",
  };
  // clang-format on
  return set.count(name) != 0;
}

/// The per-function part of perf_input_analysist: the provenance of each
/// variable of one function, as the join over its definitions.
class perf_function_inputt
{
public:
  perf_function_inputt(perf_input_analysist &analysis, const irep_idt &function)
    : analysis{analysis},
      function{function},
      goto_function{
        analysis.goto_model.goto_functions.function_map.at(function)}
  {
    const auto &parameters = goto_function.parameter_identifiers;
    for(std::size_t i = 0; i < parameters.size(); ++i)
    {
      if(!parameters[i].empty())
        parameter_index.emplace(parameters[i], i);
    }
    compute();
  }

  perf_provenancet evaluate(const exprt &expr)
  {
    return evaluate(expr, values);
  }

  /// The returned values.
  perf_provenancet return_value()
  {
    perf_provenancet result;
    for(const auto &instruction : goto_function.body.instructions)
    {
      if(instruction.is_set_return_value())
        result.join(evaluate(instruction.return_value()));
    }
    return result;
  }

  /// The contributions of this function to global variables.
  std::map<irep_idt, perf_provenancet> global_contributions;

private:
  perf_input_analysist &analysis;
  const irep_idt function;
  const goto_functiont &goto_function;
  std::map<irep_idt, std::size_t> parameter_index;
  std::map<irep_idt, perf_provenancet> values;

  bool is_local(const irep_idt &identifier) const
  {
    const symbolt *symbol = nullptr;
    return !analysis.ns.lookup(identifier, symbol) &&
           !symbol->is_static_lifetime && symbol->type.id() != ID_code;
  }

  /// Compute the fixpoint of the provenance of the variables.
  void compute();

  perf_provenancet
  value_of(const irep_idt &identifier, std::map<irep_idt, perf_provenancet> &v)
  {
    const auto parameter = parameter_index.find(identifier);
    perf_provenancet result;
    if(parameter != parameter_index.end())
      result = perf_provenancet::make_parameter(parameter->second);
    const auto entry = v.find(identifier);
    if(entry != v.end())
      result.join(entry->second);
    else if(parameter == parameter_index.end() && is_local(identifier))
    {
      const symbolt &symbol = analysis.ns.lookup(identifier);
      return perf_provenancet::make_small(
        "`" + id2string(symbol.base_name) + "` is not assigned");
    }
    return result;
  }

  /// \return the variable that a write to \p lhs (or through pointer \p lhs
  ///   if \p through_pointer) is attributed to
  static std::optional<irep_idt> written_variable(const exprt &lhs)
  {
    const exprt &root = perf_lhs_root(lhs);
    if(root.id() == ID_symbol)
      return to_symbol_expr(root).identifier();
    if(root.id() == ID_dereference)
      return perf_pointer_base(to_dereference_expr(root).pointer());
    return {};
  }

  perf_provenancet
  evaluate(const exprt &expr, std::map<irep_idt, perf_provenancet> &v);
  perf_provenancet call_result(
    goto_programt::const_targett call,
    std::map<irep_idt, perf_provenancet> &v);
  void call_writes(
    goto_programt::const_targett call,
    std::map<irep_idt, perf_provenancet> &v,
    bool &changed);
  bool assign_to(
    const irep_idt &identifier,
    const perf_provenancet &value,
    std::map<irep_idt, perf_provenancet> &v);
};

bool perf_function_inputt::assign_to(
  const irep_idt &identifier,
  const perf_provenancet &value,
  std::map<irep_idt, perf_provenancet> &v)
{
  const symbolt *symbol = nullptr;
  if(analysis.ns.lookup(identifier, symbol))
    return false;
  if(symbol->is_static_lifetime)
  {
    global_contributions[identifier].join(value);
    return false;
  }
  return v[identifier].join(value);
}

perf_provenancet perf_function_inputt::evaluate(
  const exprt &expr,
  std::map<irep_idt, perf_provenancet> &v)
{
  const exprt &e = skip_typecast(expr);
  if(e.is_constant() || e.id() == ID_sizeof)
    return perf_provenancet::make_small("constants");
  if(e.id() == ID_string_constant)
    return perf_provenancet::make_small("string literal");
  if(e.id() == ID_symbol)
  {
    const irep_idt &identifier = to_symbol_expr(e).identifier();
    const symbolt *symbol = nullptr;
    if(analysis.ns.lookup(identifier, symbol))
      return perf_provenancet::make_unknown("unknown symbol");
    if(symbol->type.id() == ID_code)
      return perf_provenancet::make_small("function");
    if(symbol->is_static_lifetime)
      return analysis.global(identifier);
    return value_of(identifier, v);
  }
  if(
    (e.id() == ID_mod || e.id() == ID_bitand) && e.operands().size() == 2 &&
    e.type().id() != ID_pointer)
  {
    for(const auto &op : e.operands())
    {
      const auto k = numeric_cast<mp_integer>(skip_typecast(op));
      if(k.has_value() && *k >= 0 && *k <= max_small_modulus)
      {
        return perf_provenancet::make_small(
          std::string{e.id() == ID_mod ? "modulo " : "masked with "} +
          integer2string(*k));
      }
    }
  }
  if(
    e.id() == ID_equal || e.id() == ID_notequal || e.id() == ID_lt ||
    e.id() == ID_le || e.id() == ID_gt || e.id() == ID_ge || e.id() == ID_and ||
    e.id() == ID_or || e.id() == ID_not)
  {
    return perf_provenancet::make_small("a truth value");
  }
  if(e.id() == ID_if)
  {
    perf_provenancet result = evaluate(to_if_expr(e).true_case(), v);
    result.join(evaluate(to_if_expr(e).false_case(), v));
    return result;
  }
  if(e.id() == ID_address_of)
  {
    const exprt &object = to_address_of_expr(e).object();
    const exprt &root = perf_lhs_root(object);
    if(root.id() == ID_string_constant)
      return perf_provenancet::make_small("string literal");
    if(root.id() == ID_symbol && root.type().id() == ID_code)
      return perf_provenancet::make_small("function");
    return evaluate(root, v);
  }
  if(e.id() == ID_index)
    return evaluate(to_index_expr(e).array(), v);
  if(e.id() == ID_member)
    return evaluate(to_member_expr(e).struct_op(), v);
  if(e.id() == ID_dereference)
    return evaluate(to_dereference_expr(e).pointer(), v);
  if(e.id() == ID_side_effect || e.id() == ID_nondet_symbol)
    return perf_provenancet::make_unknown("a non-deterministic value");
  perf_provenancet result;
  for(const auto &op : e.operands())
    result.join(evaluate(op, v));
  if(e.operands().empty())
    result.join(perf_provenancet::make_small("constants"));
  return result;
}

perf_provenancet perf_function_inputt::call_result(
  goto_programt::const_targett call,
  std::map<irep_idt, perf_provenancet> &v)
{
  const irep_idt name = perf_callee_name(call->call_function());
  const auto &arguments = call->call_arguments();
  const std::string text = "`" + id2string(name) + "`";
  if(name.empty())
    return perf_provenancet::make_unknown("result of a function pointer");
  if(input_functions().count(name) != 0)
    return perf_provenancet::make_input("result of " + text);
  if(name == "getenv" || name == "secure_getenv" || name == "g_getenv")
    return perf_provenancet::make_small("the environment");
  if(
    name == "getopt" || name == "getopt_long" || name == "getopt_long_only" ||
    name == "rpl_getopt" || name == "rpl_getopt_long")
  {
    return perf_provenancet::make_command_line(
      "the command line (result of `" + id2string(name) + "`)");
  }
  const auto function =
    analysis.goto_model.goto_functions.function_map.find(name);
  const bool has_body =
    function != analysis.goto_model.goto_functions.function_map.end() &&
    function->second.body_available();
  if(!has_body)
  {
    const auto effects = perf_library_effects(name);
    const perf_traversalt *traversal = perf_library_traversal(name);
    if(traversal != nullptr && traversal->comparison)
      return perf_provenancet::make_small("result of comparison " + text);
    if(
      traversal != nullptr || result_from_arguments(name) ||
      (effects.has_value() && effects->is_pure()) ||
      perf_library_accumulator(name) != nullptr)
    {
      perf_provenancet result;
      for(const auto &argument : arguments)
        result.join(evaluate(argument, v));
      return result;
    }
    return perf_provenancet::make_unknown("result of " + text);
  }
  // A function with a body: what it returns, with its parameters replaced by
  // the arguments.
  const perf_provenancet returned = analysis.return_value(name);
  perf_provenancet result = returned;
  result.parameters.clear();
  for(const auto p : returned.parameters)
  {
    if(p < arguments.size())
      result.join(evaluate(arguments[p], v));
    else
      result.join(perf_provenancet::make_unknown("a variadic argument"));
  }
  return result;
}

void perf_function_inputt::call_writes(
  goto_programt::const_targett call,
  std::map<irep_idt, perf_provenancet> &v,
  bool &changed)
{
  const irep_idt name = perf_callee_name(call->call_function());
  const auto &arguments = call->call_arguments();
  auto write = [&](std::size_t index, const perf_provenancet &value)
  {
    if(index >= arguments.size() || arguments[index].type().id() != ID_pointer)
      return;
    if(const auto target = perf_pointer_base(arguments[index]))
      changed |= assign_to(*target, value, v);
  };
  const auto input = input_functions().find(name);
  if(input != input_functions().end())
  {
    const perf_provenancet data =
      perf_provenancet::make_input("data read by `" + id2string(name) + "`");
    for(const auto index : input->second.written)
      write(index, data);
    if(input->second.written_from != 0)
    {
      for(std::size_t i = input->second.written_from; i < arguments.size(); ++i)
        write(i, data);
    }
    return;
  }
  const auto function =
    analysis.goto_model.goto_functions.function_map.find(name);
  const bool has_body =
    function != analysis.goto_model.goto_functions.function_map.end() &&
    function->second.body_available();
  const auto effects =
    has_body ? std::optional<perf_effectst>{} : perf_library_effects(name);
  if(effects.has_value())
  {
    // Copies and formatted output: the destination gets what the other
    // arguments hold.
    perf_provenancet sources;
    for(std::size_t i = 0; i < arguments.size(); ++i)
    {
      if(!effects->writes_argument(i))
        sources.join(evaluate(arguments[i], v));
    }
    for(std::size_t i = 0; i < arguments.size(); ++i)
    {
      if(effects->writes_argument(i))
        write(i, sources);
    }
    return;
  }
  // Functions with a body, or unknown: what they write through a pointer is
  // not known.
  const perf_provenancet written = perf_provenancet::make_unknown(
    name.empty() ? std::string{"data written by a function pointer"}
                 : "data written by `" + id2string(name) + "`");
  for(std::size_t i = 0; i < arguments.size(); ++i)
    write(i, written);
}

void perf_function_inputt::compute()
{
  std::map<irep_idt, perf_provenancet> &dest = values;
  // A few rounds suffice for the copies in typical functions; the join is
  // monotone, so more rounds only add dependencies through long chains.
  for(std::size_t round = 0; round < 8; ++round)
  {
    bool changed = false;
    forall_goto_program_instructions(t, goto_function.body)
    {
      if(t->is_assign())
      {
        if(const auto target = written_variable(t->assign_lhs()))
          changed |= assign_to(*target, evaluate(t->assign_rhs(), dest), dest);
      }
      else if(t->is_function_call())
      {
        if(t->call_lhs().is_not_nil())
        {
          if(const auto target = written_variable(t->call_lhs()))
            changed |= assign_to(*target, call_result(t, dest), dest);
        }
        call_writes(t, dest, changed);
      }
    }
    if(!changed)
      break;
  }
}

perf_input_analysist::perf_input_analysist(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const std::set<irep_idt> *exported)
  : goto_model{goto_model}, ns{ns}, exported{exported}
{
  std::function<void(const exprt &, bool)> address_taken_in =
    [&](const exprt &e, bool called)
  {
    if(e.id() == ID_symbol && e.type().id() == ID_code && !called)
      address_taken.insert(to_symbol_expr(e).identifier());
    for(const auto &op : e.operands())
      address_taken_in(op, false);
  };
  for(const auto &entry : goto_model.goto_functions.function_map)
  {
    if(entry.first == "main" && entry.second.body_available())
      has_main = true;
    if(entry.first == INITIALIZE_FUNCTION)
      continue;
    forall_goto_program_instructions(t, entry.second.body)
    {
      if(t->is_function_call())
      {
        const exprt &f = t->call_function();
        if(f.id() == ID_symbol)
          callers[to_symbol_expr(f).identifier()].emplace_back(entry.first, t);
        for(const auto &argument : t->call_arguments())
          address_taken_in(argument, false);
        if(t->call_lhs().is_not_nil())
        {
          const exprt &root = perf_lhs_root(t->call_lhs());
          if(root.id() == ID_symbol)
          {
            global_writes[to_symbol_expr(root).identifier()].emplace_back(
              entry.first, t);
          }
        }
        for(const auto &argument : t->call_arguments())
        {
          if(argument.type().id() != ID_pointer)
            continue;
          if(const auto base = perf_pointer_base(argument))
            global_writes[*base].emplace_back(entry.first, t);
        }
      }
      else if(t->is_assign())
      {
        address_taken_in(t->assign_rhs(), false);
        const exprt &root = perf_lhs_root(t->assign_lhs());
        if(root.id() == ID_symbol)
        {
          global_writes[to_symbol_expr(root).identifier()].emplace_back(
            entry.first, t);
        }
        else if(root.id() == ID_dereference)
        {
          if(
            const auto base =
              perf_pointer_base(to_dereference_expr(root).pointer()))
          {
            global_writes[*base].emplace_back(entry.first, t);
          }
        }
      }
    }
  }
  for(const auto &entry : ns.get_symbol_table().symbols)
  {
    if(entry.second.is_static_lifetime && entry.second.type.id() != ID_code)
      address_taken_in(entry.second.value, false);
  }
}

perf_input_analysist::~perf_input_analysist() = default;

perf_function_inputt &
perf_input_analysist::function_input(const irep_idt &function)
{
  auto entry = functions.find(function);
  if(entry == functions.end())
  {
    // Insert first: the computation may ask for other functions, and, in
    // cycles through return values or globals, for this one, which callers
    // detect with under_construction.
    entry = functions.emplace(function, nullptr).first;
    ++construction_depth;
    auto result = std::make_unique<perf_function_inputt>(*this, function);
    --construction_depth;
    entry = functions.find(function);
    entry->second = std::move(result);
  }
  INVARIANT(entry->second != nullptr, "function input is not under way");
  return *entry->second;
}

bool perf_input_analysist::under_construction(const irep_idt &function) const
{
  const auto entry = functions.find(function);
  return entry != functions.end() && entry->second == nullptr;
}

bool perf_input_analysist::available(const irep_idt &function) const
{
  const auto entry = functions.find(function);
  if(entry != functions.end())
    return entry->second != nullptr;
  return construction_depth < max_construction_depth;
}

perf_provenancet
perf_input_analysist::evaluate(const irep_idt &function, const exprt &expr)
{
  if(!available(function))
    return perf_provenancet::make_unknown("recursion");
  return function_input(function).evaluate(expr);
}

perf_provenancet perf_input_analysist::return_value(const irep_idt &function)
{
  const auto cached = returns.find(function);
  if(cached != returns.end())
    return cached->second;
  if(!available(function))
    return perf_provenancet::make_unknown("recursion");
  if(!returns_in_progress.insert(function).second)
    return perf_provenancet::make_unknown("recursion");
  const auto f = goto_model.goto_functions.function_map.find(function);
  perf_provenancet result;
  if(f == goto_model.goto_functions.function_map.end())
    result = perf_provenancet::make_unknown("no body");
  else
    result = function_input(function).return_value();
  returns_in_progress.erase(function);
  returns.emplace(function, result);
  return result;
}

perf_provenancet perf_input_analysist::global(const irep_idt &identifier)
{
  const auto cached = globals.find(identifier);
  if(cached != globals.end())
    return cached->second;
  if(!globals_in_progress.insert(identifier).second)
    return {};
  const symbolt *symbol = nullptr;
  perf_provenancet result;
  bool complete = true;
  if(ns.lookup(identifier, symbol))
    result = perf_provenancet::make_unknown("unknown symbol");
  else if(symbol->is_extern && symbol->value.is_nil())
  {
    result = perf_provenancet::make_unknown(
      "`" + id2string(symbol->base_name) + "`, defined elsewhere");
  }
  else
  {
    const std::string name = "`" + id2string(symbol->base_name) + "`";
    if(symbol->value.is_nil() || symbol->value.is_zero())
      result = perf_provenancet::make_small(name + " is zero-initialised");
    else
    {
      // The initialiser is constant (C requires it); a table of constants.
      result = perf_provenancet::make_small(
        symbol->type.id() == ID_array ? "constant table " + name
                                      : "initial value of " + name);
    }
    const auto writes = global_writes.find(identifier);
    if(writes != global_writes.end())
    {
      std::set<irep_idt> writers;
      for(const auto &w : writes->second)
        writers.insert(w.first);
      for(const auto &writer : writers)
      {
        // A writer whose facts are being computed (and that reads the
        // global) contributes later: the result is then not cached.
        if(!available(writer))
        {
          complete = false;
          if(!under_construction(writer))
            result.join(perf_provenancet::make_unknown("too deep"));
          continue;
        }
        perf_function_inputt &f = function_input(writer);
        const auto contribution = f.global_contributions.find(identifier);
        if(contribution != f.global_contributions.end())
          result.join(resolve(writer, contribution->second, 1));
      }
    }
  }
  globals_in_progress.erase(identifier);
  if(complete)
    globals.emplace(identifier, result);
  return result;
}

perf_provenancet perf_input_analysist::resolve(
  const irep_idt &function,
  const perf_provenancet &provenance)
{
  return resolve(function, provenance, 0);
}

perf_provenancet perf_input_analysist::resolve(
  const irep_idt &function,
  const perf_provenancet &provenance,
  std::size_t depth)
{
  perf_provenancet result = provenance;
  result.parameters.clear();
  for(const auto p : provenance.parameters)
    result.join(parameter(function, p, depth));
  return result;
}

perf_provenancet perf_input_analysist::parameter(
  const irep_idt &function,
  std::size_t index,
  std::size_t depth)
{
  const auto key = std::make_pair(function, index);
  const auto cached = parameters.find(key);
  if(cached != parameters.end())
    return cached->second;
  const auto f = goto_model.goto_functions.function_map.find(function);
  std::string name = "parameter " + std::to_string(index + 1);
  const symbolt *symbol = nullptr;
  if(
    f != goto_model.goto_functions.function_map.end() &&
    index < f->second.parameter_identifiers.size() &&
    !ns.lookup(f->second.parameter_identifiers[index], symbol))
  {
    name = "parameter `" + id2string(symbol->base_name) + "`";
  }
  const std::string of = name + " of `" + id2string(function) + "`";
  const symbolt *function_symbol = nullptr;
  const bool file_local =
    (!ns.lookup(function, function_symbol) && function_symbol->is_file_local) ||
    (exported != nullptr && exported->count(function) == 0);

  perf_provenancet result;
  if(function == "main")
    result =
      perf_provenancet::make_command_line("the command line (" + of + ")");
  else if(!file_local && !has_main)
    result = perf_provenancet::make_input(
      name + " of exported function `" + id2string(function) + "`");
  else if(depth >= max_caller_depth)
    return perf_provenancet::make_unknown(of + " (callers too deep)");
  else
  {
    // Insert a neutral value first: recursive calls see nothing new.
    parameters.emplace(key, perf_provenancet{});
    const auto calls = callers.find(function);
    if(calls == callers.end() || calls->second.empty())
    {
      result = perf_provenancet::make_unknown(
        address_taken.count(function) != 0
          ? of + ", which is called through function pointers"
          : of + ", which is not called in this model");
    }
    else
    {
      for(const auto &call : calls->second)
      {
        const auto &arguments = call.second->call_arguments();
        if(index >= arguments.size())
        {
          result.join(perf_provenancet::make_unknown("a missing argument"));
          continue;
        }
        result.join(resolve(
          call.first, evaluate(call.first, arguments[index]), depth + 1));
      }
      if(address_taken.count(function) != 0)
      {
        result.join(perf_provenancet::make_unknown(
          of + ", which is also called through function pointers"));
      }
    }
    parameters.erase(key);
  }
  if(depth == 0)
    parameters.emplace(key, result);
  return result;
}
