/// Python to GOTO converter — built-in function dispatch
/// (PLR §6.3.4). Handles the free-function builtins:
/// map, zip, filter, iter, next, len, int, float, bool,
/// print, input, hex, oct, bin, repr, ascii, hash, chr,
/// ord, complex, dict, set, list, reversed, enumerate,
/// sorted, sum, range, round, divmod, str, all, any,
/// hasattr, callable, type, isinstance, abs, min, max.
/// Extracted from python_converter_call.cpp per
/// doc/python-frontend-architecture.md.
/// Pure source-split — semantics are preserved.

#include <util/arith_tools.h>
#include <util/bitvector_expr.h>
#include <util/bitvector_types.h>
#include <util/c_types.h>
#include <util/config.h>
#include <util/cprover_prefix.h>
#include <util/expr_util.h>
#include <util/floatbv_expr.h>
#include <util/ieee_float.h>
#include <util/json.h>
#include <util/mathematical_expr.h>
#include <util/mathematical_types.h>
#include <util/mp_arith.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/replace_expr.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/std_types.h>
#include <util/string_constant.h>
#include <util/string_expr.h>
#include <util/symbol.h>

#include "python_complex_parser.h"
#include "python_converter.h"
#include "python_converter_helpers.h"
#include "python_types.h"
#include "python_value_type.h"

#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string>
#include <tuple>

namespace
{
/// Python's round() (library "Built-in Functions", float.__round__ and
/// int.__round__), evaluated exactly on the binary value of a double:
/// halfway cases go to the even neighbour.

mp_integer pow_int(const mp_integer &b, long e)
{
  mp_integer r = 1;
  for(long i = 0; i < e; ++i)
    r *= b;
  return r;
}

std::size_t bit_length(const mp_integer &x)
{
  return x == 0 ? 0 : integer2string(x < 0 ? -x : x, 2).size();
}

/// num / den rounded to an integer, ties to even (den > 0).
mp_integer round_half_even(const mp_integer &num, const mp_integer &den)
{
  const bool neg = num < 0;
  const mp_integer a = neg ? -num : num;
  mp_integer q = a / den;
  const mp_integer r = a - q * den;
  if(r * 2 > den || (r * 2 == den && q % 2 != 0))
    q += 1;
  return neg ? -q : q;
}

/// A finite double as m * 2^e, m an integer.
void double_parts(double x, mp_integer &m, long &e)
{
  int ex;
  const double f = std::frexp(x, &ex);
  m = mp_integer{static_cast<long long>(std::ldexp(f, 53))};
  e = ex - 53;
}

/// The double nearest to num / den (den > 0), ties to even; nullopt if it
/// overflows.
std::optional<double> rational_to_double(mp_integer num, const mp_integer &den)
{
  if(num == 0)
    return 0.0;
  const bool neg = num < 0;
  if(neg)
    num = -num;
  // 2^e <= num / den < 2^(e + 1)
  long e =
    static_cast<long>(bit_length(num)) - static_cast<long>(bit_length(den));
  auto below = [&](long k)
  { return k >= 0 ? num < den * pow_int(2, k) : num * pow_int(2, -k) < den; };
  if(below(e))
    --e;
  const long u = std::max(e - 52, -1074L);
  mp_integer n2 = num, d2 = den;
  if(u >= 0)
    d2 = den * pow_int(2, u);
  else
    n2 = num * pow_int(2, -u);
  const mp_integer q = round_half_even(n2, d2);
  if(static_cast<long>(bit_length(q)) + u > 1024)
    return std::nullopt;
  const double r =
    std::ldexp(static_cast<double>(q.to_long()), static_cast<int>(u));
  if(std::isinf(r))
    return std::nullopt;
  return neg ? -r : r;
}

/// round(x, n) of a finite double x (float.__round__ with ndigits): the
/// float nearest to the exact decimal rounding; nullopt if it overflows
/// (OverflowError).
std::optional<double> python_round_float(double x, long n)
{
  // CPython's NDIGITS_MAX and NDIGITS_MIN.
  if(n > 323)
    return x;
  if(n < -308 || x == 0.0)
    return 0.0 * x;
  mp_integer m;
  long e;
  double_parts(x, m, e);
  mp_integer num = m, den = 1;
  if(e >= 0)
    num *= pow_int(2, e);
  else
    den *= pow_int(2, -e);
  if(n >= 0)
    num *= pow_int(10, n);
  else
    den *= pow_int(10, -n);
  const mp_integer k = round_half_even(num, den);
  if(k == 0)
    return std::copysign(0.0, x);
  if(n >= 0)
    return rational_to_double(k, pow_int(10, n));
  return rational_to_double(k * pow_int(10, -n), 1);
}

/// round(x) of a finite double x: the nearest integer, ties to even.
mp_integer python_round_float_to_int(double x)
{
  mp_integer m;
  long e;
  double_parts(x, m, e);
  if(e >= 0)
    return m * pow_int(2, e);
  return round_half_even(m, pow_int(2, -e));
}

/// round(x, n) of an int x: x for n >= 0, else the nearest multiple of
/// 10^-n, ties to even.
mp_integer python_round_int(const mp_integer &x, long n)
{
  if(n >= 0)
    return x;
  if(n < -4000)
    return 0;
  const mp_integer q = pow_int(10, -n);
  return round_half_even(x, q) * q;
}
} // namespace

std::optional<symbol_exprt>
python_convertert::generator_cursor_for_arg(const jsont &arg_ast)
{
  if(!is_node_type(arg_ast, "Name"))
    return std::nullopt;
  irep_idt sid{qualify_name(json_string(json_member(arg_ast, "id")))};
  auto it = generator_cursors.find(sid);
  if(it == generator_cursors.end())
    return std::nullopt;
  const symbolt *cs = symbol_table.lookup(it->second);
  if(cs == nullptr)
    return std::nullopt;
  return cs->symbol_expr();
}

bool python_convertert::constant_list_orderable_conflict(const exprt &arg)
{
  // Resolve a Name bound to a known list literal to its stored struct, so
  // `xs = [..]; min(xs)` and `xs = a + [..]; min(xs)` are covered, not only a
  // direct `min([..])`.
  const exprt *lst = &arg;
  if(arg.id() == ID_symbol)
  {
    auto it = list_literals.find(to_symbol_expr(arg).get_identifier());
    if(it != list_literals.end())
      lst = &it->second;
  }
  if(!(is_python_list_type(lst->type()) && lst->id() == ID_struct))
    return false;
  // Decodes both literal shapes (bounded array literal and the
  // --python-smt-containers store-chain).
  auto elems = list_literal_leading(*lst);
  if(!elems.has_value())
    return false;
  int seen = 0;
  for(const auto &e : *elems)
  {
    const int c = orderable_category_of(e);
    if(c != 0)
      seen |= (1 << c);
  }
  // Two or more DISTINCT orderable categories present -> at least one element
  // pair is mutually incomparable (numeric vs str, int vs list, ...) -> the
  // comparison raises TypeError. (Same category, e.g. all numeric or all lists,
  // is fine; an Any/symbolic element is category 0 and never counted.)
  return (seen & (seen - 1)) != 0; // popcount(seen) >= 2
}

bool python_convertert::emit_range_arg_checks(
  const jsont &args_json,
  const exprt *step_value)
{
  std::size_t n_pos = 0;
  bool has_starred = false;
  if(args_json.is_array())
    for(const auto &a : as_array(args_json))
    {
      if(is_node_type(a, "Starred"))
        has_starred = true;
      else
        ++n_pos;
    }
  // PLR §6.10.2: range() takes 1..3 positional args.
  if(!has_starred && (n_pos == 0 || n_pos > 3))
  {
    emit_conditional_exception(true_exprt{}, "TypeError");
    return true;
  }
  // PLR: a zero step is a ValueError ("range() arg 3 must not be zero").
  // Unconditional for a literal 0; conditional on the zero path otherwise.
  if(step_value != nullptr)
    emit_conditional_exception(
      equal_exprt{*step_value, from_integer(0, step_value->type())},
      "ValueError");
  return false;
}

/// Parse \p text as CPython's int(text, base) does: surrounding
/// whitespace, an optional sign, for base 0 or a matching base a 0x/0o/0b
/// prefix, and digits separated by single underscores (base 0 rejects
/// leading zeros). Returns the value, an empty optional if CPython raises
/// ValueError, or nullopt if the text has characters (non-ASCII ones, or
/// the ASCII separators 0x1c to 0x1f) whose treatment is not modelled.
/// \param [out] over_digit_limit: set when the text is a valid literal of
///   more than 4300 digits in a base that is not a power of two, which
///   CPython rejects with its default sys.get_int_max_str_digits().
static std::optional<std::optional<mp_integer>> parse_python_int_literal(
  const std::string &text,
  int base,
  bool &over_digit_limit)
{
  over_digit_limit = false;
  const std::optional<mp_integer> invalid;
  for(char c : text)
  {
    const auto uc = static_cast<unsigned char>(c);
    if(uc >= 0x80 || (uc >= 0x1c && uc <= 0x1f))
      return std::nullopt;
  }
  if(base != 0 && (base < 2 || base > 36))
    return invalid;
  auto is_space = [](char c) { return c == ' ' || (c >= '\t' && c <= '\r'); };
  std::size_t a = 0, b = text.size();
  while(a < b && is_space(text[a]))
    ++a;
  while(b > a && is_space(text[b - 1]))
    --b;
  std::string body = text.substr(a, b - a);
  bool negative = false;
  if(!body.empty() && (body[0] == '+' || body[0] == '-'))
  {
    negative = body[0] == '-';
    body = body.substr(1);
  }
  auto prefix_base = [&]() -> int
  {
    if(body.size() < 2 || body[0] != '0')
      return 0;
    const char p = static_cast<char>(std::tolower(body[1]));
    return p == 'x' ? 16 : p == 'o' ? 8 : p == 'b' ? 2 : 0;
  };
  bool had_prefix = false;
  const int pb = prefix_base();
  if(pb != 0 && (base == 0 || base == pb))
  {
    base = pb;
    body = body.substr(2);
    had_prefix = true;
  }
  const bool base_zero_decimal = base == 0;
  if(base == 0)
    base = 10;
  // one underscore may follow a prefix
  if(had_prefix && !body.empty() && body[0] == '_')
    body = body.substr(1);
  if(body.empty() || body.front() == '_' || body.back() == '_')
    return invalid;
  mp_integer value = 0;
  bool previous_underscore = false;
  std::size_t digits = 0;
  for(char c : body)
  {
    if(c == '_')
    {
      if(previous_underscore)
        return invalid;
      previous_underscore = true;
      continue;
    }
    previous_underscore = false;
    int digit;
    if(c >= '0' && c <= '9')
      digit = c - '0';
    else if(std::isalpha(static_cast<unsigned char>(c)))
      digit = std::tolower(static_cast<unsigned char>(c)) - 'a' + 10;
    else
      return invalid;
    if(digit >= base)
      return invalid;
    value = value * base + digit;
    ++digits;
  }
  // base 0 without a prefix: no leading zeros unless the value is 0
  if(base_zero_decimal && !had_prefix && body[0] == '0' && value != 0)
    return invalid;
  const bool power_of_two = (base & (base - 1)) == 0;
  over_digit_limit = !power_of_two && digits > 4300;
  return std::optional<mp_integer>{negative ? -value : value};
}

/// The text of a CPython float() argument in the form strtod reads: without
/// surrounding whitespace and without the underscores CPython allows between
/// digits. Returns "" for text CPython rejects although strtod may accept it
/// (hexadecimal, "nan(...)", misplaced underscores), and nullopt for text with
/// characters (non-ASCII ones, or the ASCII separators 0x1c to 0x1f) whose
/// treatment is not modelled.
static std::optional<std::string>
python_float_literal_text(const std::string &text)
{
  for(char c : text)
  {
    const auto uc = static_cast<unsigned char>(c);
    if(uc >= 0x80 || (uc >= 0x1c && uc <= 0x1f))
      return std::nullopt;
  }
  auto is_space = [](char c) { return c == ' ' || (c >= '\t' && c <= '\r'); };
  std::size_t a = 0, b = text.size();
  while(a < b && is_space(text[a]))
    ++a;
  while(b > a && is_space(text[b - 1]))
    --b;
  std::string result;
  for(std::size_t i = a; i < b; ++i)
  {
    const char c = text[i];
    if(c == 'x' || c == 'X' || c == '(' || is_space(c))
      return std::string{};
    if(c == '_')
    {
      auto digit = [&](std::size_t j)
      {
        return j >= a && j < b &&
               std::isdigit(static_cast<unsigned char>(text[j]));
      };
      if(!digit(i - 1) || !digit(i + 1))
        return std::string{};
      continue;
    }
    result += c;
  }
  return result;
}

std::optional<exprt> python_convertert::try_builtin_call(
  const jsont &expr,
  const std::string &func_name,
  const jsont &args)
{
  // PLR 3.2: a frozenset has the elements set() gives; the converter holds
  // it as a set, of the kind frozenset (known_container_kind)
  if(func_name == "frozenset")
  {
    auto r = try_builtin_call(expr, "set", args);
    if(r.has_value())
      r->set("#python_frozenset", true);
    return r;
  }
  if(auto r = tagged_builtin_dispatch(expr, func_name, args))
    return r;
  return try_builtin_call_impl(expr, func_name, args);
}

std::optional<exprt> python_convertert::tagged_builtin_dispatch(
  const jsont &expr,
  const std::string &func_name,
  const jsont &args)
{
  // PLR 6.1, builtins: a builtin's result depends on the runtime types of
  // its arguments. For a runtime-typed (python_value) argument the lowering
  // of each builtin below read one payload or gave up (round of a tagged
  // float was some int, round(v, 1) some float; pow and repr likewise).
  // Lower the call once per runtime type the argument may have (int, bool,
  // float, str), with the argument's value of that type, and select the
  // result by the tag; each lowering's checks only on its own view. Any
  // other runtime type: the call as before, with the tagged argument.
  static const std::set<std::string> dispatched = {
    "round", "repr", "hex", "oct", "bin", "chr", "format"};
  if(
    dispatched.count(func_name) == 0 || !args.is_array() ||
    as_array(args).empty() || tagged_dispatch_active.count(&expr) != 0 ||
    !json_member(expr, "keywords").is_array() ||
    !as_array(json_member(expr, "keywords")).empty())
    return std::nullopt;
  std::vector<const jsont *> nodes;
  for(const auto &a : as_array(args))
  {
    if(is_node_type(a, "Starred"))
      return std::nullopt;
    nodes.push_back(&a);
  }
  // Each argument converted once (PLR 6.3.4), bound to a temporary when
  // it has a side effect, and reused by every lowering.
  std::vector<exprt> vals;
  bool any_tagged = false;
  for(const jsont *n : nodes)
  {
    exprt v = convert_expression(*n);
    if(v.is_nil())
      return std::nullopt;
    if(has_subexpr(v, ID_side_effect))
    {
      static unsigned ctr = 0;
      const std::string nm = "__builtin_arg_" + std::to_string(ctr++);
      const irep_idt id{qualify_name(nm)};
      symbolt ts{id, v.type(), "python"};
      ts.base_name = nm;
      ts.is_lvalue = true;
      ts.is_state_var = true;
      ts.is_static_lifetime = current_function.empty();
      symbol_table.add(ts);
      const symbol_exprt t = symbol_table.lookup_ref(id).symbol_expr();
      pending_checks.push_back(code_frontend_assignt{t, v});
      v = t;
    }
    any_tagged = any_tagged || is_python_value_type(v.type());
    vals.push_back(std::move(v));
  }
  struct guardt
  {
    const std::set<const jsont *> &active;
    std::map<const jsont *, exprt> &pre;
    const jsont *e;
    std::vector<const jsont *> ns;
    ~guardt()
    {
      for(const jsont *n : ns)
        pre.erase(n);
    }
  };
  tagged_dispatch_active.insert(&expr);
  guardt g{tagged_dispatch_active, preconverted_values, &expr, nodes};
  struct active_resett
  {
    std::set<const jsont *> &s;
    const jsont *e;
    ~active_resett()
    {
      s.erase(e);
    }
  } reset{tagged_dispatch_active, &expr};
  auto lower = [&](const std::vector<exprt> &as) -> std::optional<exprt>
  {
    for(std::size_t i = 0; i < nodes.size(); ++i)
      preconverted_values[nodes[i]] = as[i];
    return try_builtin_call_impl(expr, func_name, args);
  };
  if(!any_tagged)
    return lower(vals);
  // The views of a tagged argument: (condition, value of that type).
  struct viewt
  {
    exprt cond;
    exprt value;
  };
  // The runtime types each builtin accepts (another type falls into the
  // lowering with the tagged argument, below).
  const bool ints_only = func_name == "hex" || func_name == "oct" ||
                         func_name == "bin" || func_name == "chr";
  const bool numbers_only = func_name == "round";
  auto views_of = [&](const exprt &v) -> std::vector<viewt>
  {
    if(!is_python_value_type(v.type()))
      return {{true_exprt{}, v}};
    std::vector<viewt> vs{
      {python_value_is(v, python_type_tagt::INT),
       typecast_exprt::conditional_cast(
         python_value_int(v), python_int_type())},
      // A bool is the int 0 or 1 for the numeric builtins (hex(True) is
      // "0x1"), itself for the others (repr(True) is "True").
      {python_value_is(v, python_type_tagt::BOOL),
       ints_only || numbers_only
         ? exprt{typecast_exprt{
             notequal_exprt{
               python_value_bool(v),
               from_integer(0, python_value_bool(v).type())},
             python_int_type()}}
         : exprt{typecast_exprt{python_value_bool(v), bool_typet{}}}}};
    if(!ints_only)
      vs.push_back(
        {python_value_is(v, python_type_tagt::FLOAT), python_value_float(v)});
    if(!ints_only && !numbers_only)
      vs.push_back(
        {python_value_is(v, python_type_tagt::STR), python_value_str(v)});
    return vs;
  };
  // Combinations of the arguments' views (at most two tagged arguments).
  std::vector<std::vector<viewt>> per_arg;
  std::size_t combos = 1;
  for(const auto &v : vals)
  {
    per_arg.push_back(views_of(v));
    combos *= per_arg.back().size();
  }
  if(combos > 16)
    return std::nullopt;
  std::vector<std::pair<exprt, exprt>> results;
  exprt any_view = false_exprt{};
  for(std::size_t c = 0; c < combos; ++c)
  {
    std::vector<exprt> as;
    exprt cond = true_exprt{};
    std::size_t k = c;
    for(const auto &pa : per_arg)
    {
      const viewt &w = pa[k % pa.size()];
      k /= pa.size();
      as.push_back(w.value);
      cond = cond.is_true() ? w.cond : exprt{and_exprt{cond, w.cond}};
    }
    const std::size_t before = pending_checks.size();
    auto r = lower(as);
    if(!r.has_value() || r->is_nil())
    {
      pending_checks.erase(
        pending_checks.begin() + before, pending_checks.end());
      return std::nullopt;
    }
    guard_pending_checks(before, cond);
    results.emplace_back(cond, *r);
    any_view = any_view.is_false() ? cond : exprt{or_exprt{any_view, cond}};
  }
  // Other runtime types: the lowering with the tagged arguments.
  {
    const std::size_t before = pending_checks.size();
    auto r = lower(vals);
    if(!r.has_value() || r->is_nil())
    {
      pending_checks.erase(
        pending_checks.begin() + before, pending_checks.end());
      return std::nullopt;
    }
    guard_pending_checks(before, not_exprt{any_view});
    results.emplace_back(true_exprt{}, *r);
  }
  bool same = true;
  for(const auto &r : results)
    same = same && r.second.type() == results.front().second.type();
  exprt out = results.back().second;
  if(!same)
    out = wrap_value(out);
  for(std::size_t i = results.size() - 1; i-- > 0;)
  {
    exprt v = results[i].second;
    if(!same)
      v = wrap_value(v);
    out = if_exprt{
      simplify_expr(results[i].first, namespacet{symbol_table}), v, out};
  }
  return out;
}

std::optional<exprt> python_convertert::try_builtin_call_impl(
  const jsont &expr,
  const std::string &func_name,
  const jsont &args)
{
  // A builtin called with too few or too many positional arguments raises
  // TypeError.
  if(args.is_array())
  {
    static const std::map<std::string, std::pair<std::size_t, std::size_t>>
      arity = {
        {"abs", {1, 1}},        {"all", {1, 1}},        {"any", {1, 1}},
        {"ascii", {1, 1}},      {"bin", {1, 1}},        {"bool", {0, 1}},
        {"callable", {1, 1}},   {"chr", {1, 1}},        {"divmod", {2, 2}},
        {"enumerate", {1, 2}},  {"float", {0, 1}},      {"hash", {1, 1}},
        {"hex", {1, 1}},        {"id", {1, 1}},         {"int", {0, 2}},
        {"isinstance", {2, 2}}, {"issubclass", {2, 2}}, {"iter", {1, 2}},
        {"len", {1, 1}},        {"list", {0, 1}},       {"tuple", {0, 1}},
        {"set", {0, 1}},        {"frozenset", {0, 1}},  {"dict", {0, 1}},
        {"next", {1, 2}},       {"oct", {1, 1}},        {"ord", {1, 1}},
        {"pow", {2, 3}},        {"repr", {1, 1}},       {"reversed", {1, 1}},
        {"round", {1, 2}},      {"sorted", {1, 1}},     {"sum", {1, 2}},
        {"range", {1, 3}},      {"format", {1, 2}},     {"getattr", {2, 3}},
        {"setattr", {3, 3}},    {"hasattr", {2, 2}},    {"delattr", {2, 2}},
        {"filter", {2, 2}},     {"min", {1, SIZE_MAX}}, {"max", {1, SIZE_MAX}},
        {"map", {2, SIZE_MAX}}};
    const auto a = arity.find(func_name);
    if(a != arity.end())
    {
      bool starred = false;
      for(const auto &x : as_array(args))
        starred = starred || is_node_type(x, "Starred");
      const jsont &kws = json_member(expr, "keywords");
      const bool keywords = kws.is_array() && !as_array(kws).empty();
      const std::size_t n = as_array(args).size();
      if(
        !starred &&
        (n > a->second.second || (!keywords && n < a->second.first)))
        emit_conditional_exception(true_exprt{}, "TypeError");
    }
  }
  // A builtin that iterates over an argument raises TypeError for one that
  // is not iterable (a number, a bool, None or a complex). The argument is
  // converted once here, and the handlers below reuse the conversion.
  std::optional<evaluate_argumentst> evaluated;
  if(args.is_array() && !as_array(args).empty())
  {
    static const std::set<std::string> first_iterated = {
      "list",
      "tuple",
      "set",
      "frozenset",
      "dict",
      "iter",
      "sorted",
      "sum",
      "enumerate",
      "any",
      "all",
      "reversed"};
    std::vector<const jsont *> iterated;
    const auto &a = as_array(args);
    if(first_iterated.count(func_name))
      iterated.push_back(&*a.begin());
    else if(func_name == "zip")
      for(const auto &x : a)
        iterated.push_back(&x);
    else if((func_name == "min" || func_name == "max") && a.size() == 1)
      iterated.push_back(&*a.begin());
    else if((func_name == "map" || func_name == "filter") && a.size() >= 2)
      for(auto it = std::next(a.begin()); it != a.end(); ++it)
        iterated.push_back(&*it);
    // Comprehensions are iterable, and converted in their own context.
    iterated.erase(
      std::remove_if(
        iterated.begin(),
        iterated.end(),
        [&](const jsont *x)
        {
          return is_node_type(*x, "GeneratorExp") ||
                 is_node_type(*x, "ListComp") || is_node_type(*x, "SetComp") ||
                 is_node_type(*x, "DictComp") || is_node_type(*x, "Starred");
        }),
      iterated.end());
    if(!iterated.empty())
    {
      evaluated.emplace(evaluated_arguments, iterated);
      for(const jsont *x : iterated)
      {
        const exprt v = convert_expression(*x);
        const irep_idt &id = v.type().id();
        const bool not_iterable =
          id == ID_signedbv || id == ID_unsignedbv || id == ID_floatbv ||
          id == ID_bool || id == ID_c_bool || id == ID_integer ||
          is_python_none(v, symbol_table) ||
          (id == ID_struct &&
           to_struct_type(v.type()).get_tag() == "python_complex");
        if(not_iterable)
          emit_conditional_exception(true_exprt{}, "TypeError");

        // the types of the elements, of a list or a tuple
        std::vector<typet> elements;
        if(is_python_list_type(v.type()) && v.type().id() == ID_struct)
        {
          const auto &comps = to_struct_type(v.type()).components();
          if(comps.size() >= 2 && comps[1].type().id() == ID_array)
            elements.push_back(to_array_type(comps[1].type()).element_type());
        }
        else if(is_python_tuple_type(v.type()) && v.type().id() == ID_struct)
          for(const auto &c : to_struct_type(v.type()).components())
            elements.push_back(c.type());
        // set and frozenset hash their elements; dict takes pairs
        if(func_name == "set" || func_name == "frozenset")
        {
          for(const auto &t : elements)
            if(is_unhashable_type(t))
              emit_conditional_exception(true_exprt{}, "TypeError");
          // A list of tagged values: each element by its runtime type.
          if(
            is_python_list_type(v.type()) && v.type().id() == ID_struct &&
            elements.size() == 1 && is_python_value_type(elements.front()) &&
            !has_subexpr(v, ID_side_effect))
          {
            const auto &data_t =
              to_array_type(to_struct_type(v.type()).components()[1].type());
            const auto cap = numeric_cast<std::size_t>(data_t.size());
            exprt::operandst any;
            for(std::size_t i = 0; cap.has_value() && i < *cap; ++i)
            {
              exprt el = index_exprt{
                member_exprt{v, "data", data_t},
                from_integer(i, signedbv_typet{64})};
              const exprt c = unhashable_condition(el);
              if(!c.is_false())
                any.push_back(and_exprt{
                  binary_relation_exprt{
                    from_integer(i, signedbv_typet{64}),
                    ID_lt,
                    member_exprt{v, "length", signedbv_typet{64}}},
                  c});
            }
            if(!any.empty())
              emit_conditional_exception(disjunction(any), "TypeError");
          }
        }
        else if(func_name == "dict" && x == &*a.begin())
        {
          for(const auto &t : elements)
          {
            const irep_idt &eid = t.id();
            if(
              eid == ID_signedbv || eid == ID_unsignedbv || eid == ID_floatbv ||
              eid == ID_bool || eid == ID_c_bool || eid == ID_integer)
              emit_conditional_exception(true_exprt{}, "TypeError");
            else if(
              is_python_tuple_type(t) && t.id() == ID_struct &&
              to_struct_type(t).components().size() != 2)
              emit_conditional_exception(true_exprt{}, "ValueError");
          }
        }
        // One view of the argument for the handlers below (a list), where
        // a handler reads only lists: a tuple, and a tagged list or tuple.
        if(auto view = iterable_view(v, func_name))
          evaluated_arguments[x] = *view;
      }
    }
  }
  // map(f, xs) and filter(f, xs) of a function without effects (a pure
  // built-in, a lambda calling none, None for filter) and one iterable:
  // the list comprehensions `[f(x) for x in xs]` and `[x for x in xs if
  // f(x)]` (the eager list a consumer gets; laziness is not observable
  // without effects)
  if(
    (func_name == "map" || func_name == "filter") && args.is_array() &&
    as_array(args).size() == 2 &&
    (!json_member(expr, "keywords").is_array() ||
     as_array(json_member(expr, "keywords")).empty()))
  {
    static const std::set<std::string> pure_callables = {
      "str",  "int",    "float", "bool",      "abs", "len",   "repr",
      "ord",  "chr",    "hex",   "oct",       "bin", "round", "tuple",
      "list", "sorted", "set",   "frozenset", "sum", "min",   "max"};
    const jsont &fn = *as_array(args).begin();
    const jsont &src = *std::next(as_array(args).begin());
    bool pure = false;
    bool none_filter = false;
    if(is_node_type(fn, "Name"))
    {
      const std::string n = json_string(json_member(fn, "id"));
      pure = pure_callables.count(n) != 0 &&
             symbol_table.lookup(irep_idt{"python::" + n}) == nullptr;
    }
    else if(is_node_type(fn, "Lambda"))
    {
      const jsont &la = json_member(json_member(fn, "args"), "args");
      pure = la.is_array() && as_array(la).size() == 1 &&
             !has_effectful_call(json_member(fn, "body"));
      for(const char *k : {"posonlyargs", "kwonlyargs", "defaults"})
      {
        const jsont &x = json_member(json_member(fn, "args"), k);
        pure = pure && (!x.is_array() || as_array(x).empty());
      }
      pure = pure && json_member(json_member(fn, "args"), "vararg").is_null() &&
             json_member(json_member(fn, "args"), "kwarg").is_null();
    }
    else if(
      func_name == "filter" && is_node_type(fn, "Constant") &&
      json_member(fn, "value").is_null())
      pure = none_filter = true;
    if(pure && !is_node_type(src, "Starred"))
    {
      static unsigned map_var = 0;
      const std::string var = "__mapped_" + std::to_string(map_var++);
      auto located = [&](json_objectt n)
      {
        for(const char *k :
            {"lineno", "col_offset", "end_lineno", "end_col_offset"})
          if(!json_member(expr, k).is_null())
            n[k] = json_member(expr, k);
        return n;
      };
      auto name = [&](const char *ctx)
      {
        json_objectt n;
        n["_type"] = json_stringt("Name");
        n["id"] = json_stringt(var);
        json_objectt c;
        c["_type"] = json_stringt(ctx);
        n["ctx"] = c;
        return located(n);
      };
      json_objectt applied;
      if(!none_filter)
      {
        applied["_type"] = json_stringt("Call");
        applied["func"] = fn;
        json_arrayt as;
        as.push_back(name("Load"));
        applied["args"] = as;
        applied["keywords"] = json_arrayt{};
        applied = located(applied);
      }
      json_objectt gen;
      gen["_type"] = json_stringt("comprehension");
      gen["target"] = name("Store");
      gen["iter"] = src;
      json_arrayt ifs;
      if(func_name == "filter")
        ifs.push_back(none_filter ? jsont{name("Load")} : jsont{applied});
      gen["ifs"] = ifs;
      gen["is_async"] = json_numbert("0");
      json_objectt comp;
      comp["_type"] = json_stringt("ListComp");
      comp["elt"] = func_name == "map" ? jsont{applied} : jsont{name("Load")};
      json_arrayt gens;
      gens.push_back(gen);
      comp["generators"] = gens;
      synthetic_nodes.push_back(located(comp));
      exprt out = convert_expression(synthetic_nodes.back());
      if(out.is_not_nil())
        return out;
    }
  }
  if(func_name == "map")
  {
    if(args.is_array() && as_array(args).size() >= 2)
    {
      auto it = as_array(args).begin();
      exprt func_arg = convert_expression(*it);
      ++it;
      exprt list_arg = convert_expression(*it);
      if(
        is_python_list_type(list_arg.type()) && func_arg.id() == ID_symbol &&
        func_arg.type().id() == ID_code)
      {
        // Unroll: result[i] = func(input[i]) for i in 0..length
        const auto &list_st = to_struct_type(list_arg.type());
        const auto &data_type = to_array_type(list_st.components()[1].type());
        const code_typet &ft = to_code_type(func_arg.type());
        typet ret_type = ft.return_type();
        typet result_list_type = python_list_type(ret_type);

        static unsigned map_ctr = 0;
        std::string tn = "__map_" + std::to_string(map_ctr++);
        std::string tq = qualify_name(tn);
        irep_idt ti{tq};
        if(symbol_table.lookup(ti) == nullptr)
        {
          symbolt ts{ti, result_list_type, "python"};
          ts.base_name = tn;
          ts.is_lvalue = true;
          ts.is_state_var = true;
          symbol_table.add(ts);
        }
        symbol_exprt tmp = symbol_table.lookup_ref(ti).symbol_expr();
        member_exprt src_data{list_arg, "data", data_type};
        member_exprt src_len{list_arg, "length", signedbv_typet{64}};
        const auto &res_data_type = to_array_type(
          to_struct_type(result_list_type).components()[1].type());
        member_exprt dst_data{tmp, "data", res_data_type};

        // PLR §6.1: initialise the result list to all zeros first
        // so out-of-range slots (>= src_len) compare equal to a
        // literal list with trailing zeros (`squared == [1, 4, 9,
        // 16, 25]`). Without this, the per-iteration guarded
        // assigns leave [src_len..MAX) at nondet, breaking
        // struct-equality assertions.
        pending_checks.push_back(
          code_frontend_assignt{tmp, safe_zero(result_list_type)});

        pending_checks.push_back(code_frontend_assignt{
          member_exprt{tmp, "length", signedbv_typet{64}}, src_len});

        for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
        {
          exprt idx = from_integer(i, signedbv_typet{64});
          exprt guard = binary_relation_exprt{idx, ID_lt, src_len};
          exprt elem = index_exprt{src_data, idx};
          if(elem.type() != ft.parameters()[0].type())
            elem = safe_typecast(elem, ft.parameters()[0].type());
          side_effect_expr_function_callt call{
            func_arg, {elem}, ret_type, get_location(expr)};
          pending_checks.push_back(code_ifthenelset{
            guard, code_frontend_assignt{index_exprt{dst_data, idx}, call}});
        }
        return std::move(tmp);
      }
    }
    // (the results of a callable the model does not apply: values of any
    // type; a list of the iterable's element type claimed `map(str, [1])`
    // gave ints)
    return side_effect_expr_nondett{
      python_list_type(python_value_type()), get_location(expr)};
  }
  // PLib builtins: zip(*iterables)
  else if(func_name == "zip")
  {
    // PLR §6.2.5: zip(a, b) yields tuples (a[i], b[i]) up to the SHORTER input.
    // Materialise the common two-list case precisely (a list of python_tuple
    // (_0=a[i], _1=b[i]), length = min(len(a), len(b))); reuse the enumerate
    // list-of-tuples shape. Other arities / non-list args -> nondet fallback.
    if(args.is_array() && as_array(args).size() == 2)
    {
      auto it = as_array(args).begin();
      exprt la = convert_expression(*it);
      ++it;
      exprt lb = convert_expression(*it);
      if(
        !la.is_nil() && !lb.is_nil() && is_python_list_type(la.type()) &&
        is_python_list_type(lb.type()))
      {
        const auto &sta = to_struct_type(la.type());
        const auto &stb = to_struct_type(lb.type());
        const auto &da_t = to_array_type(sta.components()[1].type());
        const auto &db_t = to_array_type(stb.components()[1].type());
        const typet ea = da_t.element_type();
        const typet eb = db_t.element_type();
        member_exprt len_a{la, "length", signedbv_typet{64}};
        member_exprt len_b{lb, "length", signedbv_typet{64}};
        member_exprt data_a{la, "data", da_t};
        member_exprt data_b{lb, "data", db_t};
        struct_typet::componentst comps;
        comps.push_back(struct_typet::componentt{"_0", ea});
        comps.push_back(struct_typet::componentt{"_1", eb});
        struct_typet tuple_type{comps};
        tuple_type.set_tag("python_tuple");
        struct_typet result_list_type = python_list_type(tuple_type);
        const auto &res_data_t =
          to_array_type(result_list_type.components()[1].type());
        exprt::operandst elems;
        for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
        {
          exprt idx = from_integer(i, signedbv_typet{64});
          elems.push_back(struct_exprt{
            {index_exprt{data_a, idx}, index_exprt{data_b, idx}}, tuple_type});
        }
        // length = min(len(a), len(b))
        exprt zip_len =
          if_exprt{binary_relation_exprt{len_a, ID_lt, len_b}, len_a, len_b};
        return struct_exprt{
          {zip_len, build_list_data(std::move(elems), res_data_t)},
          result_list_type};
      }
    }
    // Return nondet list of tuples (other arities / non-list iterables).
    return side_effect_expr_nondett{
      python_list_type(python_int_type()), get_location(expr)};
  }
  // PLib builtins: filter(func, iterable)
  else if(func_name == "filter")
  {
    if(args.is_array() && as_array(args).size() >= 2)
    {
      auto it = as_array(args).begin();
      exprt func_arg = convert_expression(*it);
      ++it;
      exprt list_arg = convert_expression(*it);
      if(
        is_python_list_type(list_arg.type()) && func_arg.id() == ID_symbol &&
        func_arg.type().id() == ID_code)
      {
        const auto &list_st = to_struct_type(list_arg.type());
        const auto &data_type = to_array_type(list_st.components()[1].type());
        const code_typet &ft = to_code_type(func_arg.type());
        typet result_list_type = list_arg.type();
        member_exprt src_data{list_arg, "data", data_type};
        member_exprt src_len{list_arg, "length", signedbv_typet{64}};

        static unsigned filter_ctr = 0;
        std::string tn = "__filter_" + std::to_string(filter_ctr++);
        std::string tq = qualify_name(tn);
        irep_idt ti{tq};
        if(symbol_table.lookup(ti) == nullptr)
        {
          symbolt ts{ti, result_list_type, "python"};
          ts.base_name = tn;
          ts.is_lvalue = true;
          ts.is_state_var = true;
          symbol_table.add(ts);
        }
        symbol_exprt tmp = symbol_table.lookup_ref(ti).symbol_expr();
        const auto &res_data_type = to_array_type(
          to_struct_type(result_list_type).components()[1].type());
        member_exprt dst_data{tmp, "data", res_data_type};

        // Counter for result length
        std::string cn = tn + "_len";
        std::string cq = qualify_name(cn);
        irep_idt ci{cq};
        if(symbol_table.lookup(ci) == nullptr)
        {
          // i64: structural metadata (a filtered-copy counter assigned
          // into the length member; see python_list_type's invariant).
          symbolt cs{ci, signedbv_typet{64}, "python"};
          cs.base_name = cn;
          cs.is_lvalue = true;
          cs.is_state_var = true;
          symbol_table.add(cs);
        }
        symbol_exprt cnt = symbol_table.lookup_ref(ci).symbol_expr();
        pending_checks.push_back(
          code_frontend_assignt{cnt, from_integer(0, signedbv_typet{64})});

        for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
        {
          exprt idx = from_integer(i, signedbv_typet{64});
          exprt guard = binary_relation_exprt{idx, ID_lt, src_len};
          exprt elem = index_exprt{src_data, idx};
          if(elem.type() != ft.parameters()[0].type())
            elem = safe_typecast(elem, ft.parameters()[0].type());
          side_effect_expr_function_callt call{
            func_arg, {elem}, ft.return_type(), get_location(expr)};
          // If filter returns truthy, add to result
          exprt truthy = safe_typecast(call, bool_typet{});
          exprt include = and_exprt{guard, truthy};
          pending_checks.push_back(code_ifthenelset{
            include,
            code_blockt{
              {code_frontend_assignt{index_exprt{dst_data, cnt}, elem},
               code_frontend_assignt{
                 cnt, plus_exprt{cnt, from_integer(1, signedbv_typet{64})}}}}});
        }
        pending_checks.push_back(code_frontend_assignt{
          member_exprt{tmp, "length", signedbv_typet{64}}, cnt});
        return std::move(tmp);
      }
      if(is_python_list_type(list_arg.type()))
        return side_effect_expr_nondett{list_arg.type(), get_location(expr)};
    }
    return side_effect_expr_nondett{
      python_list_type(python_int_type()), get_location(expr)};
  }
  // iter(x) returns x (for lists, iteration is by index)
  // next(it) returns first element (simplified model)
  else if(func_name == "iter")
  {
    if(args.is_array() && !as_array(args).empty())
    {
      // PLR §6.10: 'TypeError: 'NoneType' object is not
      // iterable'. iter(None) raises TypeError. Mirrors the
      // None-callable / None-subscript / len(None) shape.
      exprt arg = convert_expression(*as_array(args).begin());
      if(!arg.is_nil() && is_python_none(arg, symbol_table))
      {
        pending_checks.push_back(raise_if(true_exprt{}, "TypeError"));
        return side_effect_expr_nondett{
          python_value_type(), get_location(expr)};
      }
      return arg;
    }
    return side_effect_expr_nondett{python_int_type(), get_location(expr)};
  }
  else if(func_name == "__cbmc_generator_bound")
  {
    // The model of an infinite iterator (library) ends at its bound: a
    // consumer asking for more reaches the model bound. Deferred with the
    // generator's end when the call defers it (see generator_endt), else
    // reported here.
    const source_locationt loc = get_location(expr);
    code_blockt report;
    {
      source_locationt aloc = loc;
      aloc.set_property_class("python-model-bound");
      aloc.set_comment(
        "infinite iterator exhausted at its model bound (verifier model "
        "bound)");
      code_assertt a{false_exprt{}};
      a.add_source_location() = aloc;
      report.add(std::move(a));
      code_assumet c{false_exprt{}};
      c.add_source_location() = loc;
      report.add(std::move(c));
    }
    if(!current_generator_defer.empty())
    {
      const generator_endt e = generator_function_end(current_function);
      pending_checks.push_back(code_ifthenelset{
        symbol_table.lookup_ref(current_generator_defer).symbol_expr(),
        code_frontend_assignt{
          symbol_table.lookup_ref(e.bound).symbol_expr(), true_exprt{}},
        std::move(report)});
    }
    else
      pending_checks.push_back(std::move(report));
    return python_none_value();
  }
  else if(func_name == "next")
  {
    if(args.is_array() && !as_array(args).empty())
    {
      const jsont &arg_ast = *as_array(args).begin();
      exprt arg = convert_expression(arg_ast);
      // PLR §6.10: 'TypeError: 'NoneType' object is not an
      // iterator'. next(None) raises TypeError. Same shape as
      // iter(None) above.
      if(!arg.is_nil() && is_python_none(arg, symbol_table))
      {
        pending_checks.push_back(raise_if(true_exprt{}, "TypeError"));
        return side_effect_expr_nondett{
          python_value_type(), get_location(expr)};
      }
      if(!arg.is_nil() && is_python_list_type(arg.type()))
      {
        const auto &data_type =
          to_array_type(to_struct_type(arg.type()).components()[1].type());

        // PLR §6.2.9: when the argument is a known generator
        // instance (Name bound to a `gen()` call), advance its
        // hidden cursor and raise StopIteration once the cursor
        // reaches the eager-yield list's length. Otherwise fall
        // back to the conservative "return data[0]" approximation
        // so existing list-as-iterator usages keep working.
        irep_idt cursor_id;
        if(is_node_type(arg_ast, "Name"))
        {
          std::string nm = json_string(json_member(arg_ast, "id"));
          irep_idt sid{qualify_name(nm)};
          auto it = generator_cursors.find(sid);
          if(it != generator_cursors.end())
            cursor_id = it->second;
        }
        if(!cursor_id.empty() && symbol_table.lookup(cursor_id) != nullptr)
        {
          symbol_exprt cursor =
            symbol_table.lookup_ref(cursor_id).symbol_expr();
          member_exprt length{arg, "length", signedbv_typet{64}};
          member_exprt data{arg, "data", data_type};

          const symbolt *exc_sym =
            symbol_table.lookup("python::__exception_active");
          const symbolt *exc_type_sym =
            symbol_table.lookup("python::__exception_type");

          // Pre-action: if(cursor >= length) raise StopIteration;
          // else cursor++.
          if(exc_sym != nullptr && exc_type_sym != nullptr)
          {
            exprt cond = binary_relation_exprt{cursor, ID_ge, length};
            // (only when no exception is active: the first one raised wins)
            code_blockt then_block;
            // The generator's end, if it is deferred to its consumers: the
            // exception after the last yield, or the model bound, instead
            // of StopIteration.
            auto ge = generator_var_ends.find(
              irep_idt{qualify_name(json_string(json_member(arg_ast, "id")))});
            if(ge != generator_var_ends.end())
              then_block.add(generator_exhausted(
                ge->second,
                raise_if(true_exprt{}, "StopIteration"),
                get_location(expr)));
            else
              then_block.add(raise_if(true_exprt{}, "StopIteration"));
            code_blockt else_block;
            else_block.add(code_frontend_assignt{
              cursor, plus_exprt{cursor, from_integer(1, signedbv_typet{64})}});
            code_ifthenelset advance{
              cond, std::move(then_block), std::move(else_block)};
            advance.add_source_location() = get_location(expr);
            pending_checks.push_back(std::move(advance));
          }
          else
          {
            // Exception infra missing — at least advance the
            // cursor so two next() calls return distinct slots.
            pending_checks.push_back(code_frontend_assignt{
              cursor, plus_exprt{cursor, from_integer(1, signedbv_typet{64})}});
          }

          // The yielded value is the element at the cursor's
          // pre-increment position. Index by (cursor - 1) so the
          // increment that just ran resolves to the right slot.
          // When the StopIteration branch fires, the returned
          // value is unused; (cursor-1) clamps to the last
          // populated slot which is sound for verification.
          exprt prev = minus_exprt{cursor, from_integer(1, signedbv_typet{64})};
          // Guard against negative indexing on the first nondet
          // path: max(cursor - 1, 0).
          if_exprt safe_idx{
            binary_relation_exprt{
              prev, ID_lt, from_integer(0, signedbv_typet{64})},
            from_integer(0, signedbv_typet{64}),
            prev};
          // Read the element now, into a temporary: the expression is
          // evaluated after all the statements of the enclosing one, so two
          // next() calls in one expression (`next(g) == 0 and next(g) == 1`)
          // both read the cursor after the second increment.
          static unsigned next_ctr = 0;
          const std::string nn = "__next_" + std::to_string(next_ctr++);
          symbolt ns{
            irep_idt{qualify_name(nn)}, data_type.element_type(), "python"};
          ns.base_name = nn;
          ns.is_lvalue = true;
          ns.is_state_var = true;
          ns.is_static_lifetime = current_function.empty();
          symbol_table.add(ns);
          const symbol_exprt nv =
            symbol_table.lookup_ref(qualify_name(nn)).symbol_expr();
          pending_checks.push_back(
            code_frontend_assignt{nv, index_exprt{data, safe_idx}});
          return std::move(nv);
        }

        // PLR §6.2.9: a generator accessed via a STORED channel (a container
        // slot `box[0]` or an attribute `self.g`) has no per-Name cursor here,
        // so its consumption state is unknown. Returning data[0] (the first
        // yield) is UNSOUND when it was already partially consumed --
        // `box=[g()]; next(box[0]); next(box[0])` must NOT prove the 2nd read
        // equals the 1st (gen_container false proof). Over-approximate soundly
        // with nondet. A FRESH inline iterator (`next(g())`, `next(iter(x))`,
        // arg is a Call) is not a re-access, so it keeps the precise first-read
        // model below.
        if(
          is_node_type(arg_ast, "Subscript") ||
          is_node_type(arg_ast, "Attribute"))
          return side_effect_expr_nondett{
            data_type.element_type(), get_location(expr)};

        // PLR §6.10: next() on an exhausted iterator raises
        // StopIteration. Without a tracked cursor we model the first
        // read, but an empty iterable is definitively exhausted.
        emit_conditional_exception(
          equal_exprt{
            member_exprt{arg, "length", signedbv_typet{64}},
            from_integer(0, signedbv_typet{64})},
          "StopIteration");
        return index_exprt{
          member_exprt{arg, "data", data_type},
          from_integer(0, signedbv_typet{64})};
      }
    }
    return side_effect_expr_nondett{python_int_type(), get_location(expr)};
  }
  else if(func_name == "object")
  {
    // PLR §3.1: `object()` creates a new featureless object; "every
    // object has an identity ... 'is' compares the identity of two
    // objects". The dominant verification-relevant use is the sentinel
    // pattern (`_MISSING = object()` compared with `is`/`is not`).
    // Model each call SITE as a fresh constant from a reserved
    // int range (python_object_identity_base): distinct sites
    // compare non-identical, the same
    // sentinel flowing through data (dict.get default, parameter)
    // compares identical, and the value is non-None and truthy.
    // Previously object() fell through to the unknown-call path, whose
    // dropped assignment turned every read of the target into an
    // unresolved name (a silent-drop false-proof vector).
    //
    // Known imprecision: a single call site executed repeatedly (e.g.
    // `[object() for ...]`) yields the SAME sentinel for all
    // executions, over-equating identities CPython distinguishes.
    static unsigned object_sentinel_ctr = 0;
    return from_integer(
      python_object_identity_base() + (object_sentinel_ctr++),
      python_int_type());
  }
  else if(func_name == "id")
  {
    // Built-in id(): return a deterministic identity. For an
    // addressable object (named variable, attribute, element, or
    // pointer-promoted alias) the identity is the address of its
    // storage cast to int — so id(x) == id(x) holds, aliases share an
    // id, and distinct objects differ. For a literal / temporary (no
    // stable storage, e.g. id([1,2,3])) fall back to a nondet int:
    // the identity of an ephemeral object is implementation-defined
    // and not meaningful to model.
    if(args.is_array() && !as_array(args).empty())
    {
      exprt arg = convert_expression(*as_array(args).begin());
      if(
        arg.id() == ID_symbol || arg.id() == ID_member ||
        arg.id() == ID_index || arg.id() == ID_dereference)
        return typecast_exprt{address_of_exprt{arg}, python_int_type()};
    }
    return side_effect_expr_nondett{python_int_type(), get_location(expr)};
  }
  else if(func_name == "len")
  {
    // PLib builtins: len(s) returns the length of s
    if(args.is_array() && !as_array(args).empty())
    {
      // PLR: len(e.args), the number of the constructor's arguments.
      if(as_array(args).size() == 1)
        if(auto ea = exception_args_node(*as_array(args).begin()))
          return member_exprt{*ea, "length", signedbv_typet{64}};
      // len(range(...)): the length of the arithmetic sequence (no list).
      if(as_array(args).size() == 1)
        if(auto rb = range_call_bounds(*as_array(args).begin()))
        {
          const typet &it = python_int_type();
          const exprt n = range_length((*rb)[0], (*rb)[1], (*rb)[2]);
          if(as_array(json_member(*as_array(args).begin(), "args")).size() == 3)
            emit_conditional_exception(
              equal_exprt{(*rb)[2], from_integer(0, it)}, "ValueError");
          // len() of a range beyond sys.maxsize raises OverflowError.
          if(it.id() == ID_signedbv)
          {
            emit_conditional_exception(
              binary_relation_exprt{
                n,
                ID_gt,
                from_integer(to_signedbv_type(it).largest(), n.type())},
              "OverflowError");
          }
          return typecast_exprt::conditional_cast(n, it);
        }
      // SPIKE structure-of-arrays provenance: len() of a value the
      // provenance chain knows to be a BOXED SoA list (a Name bound
      // from a List[TD-SoA] dict field, or the inline
      // resp['field'] subscript) reads the SoA length through the
      // TYPED deref -- the generic pv-len arm casts the box target
      // to the python_list layout, and the mistyped pointer aborted
      // the pointer encoding (perf-study repro.py tail).
      if(python_smt_containers_flag())
      {
        const jsont &a0 = *as_array(args).begin();
        // Nested list FIELD length: len(xs[i]['f']) over an SoA
        // list with a per-field matrix reads the per-row length
        // array f_len[i] (one select); the row-view form
        // len(r['f']) uses the bound row index. The IndexError
        // obligation on the ROW read is emitted here exactly as
        // the chained field-read arm does.
        {
          exprt nlen = try_soa_nested_len(a0);
          if(nlen.is_not_nil())
          {
            if(nlen.type() != python_int_type())
              nlen = safe_typecast(std::move(nlen), python_int_type());
            return nlen;
          }
        }
        std::string soa_td;
        if(is_node_type(a0, "Name"))
        {
          auto se = var_soa_elem.find(
            irep_idt{qualify_name(json_string(json_member(a0, "id")))});
          if(se != var_soa_elem.end())
            soa_td = se->second;
        }
        else if(is_node_type(a0, "Subscript"))
        {
          const jsont &sv = json_member(a0, "value");
          const jsont &sl = json_member(a0, "slice");
          if(
            is_node_type(sv, "Name") && is_node_type(sl, "Constant") &&
            json_member(sl, "value").is_string())
          {
            auto vt = var_typeddict.find(
              irep_idt{qualify_name(json_string(json_member(sv, "id")))});
            if(vt != var_typeddict.end())
            {
              auto fle = typed_dict_field_list_elem.find(vt->second);
              if(fle != typed_dict_field_list_elem.end())
              {
                auto fe = fle->second.find(json_member(sl, "value").value);
                if(fe != fle->second.end() && soa_eligible_td(fe->second))
                  soa_td = fe->second;
              }
            }
          }
        }
        if(!soa_td.empty())
        {
          const typet soat = soa_list_type(soa_td);
          exprt soa_val = nil_exprt{};
          if(is_node_type(a0, "Subscript"))
            soa_val = td_field_read_memo(a0, soat);
          else if(is_node_type(a0, "Name"))
            soa_val = soa_value_of_name(
              irep_idt{qualify_name(json_string(json_member(a0, "id")))}, soat);
          if(soa_val.is_not_nil())
          {
            exprt len_m = member_exprt{soa_val, "length", signedbv_typet{64}};
            if(len_m.type() != python_int_type())
              len_m = safe_typecast(std::move(len_m), python_int_type());
            return len_m;
          }
        }
      }
      exprt arg = convert_expression(*as_array(args).begin());
      // len of a record (the type analysis's): the number of its keys
      if(is_python_record_type(arg.type()))
        return from_integer(
          to_struct_type(arg.type()).components().size(), python_int_type());
      if(!arg.is_nil())
      {
        // PLR §6.10: len(None) raises TypeError. Set
        // __exception_active=True with TypeError tag and emit
        // a nondet result so downstream code doesn't dereference
        // a NULL or read garbage. Mirrors the iter-None /
        // ordering-with-None TypeError emission shape.
        bool none_arg = is_python_none(arg, symbol_table);
        // PLR §6.10: len(x) on a non-sized scalar (None, int,
        // float, bool) raises TypeError. A duck-typing guard like
        // `len(x) if hasattr(x, "__len__") else ...` is handled by
        // the conditional-exception guard plus hasattr's precise
        // False for scalar protocol dunders, so this check can fire
        // on any scalar-typed argument.
        const irep_idt &len_arg_id = arg.type().id();
        bool scalar_arg = len_arg_id == ID_signedbv ||
                          len_arg_id == ID_unsignedbv ||
                          len_arg_id == ID_floatbv ||
                          len_arg_id == ID_integer || len_arg_id == ID_bool;
        if(none_arg || scalar_arg)
        {
          pending_checks.push_back(raise_if(true_exprt{}, "TypeError"));
          return side_effect_expr_nondett{
            python_int_type(), get_location(expr)};
        }
        // Python string: route through the refinement intrinsic
        // so the back-end (refine-strings or future SMT strings)
        // controls the semantics.
        if(is_python_string_type(arg.type()))
        {
          // PLR §6.2.4 / §6.10.2: constant-fold len(s) when the
          // string content is known (literal, tracked symbol via
          // string_constants, or struct literal). Avoids a
          // string-solver round-trip and lets downstream
          // constant-fold paths (subscript, predicates) fire.
          auto sv = extract_string_value(arg);
          if(sv.has_value())
          {
            // PLR §6.10: len(s) returns the code-point count.
            // Count UTF-8 leading bytes (non-continuation).
            long long cp = 0;
            for(char c : sv.value())
            {
              unsigned char uc = static_cast<unsigned char>(c);
              if(uc < 0x80 || uc >= 0xC0)
                ++cp;
            }
            return from_integer(cp, python_int_type());
          }
          // A native string's length is an SMT Int: with unbounded ints it is
          // the Python int as it is (through 64 bits and back it was a pair
          // of theory conversions, which solvers handle poorly).
          if(
            arg.type().id() == ID_string &&
            python_int_type().id() == ID_integer)
            return python_int_string_length(arg);
          exprt result = emit_string_int_function(
            ID_cprover_string_length_func, arg, symbol_table, pending_checks);
          // A refined string counts bytes: beyond ASCII, fewer characters.
          if(arg.type().id() != ID_string)
            result = refined_code_point_count(arg, get_location(expr));
          if(result.type() != python_int_type())
            result = safe_typecast(result, python_int_type());
          return result;
        }
        if(
          is_python_list_type(arg.type()) || is_python_dict_type(arg.type()) ||
          is_soa_list_type(arg.type()))
        {
          // The length member is the representation's signedbv[64];
          // len() returns a PYTHON int. Under --python-unbounded-ints
          // those differ (mathematical integer_typet) -- returning
          // the raw member built ill-typed mixed arithmetic
          // downstream (cursor + len(xs[a:b]) crashed the
          // simplifier's type postcondition). Identity under the
          // bounded model.
          exprt len_m = member_exprt{arg, "length", signedbv_typet{64}};
          if(len_m.type() != python_int_type())
            len_m = safe_typecast(std::move(len_m), python_int_type());
          return len_m;
        }

        // Tuple: number of components
        if(is_python_tuple_type(arg.type()))
        {
          const auto &st = to_struct_type(arg.type());
          return from_integer(st.components().size(), python_int_type());
        }

        // Set (bitmap): popcount
        if(is_python_set_type(arg.type()))
        {
          // Approximate: count bits in bitmap
          member_exprt bm{arg, "bitmap", unsignedbv_typet{64}};
          return popcount_exprt{bm, python_int_type()};
        }

        // Tagged union: dispatch on tag
        if(is_python_value_type(arg.type()))
        {
          // PLR 3.3.7: a number or None has no len()
          emit_conditional_exception(
            disjunction(
              {python_value_is(arg, python_type_tagt::INT),
               python_value_is(arg, python_type_tagt::FLOAT),
               python_value_is(arg, python_type_tagt::BOOL),
               python_value_is(arg, python_type_tagt::COMPLEX),
               python_value_is(arg, python_type_tagt::NONE)}),
            "TypeError");
          exprt str_len = native_or_member_string_length(python_value_str(arg));
          if(str_len.type() != python_int_type())
            str_len = safe_typecast(str_len, python_int_type());
          exprt list_len =
            member_exprt{python_value_list(arg), "length", signedbv_typet{64}};
          // DICT tag: the pointed-to dict struct has .length at
          // offset 0 (signedbv[64]). CLASS tag: the pointed-to
          // class instance has __class_tag (signedbv[32]) at
          // offset 0 — reading 8 bytes there is garbage, so we
          // only apply the length-read trick for DICT-tagged
          // values. CLASS-tagged values without __len__ should
          // raise TypeError; we over-approximate as nondet int.
          pointer_typet len_ptr_type{signedbv_typet{64}, 64};
          exprt dict_len = typecast_exprt{
            dereference_exprt{
              typecast_exprt{python_value_class_ptr(arg), len_ptr_type},
              signedbv_typet{64}},
            python_int_type()};
          // CLASS tag: PLR 3.3.7 len() calls the instance's __len__. Each
          // class defining one is called only for its own instances (the
          // call is a guarded statement; a call inside the conditional
          // expression would not be lowered); an instance of a class without
          // __len__ raises TypeError.
          exprt class_len =
            side_effect_expr_nondett{python_int_type(), source_locationt{}};
          {
            std::vector<std::string> len_owners;
            for(const auto &p : class_types)
              if(
                symbol_table.lookup(
                  irep_idt{"python::" + p.first + "::__len__"}) != nullptr)
                len_owners.push_back(p.first);
            const exprt is_class =
              python_value_is(arg, python_type_tagt::CLASS);
            if(!len_owners.empty())
            {
              static unsigned cl_ctr = 0;
              const std::string cln =
                "__pv_class_len_" + std::to_string(cl_ctr++);
              const irep_idt clid{qualify_name(cln)};
              if(symbol_table.lookup(clid) == nullptr)
              {
                symbolt cls{clid, python_int_type(), "python"};
                cls.base_name = cln;
                cls.is_lvalue = true;
                cls.is_state_var = true;
                cls.is_static_lifetime = current_function.empty();
                symbol_table.add(cls);
              }
              const symbol_exprt clsym =
                symbol_table.lookup_ref(clid).symbol_expr();
              pending_checks.push_back(code_frontend_assignt{
                clsym,
                side_effect_expr_nondett{
                  python_int_type(), source_locationt{}}});
              for(const auto &owner : len_owners)
              {
                const symbolt &ls = symbol_table.lookup_ref(
                  irep_idt{"python::" + owner + "::__len__"});
                if(ls.type.id() != ID_code)
                  continue;
                const code_typet &lt = to_code_type(ls.type);
                if(lt.parameters().empty())
                  continue;
                exprt self = typecast_exprt{
                  python_value_class_ptr(arg), lt.parameters()[0].type()};
                exprt rv = side_effect_expr_function_callt{
                  ls.symbol_expr(),
                  {self},
                  lt.return_type(),
                  get_location(expr)};
                if(rv.type() != python_int_type())
                  rv = safe_typecast(rv, python_int_type());
                pending_checks.push_back(code_ifthenelset{
                  and_exprt{is_class, python_value_is_class_of(arg, {owner})},
                  code_frontend_assignt{clsym, std::move(rv)}});
              }
              class_len = clsym;
              emit_conditional_exception(
                and_exprt{
                  is_class,
                  not_exprt{python_value_is_class_of(arg, len_owners)}},
                "TypeError");
            }
            else
              emit_conditional_exception(is_class, "TypeError");
          }
          exprt pv_len = if_exprt{
            python_value_is(arg, python_type_tagt::STR),
            str_len,
            if_exprt{
              python_value_is_sequence(arg),
              list_len,
              if_exprt{
                python_value_is(arg, python_type_tagt::DICT),
                dict_len,
                if_exprt{
                  python_value_is(arg, python_type_tagt::CLASS),
                  class_len,
                  if_exprt{
                    python_value_is(arg, python_type_tagt::SET),
                    // (a SET-tagged value is a bitmap set: its elements'
                    // count)
                    typecast_exprt::conditional_cast(
                      popcount_exprt{
                        member_exprt{
                          dereference_exprt{typecast_exprt{
                            python_value_class_ptr(arg),
                            pointer_typet{python_set_type(), 64}}},
                          "bitmap",
                          unsignedbv_typet{64}},
                        unsignedbv_typet{64}},
                      list_len.type()),
                    side_effect_expr_nondett{
                      python_int_type(), source_locationt{}}}}}}};
          // Representation invariant, reasserted at the boxed READ
          // boundary: len() is NEVER negative (PLR 6.10 -- CPython
          // even raises for a negative __len__), and every
          // constructed container keeps length >= 0. When value-set
          // precision loses the heap object behind the box, the
          // dereference contributes a junk arm whose length is
          // unconstrained INCLUDING negative -- len(x) >= 0 (a
          // Python tautology) then FAILS (perf-study u2_srclen), and
          // every 0 <= j < len quantifier guard is vacuous on that
          // path. Materialise + assume: sound (no real value can
          // violate it), precision-restoring for the junk arm only.
          static unsigned pvlen_ctr = 0;
          const std::string pln = "__pv_len_" + std::to_string(pvlen_ctr++);
          const irep_idt plid{qualify_name(pln)};
          if(symbol_table.lookup(plid) == nullptr)
          {
            symbolt pls{plid, python_int_type(), "python"};
            pls.base_name = pln;
            pls.is_lvalue = true;
            pls.is_state_var = true;
            pls.is_static_lifetime = current_function.empty();
            symbol_table.add(pls);
          }
          symbol_exprt plsym = symbol_table.lookup_ref(plid).symbol_expr();
          pending_checks.push_back(
            code_frontend_assignt{plsym, std::move(pv_len)});
          pending_checks.push_back(code_assumet{binary_relation_exprt{
            plsym, ID_ge, from_integer(0, python_int_type())}});
          return std::move(plsym);
        }
      }
    }
    // Check for __len__ dunder method on class instances
    if(args.is_array() && !as_array(args).empty())
    {
      exprt arg = convert_expression(*as_array(args).begin());
      // An instance held by reference (a class-typed parameter, self, a
      // returned object): __len__ dispatches on the object it points to.
      if(!arg.is_nil() && is_instance_pointer(arg.type()))
        arg = dereference_exprt{arg};
      if(!arg.is_nil() && arg.type().id() == ID_struct)
      {
        std::string tag = id2string(to_struct_type(arg.type()).get_tag());
        // Try python_class_X::__len__ or just X::__len__
        for(const auto &prefix :
            {"python::" + tag + "::__len__",
             "python::" +
               (tag.substr(0, 13) == "python_class_" ? tag.substr(13) : tag) +
               "::__len__"})
        {
          const symbolt *len_sym = symbol_table.lookup(irep_idt{prefix});
          if(len_sym != nullptr)
          {
            // PLR §3.3.1: __len__ must return an integer. A concretely non-int
            // return type raises TypeError ('__len__ should return an integer').
            if(dunder_return_type_violation(len_sym, "int"))
              return side_effect_expr_nondett{
                python_int_type(), get_location(expr)};
            // PLR §3.3.1: __len__() must return >= 0. A class whose __len__
            // provably returns a negative integer constant raises ValueError
            // (detected at class definition; constant-only, no FP).
            {
              const std::string bare =
                tag.substr(0, 13) == "python_class_" ? tag.substr(13) : tag;
              if(class_len_negative.count(bare) > 0)
              {
                emit_conditional_exception(true_exprt{}, "ValueError");
                return side_effect_expr_nondett{
                  python_int_type(), get_location(expr)};
              }
            }
            return side_effect_expr_function_callt{
              len_sym->symbol_expr(),
              {address_of_exprt{arg}},
              python_int_type(),
              get_location(expr)};
          }
        }
      }
    }
    return side_effect_expr_nondett{python_int_type(), get_location(expr)};
  }
  // Built-in type constructors: int(), float(), bool()
  else if(func_name == "int")
  {
    if(args.is_array() && !as_array(args).empty())
    {
      exprt arg = convert_expression(*as_array(args).begin());
      if(!arg.is_nil())
      {
        // int(None) raises TypeError
        if(is_python_none(arg, symbol_table))
        {
          emit_conditional_exception(true_exprt{}, "TypeError");
          return side_effect_expr_nondett{
            python_int_type(), get_location(expr)};
        }

        // PLR §6.10: int(x) of a floating-point infinity raises OverflowError
        // ('cannot convert float infinity to integer'); a NaN raises
        // ValueError ('cannot convert float NaN to integer').
        if(arg.type().id() == ID_floatbv)
        {
          auto dv = try_eval_double(arg);
          if(dv.has_value() && std::isinf(dv.value()))
          {
            emit_conditional_exception(true_exprt{}, "OverflowError");
            return side_effect_expr_nondett{
              python_int_type(), get_location(expr)};
          }
          if(dv.has_value() && std::isnan(dv.value()))
          {
            emit_conditional_exception(true_exprt{}, "ValueError");
            return side_effect_expr_nondett{
              python_int_type(), get_location(expr)};
          }
          if(!dv.has_value())
          {
            emit_conditional_exception(isinf_exprt{arg}, "OverflowError");
            emit_conditional_exception(isnan_exprt{arg}, "ValueError");
          }
        }

        // PLR builtins: int(x, base=10). Parse the optional second
        // positional `base` argument; supported bases are 0
        // (auto-detect via 0x/0b/0o prefix) and 2..36.
        int parse_base = 10;
        bool have_base = as_array(args).size() >= 2;
        bool has_base_arg_nonconst = false;
        if(have_base)
        {
          exprt b_arg = convert_expression(*std::next(as_array(args).begin()));
          has_base_arg_nonconst = true;
          // A constant of the int model (a bit-vector, or a mathematical
          // integer with --python-unbounded-ints).
          if(
            b_arg.is_constant() && (b_arg.type().id() == ID_signedbv ||
                                    b_arg.type().id() == ID_unsignedbv ||
                                    b_arg.type().id() == ID_integer))
          {
            mp_integer bv;
            if(!to_integer(to_constant_expr(b_arg), bv))
            {
              parse_base = bv.to_long();
              has_base_arg_nonconst = false;
            }
          }
        }
        // A python_value (runtime-typed) argument: convert according to its
        // runtime type (builtins int()): an int stays, a bool is 0/1, a
        // float truncates toward zero, a str is parsed; anything else
        // (None, containers, objects) raises TypeError. With an explicit
        // base only a str is accepted. Reading __int_val regardless of the
        // tag made int() of a str-tagged value return garbage.
        if(is_python_value_type(arg.type()))
        {
          const typet it = python_int_type();
          const exprt is_str = python_value_is(arg, python_type_tagt::STR);
          // Parse only on paths where the value is a str: an unconditional
          // parse of the (empty) string field of a non-str value is dead
          // work for the string solver on every path.
          const std::size_t pc_parse = pending_checks.size();
          exprt str_case = emit_int_parse(
            python_value_str(arg),
            parse_base,
            has_base_arg_nonconst,
            get_location(expr));
          if(pending_checks.size() > pc_parse)
          {
            code_blockt parse_block;
            for(std::size_t i = pc_parse; i < pending_checks.size(); ++i)
              parse_block.add(std::move(pending_checks[i]));
            pending_checks.erase(
              pending_checks.begin() + pc_parse, pending_checks.end());
            pending_checks.push_back(
              code_ifthenelset{is_str, std::move(parse_block)});
          }
          if(str_case.type() != it)
            str_case = typecast_exprt{str_case, it};
          if(have_base)
          {
            emit_conditional_exception(not_exprt{is_str}, "TypeError");
            return if_exprt{
              is_str,
              str_case,
              side_effect_expr_nondett{it, get_location(expr)}};
          }
          const exprt is_int = python_value_is(arg, python_type_tagt::INT);
          const exprt is_bool = python_value_is(arg, python_type_tagt::BOOL);
          const exprt is_float = python_value_is(arg, python_type_tagt::FLOAT);
          emit_conditional_exception(
            not_exprt{or_exprt{is_int, is_bool, is_float, is_str}},
            "TypeError");
          exprt int_case = python_value_int(arg);
          if(int_case.type() != it)
            int_case = typecast_exprt{int_case, it};
          exprt bool_val = python_value_bool(arg);
          if(bool_val.type() != bool_typet{})
            bool_val = typecast_exprt{bool_val, bool_typet{}};
          const exprt bool_case =
            if_exprt{bool_val, from_integer(1, it), from_integer(0, it)};
          const exprt float_case = typecast_exprt{python_value_float(arg), it};
          return if_exprt{
            is_int,
            int_case,
            if_exprt{
              is_bool,
              bool_case,
              if_exprt{
                is_float,
                float_case,
                if_exprt{
                  is_str,
                  str_case,
                  side_effect_expr_nondett{it, get_location(expr)}}}}};
        }
        // int("60") — parse constant string to int.
        if(is_python_string_type(arg.type()))
        {
          auto sv = extract_string_value(arg);
          if(sv.has_value())
          {
            bool over_digit_limit;
            const auto parsed =
              parse_python_int_literal(*sv, parse_base, over_digit_limit);
            if(over_digit_limit)
              emit_int_digit_limit(true_exprt{});
            if(parsed.has_value() && parsed->has_value())
              return from_integer(**parsed, python_int_type());
            if(parsed.has_value())
              emit_conditional_exception(true_exprt{}, "ValueError");
            else
            {
              log_overapprox(
                "int() of a constant string with non-ASCII or unusual "
                "whitespace characters: returning nondet");
              emit_may_raise("ValueError");
            }
            return side_effect_expr_nondett{
              python_int_type(), get_location(expr)};
          }
          // Symbolic string: emit cprover_string_parse_int_func
          // so the solver knows the int's relationship to the
          // string's characters.
          //
          // int(s) raises ValueError when s is not a valid integer
          // literal; the frontend cannot prove a symbolic string is
          // valid, so under --python-raising-ops-check model it as
          // may-raise (default off: silently succeeds).
          return emit_int_parse(
            arg, parse_base, has_base_arg_nonconst, get_location(expr));
        }
        // int of a float: truncated, exactly (also beyond 2^53)
        if(arg.type().id() == ID_floatbv)
          return float_to_python_int(
            arg,
            ieee_floatt::rounding_modet::ROUND_TO_ZERO,
            get_location(expr));
        return safe_typecast(arg, python_int_type());
      }
    }
    return from_integer(0, python_int_type());
  }
  else if(func_name == "float")
  {
    // PLR §2.4.8: float(x) converts x to floating-point
    if(args.is_array() && !as_array(args).empty())
    {
      // an int literal: rounded to the nearest double here, also beyond
      // the 64-bit int model
      const jsont &a0 = *as_array(args).begin();
      if(
        is_node_type(a0, "Constant") && json_member(a0, "value").is_number() &&
        json_member(a0, "value").value.find_first_of(".eEjJ") ==
          std::string::npos)
      {
        ieee_floatt fv{
          ieee_float_spect::double_precision(),
          ieee_floatt::rounding_modet::ROUND_TO_EVEN};
        fv.from_integer(string2integer(json_member(a0, "value").value));
        return fv.to_expr();
      }
      exprt arg = convert_expression(*as_array(args).begin());
      // float(None) raises TypeError
      if(is_python_none(arg, symbol_table))
      {
        emit_conditional_exception(true_exprt{}, "TypeError");
        return side_effect_expr_nondett{double_type(), get_location(expr)};
      }
      if(!arg.is_nil())
      {
        // For constant integers, use ieee_floatt for exact conversion
        if(
          arg.is_constant() &&
          (arg.type().id() == ID_signedbv || arg.type().id() == ID_unsignedbv))
        {
          mp_integer iv;
          if(!to_integer(to_constant_expr(arg), iv))
          {
            ieee_floatt fv{
              ieee_float_spect::double_precision(),
              ieee_floatt::rounding_modet::ROUND_TO_EVEN};
            fv.from_integer(iv);
            return fv.to_expr();
          }
        }
        // float("60") — parse constant string to float
        if(is_python_string_type(arg.type()))
        {
          auto sv = extract_string_value(arg);
          if(sv.has_value())
          {
            ieee_floatt fv{
              ieee_float_spect::double_precision(),
              ieee_floatt::rounding_modet::ROUND_TO_EVEN};
            // strtod is exception-free; std::stod throws on
            // out-of-range denormals like "1e-308" (libstdc++ quirk)
            // and on unparseable inputs.
            const auto text = python_float_literal_text(*sv);
            if(!text.has_value())
            {
              log_overapprox(
                "float() of a constant string with non-ASCII or unusual "
                "whitespace characters: returning nondet");
              emit_may_raise("ValueError");
              return side_effect_expr_nondett{
                double_type(), get_location(expr)};
            }
            errno = 0;
            char *endp = nullptr;
            const double v = std::strtod(text->c_str(), &endp);
            if(!text->empty() && endp == text->c_str() + text->size())
            {
              fv.from_double(v);
              return fv.to_expr();
            }
            // A constant string float() cannot parse raises ValueError.
            emit_conditional_exception(true_exprt{}, "ValueError");
            return side_effect_expr_nondett{double_type(), get_location(expr)};
          }
        }
        // float(<python_value>) — extract the tagged-union's
        // float slot. Avoids CBMC's smt2_conv struct_tag→float
        // typecast fallback (which UNEXPECTEDCASEs on cvc5).
        // PLR: float(x) of a tagged x converts by its runtime type (an
        // int's or bool's value; reading the float field of an int gave
        // 0). A str or other type: some float (the existing over-
        // approximation for non-constant strings).
        if(is_python_value_type(arg.type()))
          return unwrap_value(arg, double_type());
        // float(<other struct>): return a nondet float over-
        // approximation rather than letting smt2_conv's
        // typecast handler abort.
        if(arg.type().id() == ID_struct || arg.type().id() == ID_struct_tag)
        {
          log_overapprox("float() on opaque struct — returning nondet float");
          return side_effect_expr_nondett{double_type(), source_locationt{}};
        }
        return typecast_exprt{arg, double_type()};
      }
    }
    ieee_floatt zero{
      ieee_float_spect::double_precision(),
      ieee_floatt::rounding_modet::ROUND_TO_EVEN};
    return zero.to_expr();
  }
  else if(func_name == "bool")
  {
    if(args.is_array() && !as_array(args).empty())
    {
      exprt arg = convert_expression(*as_array(args).begin());
      if(!arg.is_nil())
      {
        // (an instance: __bool__ or __len__ by python_truthiness, along the
        // MRO, with their result rules; a call typed bool here did not
        // match the method's return type)
        return python_truthiness(arg);
      }
    }
    return false_exprt{};
  }
  // print() — return None (modeled as a sentinel int). The
  // arguments aren't observed by the verifier, but they ARE
  // evaluated and assigned to a discard-temp so any embedded
  // checks (overflow on a+b, KeyError on d[k], etc.) fire at
  // the call site.
  else if(func_name == "print")
  {
    if(args.is_array())
    {
      static unsigned print_arg_ctr = 0;
      for(const auto &a : as_array(args))
      {
        // Print-sink f-string ELISION (perf whole-group): a JoinedStr
        // argument's VALUE is write-only (print returns None; nothing
        // observes the built string), but the string-BUILDING intrinsics
        // it expands to (concat/str()/format chains) dominate the string
        // solver on print-heavy real-world code (aws_untagged: 23
        // f-string prints inside nested loops -- 20 GB of refinement
        // state; ~4x less without them). PLR-preserving: the EMBEDDED
        // sub-expressions still convert (their subscript/call/raise
        // checks fire exactly as before -- `print(f"{d['k']}")` must
        // still report the KeyError); only the formatting/joining of the
        // results is skipped.
        if(is_node_type(a, "JoinedStr"))
        {
          const jsont &vals = json_member(a, "values");
          if(vals.is_array())
          {
            for(const auto &part : as_array(vals))
            {
              if(!is_node_type(part, "FormattedValue"))
                continue; // literal text: no checks to preserve
              exprt pv = convert_expression(json_member(part, "value"));
              if(pv.is_nil())
                continue;
              std::string tn = "__print_arg_" + std::to_string(print_arg_ctr++);
              irep_idt tid{qualify_name(tn)};
              if(symbol_table.lookup(tid) == nullptr)
              {
                symbolt ps{tid, pv.type(), "python"};
                ps.base_name = tn;
                ps.is_lvalue = true;
                ps.is_state_var = true;
                symbol_table.add(ps);
              }
              const symbolt &pts = symbol_table.lookup_ref(tid);
              exprt pe = pts.symbol_expr();
              if(pv.type() != pe.type())
                pv = safe_typecast(pv, pe.type());
              pending_checks.push_back(
                code_frontend_assignt{to_symbol_expr(pe), pv});
            }
          }
          continue;
        }
        exprt v = convert_expression(a);
        if(v.is_nil())
          continue;
        std::string tn = "__print_arg_" + std::to_string(print_arg_ctr++);
        std::string tq = qualify_name(tn);
        irep_idt tid{tq};
        if(symbol_table.lookup(tid) == nullptr)
        {
          symbolt s{tid, v.type(), "python"};
          s.base_name = tn;
          s.is_lvalue = true;
          s.is_state_var = true;
          symbol_table.add(s);
        }
        // Re-fetch in case lookup_ref updates type
        const symbolt &ts = symbol_table.lookup_ref(tid);
        symbol_exprt te = ts.symbol_expr();
        // Assign so goto-instrument's overflow / KeyError checks
        // see the embedded sub-expressions.
        if(v.type() != te.type())
          v = safe_typecast(v, te.type());
        pending_checks.push_back(code_frontend_assignt{te, v});
      }
    }
    return python_none_value(); // PLR: print() returns None
  }
  // PLib builtins: input() reads from stdin — model as nondet string.
  else if(func_name == "input")
  {
    // Under the native SMT-String backend the length must be bounded
    // (bounded_nondet_string constrains it to [0, PYTHON_MAX_STRING_LENGTH]).
    // An unbounded smt_string lets the solver pick an astronomically long
    // string (len 2^63), which both wraps len() negative in signed 64-bit
    // (a false alarm on len()>=0) and forces CVC5 to emit a (witness ...)
    // model the result parser cannot read (a model-parse error/abort, e.g.
    // when combined with a regex call).
    if(use_smt_string_native)
      return bounded_nondet_string(get_location(expr));
    return side_effect_expr_nondett{python_string_type(), get_location(expr)};
  }
  // PLib builtins: hex/oct/bin — compute for constants, nondet otherwise
  else if(func_name == "hex" || func_name == "oct" || func_name == "bin")
  {
    if(args.is_array() && !as_array(args).empty())
    {
      exprt arg = convert_expression(*as_array(args).begin());
      // Evaluate unary minus on constants
      if(
        arg.id() == ID_unary_minus && arg.operands().size() == 1 &&
        arg.operands()[0].is_constant())
      {
        mp_integer v;
        if(!to_integer(to_constant_expr(arg.operands()[0]), v))
          arg = from_integer(-v, arg.type());
      }
      if(arg.is_constant() && arg.type().id() == ID_signedbv)
      {
        mp_integer val;
        if(!to_integer(to_constant_expr(arg), val))
        {
          std::string result;
          bool negative = val < 0;
          mp_integer abs_val = negative ? -val : val;
          if(func_name == "hex")
          {
            std::string digits;
            if(abs_val == 0)
              digits = "0";
            else
            {
              mp_integer tmp = abs_val;
              while(tmp > 0)
              {
                int d = (tmp % 16).to_long();
                digits = std::string(1, "0123456789abcdef"[d]) + digits;
                tmp /= 16;
              }
            }
            result = (negative ? "-0x" : "0x") + digits;
          }
          else if(func_name == "oct")
          {
            std::string digits;
            if(abs_val == 0)
              digits = "0";
            else
            {
              mp_integer tmp = abs_val;
              while(tmp > 0)
              {
                digits = std::to_string((tmp % 8).to_long()) + digits;
                tmp /= 8;
              }
            }
            result = (negative ? "-0o" : "0o") + digits;
          }
          else // bin
          {
            std::string digits;
            if(abs_val == 0)
              digits = "0";
            else
            {
              mp_integer tmp = abs_val;
              while(tmp > 0)
              {
                digits = ((tmp % 2) == 1 ? "1" : "0") + digits;
                tmp /= 2;
              }
            }
            result = (negative ? "-0b" : "0b") + digits;
          }
          return python_string_literal(result);
        }
      }
    }
    return side_effect_expr_nondett{python_string_type(), get_location(expr)};
  }
  else if(func_name == "format" && args.is_array() && !as_array(args).empty())
  {
    // format(value, format_spec='') (library reference, built-in
    // functions): type(value).__format__(value, format_spec). Exact for int
    // and str values with a constant spec (format_value_spec); otherwise an
    // unconstrained str.
    const std::vector<jsont> av{as_array(args).begin(), as_array(args).end()};
    exprt value = convert_expression(av[0]);
    std::optional<std::string> spec{std::string{}};
    if(av.size() >= 2)
    {
      const jsont &sp = av[1];
      spec.reset();
      if(is_node_type(sp, "Constant") && json_member(sp, "value").is_string())
        spec = json_member(sp, "value").value;
      else
        convert_expression(sp);
    }
    if(!value.is_nil() && spec.has_value())
    {
      // format(v) / format(v, '') is str(v); handled for int and str.
      if(
        !spec->empty() || is_python_string_type(value.type()) ||
        value.type().id() == ID_signedbv || value.type().id() == ID_integer)
      {
        exprt out = format_value_spec(value, *spec, get_location(expr));
        if(out.is_not_nil())
          return out;
      }
    }
    return side_effect_expr_nondett{python_string_type(), get_location(expr)};
  }
  else if(func_name == "repr" || func_name == "ascii")
  {
    if(args.is_array() && !as_array(args).empty())
    {
      exprt arg = convert_expression(*as_array(args).begin());
      // a str, int, bool, float constant or None: as the conversion `!r`
      // gives it
      if(!arg.is_nil() && arg.type().id() != ID_struct)
      {
        exprt out = format_conversion(
          arg, func_name == "repr" ? 'r' : 'a', get_location(expr));
        if(out.is_not_nil())
          return out;
      }
      else if(!arg.is_nil() && is_python_string_type(arg.type()))
      {
        exprt out = format_conversion(
          arg, func_name == "repr" ? 'r' : 'a', get_location(expr));
        if(out.is_not_nil())
          return out;
      }
      // PLR §6.10.1: repr(complex) follows the same format as
      // str(complex) — both produce '(real+imagj)' or 'Nj' for
      // pure-imag — so dispatch to the same constant-fold path.
      if(!arg.is_nil() && arg.type().id() == ID_struct)
      {
        const auto &tag = to_struct_type(arg.type()).get_tag();
        if(id2string(tag) == "python_complex")
        {
          // Try to recover the (real, imag) pair from the
          // struct directly or via complex_literals.
          std::optional<double> re, im;
          if(arg.id() == ID_struct && arg.operands().size() >= 2)
          {
            re = try_eval_double(arg.operands()[0]);
            im = try_eval_double(arg.operands()[1]);
          }
          if((!re.has_value() || !im.has_value()) && arg.id() == ID_symbol)
          {
            auto sid = to_symbol_expr(arg).get_identifier();
            auto it = complex_literals.find(sid);
            if(
              it != complex_literals.end() && it->second.id() == ID_struct &&
              it->second.operands().size() >= 2)
            {
              re = try_eval_double(it->second.operands()[0]);
              im = try_eval_double(it->second.operands()[1]);
            }
          }
          if(re.has_value() && im.has_value())
          {
            double r = re.value(), i = im.value();
            auto fmt = [](double d) -> std::string
            {
              if(d == std::floor(d) && std::abs(d) < 1e15)
                return std::to_string(static_cast<long long>(d));
              std::ostringstream oss;
              oss << d;
              std::string s = oss.str();
              if(s.find('.') != std::string::npos)
                while(s.size() > 1 && s.back() == '0' && s[s.size() - 2] != '.')
                  s.pop_back();
              return s;
            };
            std::string out;
            if(r == 0.0 && i == 0.0)
              out = "0j";
            else if(r == 0.0)
              out = fmt(i) + "j";
            else
            {
              std::string sr = fmt(r);
              std::string sep = i >= 0 ? "+" : "-";
              std::string si = fmt(std::fabs(i));
              out = "(" + sr + sep + si + "j)";
            }
            return python_string_literal(out);
          }
        }
        std::string tagstr = id2string(to_struct_type(arg.type()).get_tag());
        std::string cls =
          tagstr.substr(0, 13) == "python_class_" ? tagstr.substr(13) : tagstr;
        irep_idt rid{"python::" + cls + "::__repr__"};
        const symbolt *rsym = symbol_table.lookup(rid);
        if(rsym != nullptr)
          return side_effect_expr_function_callt{
            rsym->symbol_expr(),
            {address_of_exprt{arg}},
            python_string_type(),
            get_location(expr)};
      }
    }
    return side_effect_expr_nondett{python_string_type(), get_location(expr)};
  }
  // PLib builtins: hash/id — return nondet int
  else if(func_name == "bytes" || func_name == "bytearray")
  {
    // bytes(), bytes(n) and bytes(iterable of ints); other forms (a str
    // with an encoding, the buffer protocol) are nondet bytes.
    const typet u8 = unsignedbv_typet{8};
    const typet bytes_t = python_list_type(u8);
    const auto &data_type =
      to_array_type(to_struct_type(bytes_t).components()[1].type());
    const signedbv_typet i64{64};
    if(!args.is_array() || as_array(args).empty())
      return exprt{struct_exprt{
        {from_integer(0, i64), build_list_data({}, data_type)}, bytes_t}};
    const exprt arg =
      evaluate_once(convert_expression(*as_array(args).begin()));
    for(auto it = std::next(as_array(args).begin()); it != as_array(args).end();
        ++it)
      evaluate_once(convert_expression(*it));
    const irep_idt &aid = arg.type().id();
    if(as_array(args).size() == 1 && (aid == ID_signedbv || aid == ID_integer))
    {
      // n zero bytes; a negative n raises ValueError
      const exprt n = typecast_exprt::conditional_cast(arg, i64);
      emit_conditional_exception(
        binary_relation_exprt{n, ID_lt, from_integer(0, i64)}, "ValueError");
      return exprt{struct_exprt{{n, build_list_data({}, data_type)}, bytes_t}};
    }
    if(
      as_array(args).size() == 1 && is_python_list_type(arg.type()) &&
      arg.type().id() == ID_struct)
    {
      const auto &comps = to_struct_type(arg.type()).components();
      const auto &arr_t = to_array_type(comps[1].type());
      const typet &elem_t = arr_t.element_type();
      const auto size = numeric_cast<std::size_t>(arr_t.size());
      if(
        size.has_value() &&
        (elem_t.id() == ID_signedbv || elem_t.id() == ID_unsignedbv ||
         elem_t.id() == ID_integer))
      {
        // each element must be in range(256)
        const member_exprt len{arg, "length", i64};
        const member_exprt data{arg, "data", arr_t};
        exprt::operandst out_of_range;
        exprt::operandst elems;
        for(std::size_t i = 0; i < *size; ++i)
        {
          const index_exprt v{data, from_integer(i, i64)};
          out_of_range.push_back(and_exprt{
            binary_relation_exprt{from_integer(i, i64), ID_lt, len},
            or_exprt{
              binary_relation_exprt{v, ID_lt, from_integer(0, elem_t)},
              binary_relation_exprt{v, ID_gt, from_integer(255, elem_t)}}});
          elems.push_back(typecast_exprt{v, u8});
        }
        emit_conditional_exception(disjunction(out_of_range), "ValueError");
        const auto bytes_size = numeric_cast<std::size_t>(data_type.size());
        if(bytes_size.has_value() && elems.size() <= *bytes_size)
          return exprt{struct_exprt{
            {len, build_list_data(std::move(elems), data_type)}, bytes_t}};
      }
    }
    if(is_python_string_type(arg.type()) && as_array(args).size() == 1)
    {
      // a str needs an encoding
      emit_conditional_exception(true_exprt{}, "TypeError");
    }
    // A tagged list or tuple (a list's element, a tuple's component): its
    // elements, each an int (or bool) in range(256); a non-int element
    // raises TypeError, an int out of range ValueError.
    const auto bytes_size = numeric_cast<std::size_t>(data_type.size());
    if(
      as_array(args).size() == 1 && is_python_value_type(arg.type()) &&
      bytes_size.has_value())
    {
      const exprt seq = python_value_is_sequence(arg);
      const dereference_exprt l = python_value_list(arg);
      const typet lt = python_list_type(python_value_type());
      const array_typet arr_t =
        to_array_type(to_struct_type(lt).components()[1].type());
      const auto size = numeric_cast<std::size_t>(arr_t.size());
      if(size.has_value() && *size <= *bytes_size)
      {
        const member_exprt len{l, "length", i64};
        const member_exprt data{l, "data", arr_t};
        exprt::operandst not_int, out_of_range, elems;
        for(std::size_t i = 0; i < *size; ++i)
        {
          const index_exprt e{data, from_integer(i, i64)};
          const exprt in =
            binary_relation_exprt{from_integer(i, i64), ID_lt, len};
          const exprt is_int = python_value_is(e, python_type_tagt::INT);
          const exprt is_bool = python_value_is(e, python_type_tagt::BOOL);
          not_int.push_back(
            and_exprt{in, not_exprt{or_exprt{is_int, is_bool}}});
          const exprt iv = python_value_int(e);
          out_of_range.push_back(and_exprt{
            in,
            is_int,
            or_exprt{
              binary_relation_exprt{iv, ID_lt, from_integer(0, iv.type())},
              binary_relation_exprt{iv, ID_gt, from_integer(255, iv.type())}}});
          elems.push_back(if_exprt{
            is_bool,
            typecast_exprt{
              notequal_exprt{
                python_value_bool(e), from_integer(0, signedbv_typet{32})},
              u8},
            typecast_exprt{iv, u8}});
        }
        emit_conditional_exception(
          and_exprt{seq, disjunction(not_int)}, "TypeError");
        emit_conditional_exception(
          and_exprt{seq, disjunction(out_of_range)}, "ValueError");
        return exprt{if_exprt{
          seq,
          struct_exprt{
            {len, build_list_data(std::move(elems), data_type)}, bytes_t},
          side_effect_expr_nondett{bytes_t, get_location(expr)}}};
      }
    }
    return side_effect_expr_nondett{bytes_t, get_location(expr)};
  }
  else if(func_name == "hash")
  {
    // The argument is evaluated; a list, dict, set or other unhashable
    // value raises TypeError.
    if(args.is_array() && !as_array(args).empty())
    {
      exprt arg = evaluate_once(convert_expression(*as_array(args).begin()));
      raise_if_unhashable(arg);
    }
    return side_effect_expr_nondett{python_int_type(), get_location(expr)};
  }
  // chr(n) → single-character string
  else if(func_name == "chr")
  {
    if(args.is_array() && !as_array(args).empty())
    {
      exprt code_point = convert_expression(*as_array(args).begin());
      // PLR §builtins: chr(i) requires an integer argument. A float
      // argument (e.g. chr(66.9)) raises TypeError. Emit the check
      // before any range check, and reject any non-integer numeric
      // type at conversion time.
      if(code_point.type().id() == ID_floatbv)
      {
        emit_conditional_exception(true_exprt{}, "TypeError");
      }
      // A bool is the int 0 or 1 (chr(True) is "\x01"); a value of
      // another type than an int (here a tagged value of a type other
      // than int and bool, see tagged_builtin_dispatch) raises TypeError.
      if(code_point.type().id() == ID_bool)
        code_point = typecast_exprt{code_point, python_int_type()};
      else if(
        code_point.type().id() != ID_signedbv &&
        code_point.type().id() != ID_unsignedbv &&
        code_point.type().id() != ID_integer)
      {
        if(code_point.type().id() != ID_floatbv)
          emit_conditional_exception(true_exprt{}, "TypeError");
        return side_effect_expr_nondett{
          python_string_type(), get_location(expr)};
      }
      // PLR §builtins: chr(i) raises ValueError when i is
      // outside [0, 0x10ffff]. Route through the
      // __exception_active model so try/except can catch it
      // (matches the test pattern `try: chr(-1); except
      // ValueError: pass`). Previously emitted as a property
      // check, which made the test report verification failed
      // even when the user explicitly handled the exception.
      {
        const symbolt *exc_sym =
          symbol_table.lookup("python::__exception_active");
        const symbolt *exc_type_sym =
          symbol_table.lookup("python::__exception_type");
        if(exc_sym != nullptr && exc_type_sym != nullptr)
        {
          exprt out_of_range = or_exprt{
            binary_relation_exprt{
              code_point, ID_lt, from_integer(0, code_point.type())},
            binary_relation_exprt{
              code_point, ID_gt, from_integer(0x10ffff, code_point.type())}};
          codet cond_raise = raise_if(out_of_range, "ValueError");
          cond_raise.add_source_location() = get_location(expr);
          pending_checks.push_back(std::move(cond_raise));
        }
      }
      typet str_type = python_string_type();
      if(use_smt_string_native)
      {
        // Native: chr(n) = cprover_string_smt_from_code_func(n) (str.from_code),
        // the single-char SMT String for code point n.
        const irep_idt fn{ID_cprover_string_from_code_func};
        if(symbol_table.lookup(fn) == nullptr)
        {
          symbolt fs{
            fn,
            mathematical_function_typet({integer_typet{}}, string_typet{}),
            "python"};
          fs.base_name = id2string(fn);
          symbol_table.add(fs);
        }
        function_application_exprt app{
          symbol_table.lookup_ref(fn).symbol_expr(),
          {typecast_exprt{code_point, integer_typet{}}}};
        app.type() = string_typet{};
        // SMT-LIB characters stop at 0x2FFFF (str.from_code is "" beyond),
        // whereas Python's code points go up to 0x10FFFF. A larger code
        // point yields an unconstrained one-character string.
        log_overapprox(
          "chr() of a native code point: a nondet character beyond 0x2FFFF");
        static unsigned chr_ctr = 0;
        const std::string nm = "__chr_beyond_smt_" + std::to_string(chr_ctr++);
        const irep_idt rid{qualify_name(nm)};
        if(symbol_table.lookup(rid) == nullptr)
        {
          symbolt sy{rid, string_typet{}, "python"};
          sy.base_name = nm;
          sy.is_lvalue = true;
          sy.is_state_var = true;
          symbol_table.add(sy);
        }
        const symbol_exprt r = symbol_table.lookup_ref(rid).symbol_expr();
        pending_checks.push_back(code_frontend_assignt{
          r, side_effect_expr_nondett{string_typet{}, get_location(expr)}});
        const exprt r_len = native_or_member_string_length(r);
        pending_checks.push_back(
          code_assumet{equal_exprt{r_len, from_integer(1, r_len.type())}});
        return if_exprt{
          binary_relation_exprt{
            code_point, ID_le, from_integer(0x2ffff, code_point.type())},
          std::move(app),
          r};
      }
      const auto &data_type = array_typet(
        unsignedbv_typet{8},
        from_integer(PYTHON_MAX_STRING_LENGTH, signedbv_typet{64}));
      exprt::operandst chars;

      // For constant code points, encode as UTF-8
      mp_integer cp_val;
      // Try to resolve variable code points via try_eval_double
      auto cp_dbl = try_eval_double(code_point);
      if(
        (code_point.is_constant() &&
         !to_integer(to_constant_expr(code_point), cp_val)) ||
        (cp_dbl.has_value() &&
         (cp_val = static_cast<long long>(cp_dbl.value()), true)))
      {
        long cp = cp_val.to_long();
        if(cp < 0x80)
        {
          chars.push_back(from_integer(cp, unsignedbv_typet{8}));
        }
        else if(cp < 0x800)
        {
          chars.push_back(from_integer(0xC0 | (cp >> 6), unsignedbv_typet{8}));
          chars.push_back(
            from_integer(0x80 | (cp & 0x3F), unsignedbv_typet{8}));
        }
        else if(cp < 0x10000)
        {
          chars.push_back(from_integer(0xE0 | (cp >> 12), unsignedbv_typet{8}));
          chars.push_back(
            from_integer(0x80 | ((cp >> 6) & 0x3F), unsignedbv_typet{8}));
          chars.push_back(
            from_integer(0x80 | (cp & 0x3F), unsignedbv_typet{8}));
        }
        else
        {
          chars.push_back(from_integer(0xF0 | (cp >> 18), unsignedbv_typet{8}));
          chars.push_back(
            from_integer(0x80 | ((cp >> 12) & 0x3F), unsignedbv_typet{8}));
          chars.push_back(
            from_integer(0x80 | ((cp >> 6) & 0x3F), unsignedbv_typet{8}));
          chars.push_back(
            from_integer(0x80 | (cp & 0x3F), unsignedbv_typet{8}));
        }
      }
      else
      {
        // Non-constant: single byte (truncated)
        chars.push_back(safe_typecast(code_point, unsignedbv_typet{8}));
      }

      // For constant code points, use python_string_literal
      if(code_point.is_constant())
      {
        std::string s;
        for(const auto &c : chars)
        {
          mp_integer v;
          if(!to_integer(to_constant_expr(c), v))
            s += static_cast<char>(v.to_long());
        }
        return python_string_literal(s);
      }
      // Non-constant: build pointer-based string whose content lives in a
      // real, symex-tracked symbol array. Storing the byte(s) in a genuine
      // object (rather than an inline literal temporary) lets symex resolve
      // the content pointer back to this array after the string is stored in
      // a variable and read again (the variable-indirection case); see the
      // symex content-pointer resolution (choice B) in
      // doc/architectural/python-string-phase2-backend-abstraction.md.
      array_typet at(
        unsignedbv_typet{8},
        from_integer(static_cast<long long>(chars.size()), signedbv_typet{64}));
      array_exprt arr(std::move(chars), at);

      static unsigned chr_ctr = 0;
      std::string cn = "__chr_content_" + std::to_string(chr_ctr++);
      std::string cq = qualify_name(cn);
      irep_idt ci{cq};
      if(symbol_table.lookup(ci) == nullptr)
      {
        symbolt cs{ci, at, "python"};
        cs.base_name = cn;
        cs.is_lvalue = true;
        cs.is_state_var = true;
        symbol_table.add(cs);
      }
      symbol_exprt content_sym = symbol_table.lookup_ref(ci).symbol_expr();
      pending_checks.push_back(code_frontend_assignt{content_sym, arr});

      exprt ptr = address_of_exprt(index_exprt(
        content_sym, from_integer(0, signedbv_typet{64}), unsignedbv_typet{8}));
      exprt length = from_integer(1LL, signedbv_typet{64});
      return struct_exprt{{length, ptr}, str_type};
    }
    return side_effect_expr_nondett{python_string_type(), get_location(expr)};
  }
  // ord(c) → integer code point of single character
  else if(func_name == "ord")
  {
    if(args.is_array() && !as_array(args).empty())
    {
      exprt arg = convert_expression(*as_array(args).begin());
      if(is_python_string_type(arg.type()))
      {
        // For constant strings, compute Unicode code point
        auto sv = extract_string_value(arg);
        if(sv.has_value())
        {
          const std::string &s = sv.value();
          // PLR §6.10: ord() expects a string of exactly ONE character.
          // For a constant operand we know the length precisely: an empty or
          // multi-character string raises TypeError. (Symbolic strings of
          // unknown length are not flagged -- we cannot prove a violation.)
          std::size_t cp_bytes = 0;
          if(!s.empty())
          {
            unsigned char c0 = static_cast<unsigned char>(s[0]);
            cp_bytes = c0 < 0xC0 ? 1 : c0 < 0xE0 ? 2 : c0 < 0xF0 ? 3 : 4;
          }
          if(s.empty() || s.size() != cp_bytes)
          {
            emit_conditional_exception(true_exprt{}, "TypeError");
            return side_effect_expr_nondett{
              python_int_type(), get_location(expr)};
          }
        }
        if(sv.has_value() && !sv.value().empty())
        {
          const std::string &s = sv.value();
          unsigned char c0 = static_cast<unsigned char>(s[0]);
          long cp = c0;
          if(c0 >= 0xC0 && c0 < 0xE0 && s.size() >= 2)
            cp = ((c0 & 0x1F) << 6) | (static_cast<unsigned char>(s[1]) & 0x3F);
          else if(c0 >= 0xE0 && c0 < 0xF0 && s.size() >= 3)
            cp = ((c0 & 0x0F) << 12) |
                 ((static_cast<unsigned char>(s[1]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(s[2]) & 0x3F);
          else if(c0 >= 0xF0 && s.size() >= 4)
            cp = ((c0 & 0x07) << 18) |
                 ((static_cast<unsigned char>(s[1]) & 0x3F) << 12) |
                 ((static_cast<unsigned char>(s[2]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(s[3]) & 0x3F);
          return from_integer(cp, python_int_type());
        }
        // Symbolic: a string that is not exactly one character long raises
        // TypeError.
        if(!sv.has_value() && arg.type().id() != ID_string)
        {
          // A refined string holds UTF-8 bytes: its first byte gives the
          // length of the first character, and the character's bytes its
          // code point. The bytes are read with char_at, from the string
          // solver (a dereference of the data pointer does not read the
          // solver's characters).
          const unsignedbv_typet u8{8};
          const signedbv_typet i64{64};
          const exprt view = string_struct_view(arg);
          const irep_idt fn{ID_cprover_string_char_at_func};
          if(symbol_table.lookup(fn) == nullptr)
          {
            symbolt fs{
              fn,
              mathematical_function_typet({view.type(), i64}, u8),
              "python"};
            fs.base_name = id2string(fn);
            symbol_table.add(fs);
          }
          auto byte = [&](int i) -> exprt
          {
            function_application_exprt app{
              symbol_table.lookup_ref(fn).symbol_expr(),
              {view, from_integer(i, i64)}};
            app.type() = u8;
            static unsigned ctr = 0;
            const std::string nm = "__ord_byte_" + std::to_string(ctr++);
            const irep_idt id{qualify_name(nm)};
            if(symbol_table.lookup(id) == nullptr)
            {
              symbolt sy{id, u8, "python"};
              sy.base_name = nm;
              sy.is_lvalue = true;
              sy.is_state_var = true;
              symbol_table.add(sy);
            }
            const symbol_exprt b = symbol_table.lookup_ref(id).symbol_expr();
            pending_checks.push_back(code_frontend_assignt{b, app});
            return typecast_exprt{b, i64};
          };
          const exprt b0 = byte(0);
          auto below = [&](const exprt &b, int bound) {
            return binary_relation_exprt{b, ID_lt, from_integer(bound, i64)};
          };
          // A string that is not one character raises TypeError.
          const exprt len = native_or_member_string_length(arg);
          emit_conditional_exception(
            notequal_exprt{
              refined_code_point_count(arg, get_location(expr)),
              from_integer(1, i64)},
            "TypeError");
          // the low bits of byte i, shifted into place
          auto bits = [&](const exprt &b, int mask, int shift) -> exprt
          {
            return shl_exprt{
              bitand_exprt{b, from_integer(mask, i64)},
              from_integer(shift, i64)};
          };
          const exprt b1 = byte(1), b2 = byte(2), b3 = byte(3);
          // some character beyond ASCII
          static unsigned beyond_ctr = 0;
          const std::string bnm =
            "__ord_beyond_" + std::to_string(beyond_ctr++);
          const irep_idt bid{qualify_name(bnm)};
          if(symbol_table.lookup(bid) == nullptr)
          {
            symbolt sy{bid, i64, "python"};
            sy.base_name = bnm;
            sy.is_lvalue = true;
            sy.is_state_var = true;
            symbol_table.add(sy);
          }
          const symbol_exprt beyond =
            symbol_table.lookup_ref(bid).symbol_expr();
          pending_checks.push_back(code_frontend_assignt{
            beyond, side_effect_expr_nondett{i64, get_location(expr)}});
          pending_checks.push_back(code_assumet{and_exprt{
            binary_relation_exprt{beyond, ID_ge, from_integer(0x80, i64)},
            binary_relation_exprt{
              beyond, ID_le, from_integer(0x10FFFF, i64)}}});
          const exprt cp = if_exprt{
            equal_exprt{len, from_integer(1, i64)},
            if_exprt{below(b0, 0x80), b0, exprt{beyond}},
            if_exprt{
              equal_exprt{len, from_integer(2, i64)},
              bitor_exprt{bits(b0, 0x1F, 6), bits(b1, 0x3F, 0)},
              if_exprt{
                equal_exprt{len, from_integer(3, i64)},
                bitor_exprt{
                  bitor_exprt{bits(b0, 0x0F, 12), bits(b1, 0x3F, 6)},
                  bits(b2, 0x3F, 0)},
                bitor_exprt{
                  bitor_exprt{bits(b0, 0x07, 18), bits(b1, 0x3F, 12)},
                  bitor_exprt{bits(b2, 0x3F, 6), bits(b3, 0x3F, 0)}}}}};
          return safe_typecast(cp, python_int_type());
        }
        if(!sv.has_value())
        {
          const exprt len = native_or_member_string_length(arg);
          emit_conditional_exception(
            or_exprt{
              equal_exprt{len, from_integer(0, len.type())},
              binary_relation_exprt{len, ID_gt, from_integer(1, len.type())}},
            "TypeError");
        }
        // Symbolic: return first byte
        if(use_smt_string_native && arg.type().id() == ID_string)
        {
          // Native: ord(s) lowers via the GENERIC to_code id to (str.to_code s)
          // [Int]; Direction B typecasts to the Python int type.
          const irep_idt fn{ID_cprover_string_to_code_func};
          if(symbol_table.lookup(fn) == nullptr)
          {
            symbolt fs{
              fn,
              mathematical_function_typet({arg.type()}, integer_typet{}),
              "python"};
            fs.base_name = id2string(fn);
            symbol_table.add(fs);
          }
          function_application_exprt app{
            symbol_table.lookup_ref(fn).symbol_expr(), {arg}};
          app.type() = integer_typet{};
          return typecast_exprt{std::move(app), python_int_type()};
        }
        // The string struct's "data" component is a char pointer (see
        // python_string_struct_def), so read the first byte via *(data + 0).
        // An array-typed member access here would be ill-typed and trip
        // simplify_member's component-type DATA_INVARIANT. Mirrors the is*()
        // first-byte read in python_converter_call_string_methods.
        member_exprt data_ptr{
          arg, "data", pointer_typet{unsignedbv_typet{8}, 64}};
        exprt byte0 = dereference_exprt{
          plus_exprt{data_ptr, from_integer(0, signedbv_typet{64})}};
        return safe_typecast(byte0, python_int_type());
      }
    }
    return side_effect_expr_nondett{python_int_type(), get_location(expr)};
  }
  // complex(real, imag) — return struct with real/imag fields
  else if(func_name == "complex")
  {
    struct_typet::componentst comps;
    comps.push_back(struct_typet::componentt{"real", double_type()});
    comps.push_back(struct_typet::componentt{"imag", double_type()});
    struct_typet complex_type{comps};
    complex_type.set_tag("python_complex");

    // PLR §6.10.1 argument validation. complex() accepts at most two
    // positional args and the keywords real/imag; the argument must be a
    // number or string (bytes/bytearray are rejected). Surface the
    // CPython TypeErrors before building a value so `try/except
    // TypeError` works.
    {
      const jsont &kws = json_member(expr, "keywords");
      std::size_t n_pos = 0;
      bool has_starred = false;
      if(args.is_array())
        for(const auto &a : as_array(args))
        {
          if(is_node_type(a, "Starred"))
            has_starred = true;
          else
            ++n_pos;
        }
      bool type_error = false;
      // Unknown keyword, or a keyword that duplicates a positional arg
      // (positional binds real then imag).
      if(kws.is_array() && !has_starred)
      {
        bool have_real_kw = false, have_imag_kw = false;
        for(const auto &kw : as_array(kws))
        {
          const jsont &an = json_member(kw, "arg");
          if(an.is_null()) // **kwargs spread — can't validate statically
            continue;
          std::string kn = json_string(an);
          if(kn != "real" && kn != "imag")
            type_error = true;
          else if(kn == "real")
            have_real_kw = true;
          else
            have_imag_kw = true;
        }
        if((n_pos >= 1 && have_real_kw) || (n_pos >= 2 && have_imag_kw))
          type_error = true;
      }
      // bytes / bytearray argument (modelled as a list of unsignedbv[8],
      // or a direct bytes()/bytearray() constructor call).
      if(!type_error && n_pos >= 1 && args.is_array())
      {
        const jsont &a0 = *as_array(args).begin();
        if(
          is_node_type(a0, "Bytes") ||
          (is_node_type(a0, "Call") &&
           is_node_type(json_member(a0, "func"), "Name") &&
           (json_string(json_member(json_member(a0, "func"), "id")) ==
              "bytes" ||
            json_string(json_member(json_member(a0, "func"), "id")) ==
              "bytearray")))
          type_error = true;
        else
        {
          std::vector<codet> saved_pc;
          saved_pc.swap(pending_checks);
          exprt e0 = convert_expression(a0);
          saved_pc.swap(pending_checks);
          if(is_python_list_type(e0.type()))
          {
            const auto &lt = to_struct_type(e0.type());
            if(lt.components().size() >= 2)
            {
              const auto &dt = to_array_type(lt.components()[1].type());
              if(
                dt.element_type().id() == ID_unsignedbv &&
                to_unsignedbv_type(dt.element_type()).get_width() == 8)
                type_error = true;
            }
          }
        }
      }
      // PLR §6.10.1 second-argument rules:
      //  * complex() can't take a second arg if the first is a string
      //    (complex("1", 2) -> TypeError);
      //  * the second argument must be a number, not str/bytes
      //    (complex(1, "2") / complex(1, b"2") -> TypeError).
      // The bytes/bytearray FIRST-arg case is handled above; here we add
      // the string-first-with-second and the str/bytes-second cases.
      if(!type_error && args.is_array())
      {
        std::vector<const jsont *> pos;
        for(const auto &a : as_array(args))
          if(!is_node_type(a, "Starred"))
            pos.push_back(&a);
        auto str_arg = [&](const jsont &a) -> bool
        {
          if(is_node_type(a, "Str"))
            return true;
          std::vector<codet> saved_pc2;
          saved_pc2.swap(pending_checks);
          exprt e = convert_expression(a);
          saved_pc2.swap(pending_checks);
          return is_python_string_type(e.type());
        };
        auto bytes_arg = [&](const jsont &a) -> bool
        {
          if(is_node_type(a, "Bytes"))
            return true;
          std::vector<codet> saved_pc2;
          saved_pc2.swap(pending_checks);
          exprt e = convert_expression(a);
          saved_pc2.swap(pending_checks);
          if(is_python_list_type(e.type()))
          {
            const auto &lt = to_struct_type(e.type());
            if(lt.components().size() >= 2)
            {
              const auto &dt = to_array_type(lt.components()[1].type());
              if(
                dt.element_type().id() == ID_unsignedbv &&
                to_unsignedbv_type(dt.element_type()).get_width() == 8)
                return true;
            }
          }
          return false;
        };
        if(
          pos.size() >= 2 &&
          (str_arg(*pos[0]) || str_arg(*pos[1]) || bytes_arg(*pos[1])))
          type_error = true;
        // PLR §6.10.1: complex() takes at most two positional args
        // (complex(1, 2, 3) -> TypeError). Only explicit non-starred
        // positionals are counted, so complex(*args) stays unflagged.
        if(pos.size() > 2)
          type_error = true;
      }
      if(type_error)
      {
        emit_conditional_exception(true_exprt{}, "TypeError");
        return side_effect_expr_nondett{complex_type, get_location(expr)};
      }
    }

    // Helper: turn an argument expression into a (real, imag)
    // pair of double exprts, consistent with PLR §6.10.1's
    // complex constructor semantics:
    //   - complex c → (c.real, c.imag)
    //   - bool / int / float / unwrapped numeric → (value, 0)
    //   - constant string "1+2j" → parsed (real, imag); only
    //     valid as the sole positional arg per CPython, but
    //     we accept it here too for the keyword-form
    //     'complex(real="...")'.
    auto to_complex_parts = [&](const exprt &arg) -> std::pair<exprt, exprt>
    {
      // python_complex struct → unpack fields directly.
      if(
        arg.type().id() == ID_struct &&
        to_struct_type(arg.type()).get_tag() == "python_complex")
      {
        return {
          member_exprt{arg, "real", double_type()},
          member_exprt{arg, "imag", double_type()}};
      }
      // PLR §6.10.1: a class instance is converted via the numeric
      // dunders, in CPython's priority order __complex__ > __float__ >
      // __index__. The dunder must return the right type, else TypeError
      // (e.g. __complex__ returning a float). We materialise the call into
      // a temp and read its result.
      if(
        arg.type().id() == ID_struct &&
        to_struct_type(arg.type()).get_tag() != "python_complex")
      {
        std::string tag = id2string(to_struct_type(arg.type()).get_tag());
        std::string cls =
          tag.compare(0, 13, "python_class_") == 0 ? tag.substr(13) : tag;
        for(const char *dn : {"__complex__", "__float__", "__index__"})
        {
          const symbolt *m = nullptr;
          for(const auto &pfx :
              {"python::" + tag + "::" + dn, "python::" + cls + "::" + dn})
          {
            m = symbol_table.lookup(irep_idt{pfx});
            if(m != nullptr)
              break;
          }
          if(m == nullptr || m->type.id() != ID_code)
            continue;
          const typet &rt = to_code_type(m->type).return_type();
          const bool is_complex_rt =
            rt.id() == ID_struct &&
            to_struct_type(rt).get_tag() == "python_complex";
          const bool is_float_rt = rt.id() == ID_floatbv;
          const bool is_int_rt = rt.id() == ID_signedbv ||
                                 rt.id() == ID_unsignedbv ||
                                 rt.id() == ID_bool || rt.id() == ID_integer;
          const bool is_str_rt = is_python_string_type(rt);
          // PLR: the dunder must return the protocol's type. A wrong
          // return type (e.g. __complex__ -> float, __float__ -> str)
          // raises TypeError. Only flag KNOWN-incompatible types so an
          // unannotated / python_value return falls through soundly.
          bool wrong_type = false;
          if(std::string(dn) == "__complex__")
            wrong_type = is_str_rt || is_float_rt || is_int_rt;
          else if(std::string(dn) == "__float__")
            wrong_type = is_str_rt;
          else // __index__
            wrong_type = is_str_rt || is_float_rt;
          if(wrong_type)
          {
            emit_conditional_exception(true_exprt{}, "TypeError");
            return {safe_zero(double_type()), safe_zero(double_type())};
          }
          static unsigned cdx = 0;
          std::string tn = "__complex_dunder_" + std::to_string(cdx++);
          irep_idt tid{qualify_name(tn)};
          if(symbol_table.lookup(tid) == nullptr)
          {
            symbolt ts{tid, rt, "python"};
            ts.base_name = tn;
            ts.is_lvalue = true;
            ts.is_state_var = true;
            symbol_table.add(ts);
          }
          symbol_exprt tmp = symbol_table.lookup_ref(tid).symbol_expr();
          pending_checks.push_back(code_frontend_assignt{
            tmp,
            side_effect_expr_function_callt{
              m->symbol_expr(),
              {address_of_exprt{arg}},
              rt,
              get_location(expr)}});
          if(is_complex_rt)
            return {
              member_exprt{tmp, "real", double_type()},
              member_exprt{tmp, "imag", double_type()}};
          if(is_float_rt)
            return {tmp, safe_zero(double_type())};
          if(is_int_rt)
            return {
              safe_typecast(tmp, double_type()), safe_zero(double_type())};
          // python_value / unknown numeric return: unwrap to double.
          return {unwrap_value(tmp, double_type()), safe_zero(double_type())};
        }
      }
      // Float: (value, 0).
      if(arg.type().id() == ID_floatbv)
        return {arg, safe_zero(double_type())};
      // Bool / int / unwrapped numeric: try_eval_double then
      // fall back to constant typecast.
      auto ev = try_eval_double(arg);
      ieee_floatt fv{
        ieee_float_spect::double_precision(),
        ieee_floatt::rounding_modet::ROUND_TO_EVEN};
      if(ev.has_value())
      {
        fv.from_double(ev.value());
        return {fv.to_expr(), safe_zero(double_type())};
      }
      if(arg.is_constant())
      {
        mp_integer iv;
        if(!to_integer(to_constant_expr(arg), iv))
        {
          fv.from_integer(iv);
          return {fv.to_expr(), safe_zero(double_type())};
        }
      }
      // Symbolic numeric: typecast to double for the real part.
      if(
        arg.type().id() == ID_signedbv || arg.type().id() == ID_unsignedbv ||
        arg.type().id() == ID_bool || arg.type().id() == ID_integer)
      {
        return {safe_typecast(arg, double_type()), safe_zero(double_type())};
      }
      // Fallback: zero.
      return {safe_zero(double_type()), safe_zero(double_type())};
    };

    exprt real_val = safe_zero(double_type());
    exprt imag_val = safe_zero(double_type());
    bool imag_is_complex = false;
    if(args.is_array())
    {
      auto it = as_array(args).begin();
      if(it != as_array(args).end())
      {
        exprt arg = convert_expression(*it);
        // PLR §6.10.1: complex(str) parses a string like
        // "1+2j" / "(1-2j)" into the python_complex struct.
        // Only valid as the sole positional arg. Use
        // extract_string_value so a variable holding a constant string
        // (e.g. `s = "5+6j"; complex(s)`) is parsed too, not just a
        // string literal; a truly symbolic string falls through.
        if(is_python_string_type(arg.type()))
        {
          if(auto svopt = extract_string_value(arg); svopt.has_value())
          {
            const std::string &sv = svopt.value();
            if(auto cv_pair = parse_python_complex_string(sv);
               cv_pair.has_value())
            {
              ieee_floatt real_f{
                ieee_float_spect::double_precision(),
                ieee_floatt::rounding_modet::ROUND_TO_EVEN};
              real_f.from_double(cv_pair->first);
              ieee_floatt imag_f{
                ieee_float_spect::double_precision(),
                ieee_floatt::rounding_modet::ROUND_TO_EVEN};
              imag_f.from_double(cv_pair->second);
              return struct_exprt{
                {real_f.to_expr(), imag_f.to_expr()}, complex_type};
            }
            // Malformed string → ValueError, matching CPython.
            emit_value_error(false_exprt{});
            return side_effect_expr_nondett{complex_type, get_location(expr)};
          }
        }
        auto parts = to_complex_parts(arg);
        // Default contribution to result: real += parts.real,
        // imag += parts.imag (initial). Combined below with
        // the second arg.
        real_val = parts.first;
        imag_val = parts.second;
        ++it;
      }
      if(it != as_array(args).end())
      {
        exprt arg = convert_expression(*it);
        if(
          arg.type().id() == ID_struct &&
          to_struct_type(arg.type()).get_tag() == "python_complex")
        {
          imag_is_complex = true;
        }
        auto parts = to_complex_parts(arg);
        // PLR §6.10.1: result = real_arg + imag_arg * j.
        // For real_arg = a + bj (complex) and imag_arg = c + dj
        // (complex): result = a + bj + (c + dj)*j = (a - d) +
        // (b + c)j.
        // For non-complex imag_arg = c (d=0): result = a + (b+c)j.
        // For complex imag_arg only: result.real -= imag.imag,
        // result.imag += imag.real.
        // For non-complex imag_arg: result.imag += imag.real.
        //
        // Signed-zero care: the imag accumulator is seeded to +0.0
        // (the imag of a real first arg), and IEEE `+0.0 + (-0.0)`
        // is `+0.0`, which would drop the sign of complex(x, -0.0).
        // CPython sets imag=b directly for a real first arg, so when
        // the accumulator is exactly +0.0 take the addend as-is.
        auto add_keep_sign = [](const exprt &acc, const exprt &addend) -> exprt
        {
          if(acc.is_constant() && acc.type().id() == ID_floatbv)
          {
            ieee_float_valuet v{to_constant_expr(acc)};
            if(v.is_zero() && !v.get_sign())
              return addend;
          }
          return plus_exprt{acc, addend};
        };
        if(imag_is_complex)
        {
          // real -= imag.imag
          real_val = minus_exprt{real_val, parts.second};
          // imag += imag.real
          imag_val = add_keep_sign(imag_val, parts.first);
        }
        else
        {
          // imag += imag (which is parts.first, the real part of
          // the second arg's number).
          imag_val = add_keep_sign(imag_val, parts.first);
        }
      }
    }
    // PLR §6.10.1: complex(real=N, imag=M) — keyword-only
    // call. The constructor accepts 'real' and 'imag' as
    // named keywords (only with no positional second arg).
    // Walk the call's keywords and replace real_val /
    // imag_val from any matches.
    {
      const jsont &kws = json_member(expr, "keywords");
      if(kws.is_array())
      {
        bool kw_imag_is_complex = false;
        std::pair<exprt, exprt> kw_real_parts{
          safe_zero(double_type()), safe_zero(double_type())};
        std::pair<exprt, exprt> kw_imag_parts{
          safe_zero(double_type()), safe_zero(double_type())};
        bool have_kw_real = false;
        bool have_kw_imag = false;
        for(const auto &kw : as_array(kws))
        {
          std::string kn = json_string(json_member(kw, "arg"));
          if(kn != "real" && kn != "imag")
            continue;
          const jsont &kw_val_node = json_member(kw, "value");
          // String 'real="1+2j"' — parse like the positional
          // string-arg path.
          if(kn == "real" && is_node_type(kw_val_node, "Constant"))
          {
            const jsont &cv = json_member(kw_val_node, "value");
            if(cv.is_string())
            {
              if(auto cv_pair = parse_python_complex_string(cv.value);
                 cv_pair.has_value())
              {
                ieee_floatt real_f{
                  ieee_float_spect::double_precision(),
                  ieee_floatt::rounding_modet::ROUND_TO_EVEN};
                real_f.from_double(cv_pair->first);
                ieee_floatt imag_f{
                  ieee_float_spect::double_precision(),
                  ieee_floatt::rounding_modet::ROUND_TO_EVEN};
                imag_f.from_double(cv_pair->second);
                kw_real_parts = {real_f.to_expr(), imag_f.to_expr()};
                have_kw_real = true;
                continue;
              }
            }
          }
          exprt kv = convert_expression(kw_val_node);
          bool kv_is_complex =
            (kv.type().id() == ID_struct &&
             to_struct_type(kv.type()).get_tag() == "python_complex");
          auto parts = to_complex_parts(kv);
          if(kn == "real")
          {
            kw_real_parts = parts;
            have_kw_real = true;
          }
          else
          {
            kw_imag_parts = parts;
            kw_imag_is_complex = kv_is_complex;
            have_kw_imag = true;
          }
        }
        if(have_kw_real || have_kw_imag)
        {
          // Restart the computation with kw values overriding
          // any positional defaults that came before.
          real_val =
            have_kw_real ? kw_real_parts.first : safe_zero(double_type());
          imag_val =
            have_kw_real ? kw_real_parts.second : safe_zero(double_type());
          if(have_kw_imag)
          {
            if(kw_imag_is_complex)
            {
              real_val = minus_exprt{real_val, kw_imag_parts.second};
              imag_val = plus_exprt{imag_val, kw_imag_parts.first};
            }
            else
            {
              imag_val = plus_exprt{imag_val, kw_imag_parts.first};
            }
          }
        }
      }
    }
    return struct_exprt{{real_val, imag_val}, complex_type};
  }
  // PLR §8.5: collections.defaultdict / Counter constructor.
  // Either form:
  //   defaultdict(factory)            - bare-name from `from collections
  //                                     import defaultdict`
  //   collections.defaultdict(factory) - module-qualified
  //   col.defaultdict(factory)        - module alias
  // We model both as an empty dict, and remember the receiving
  // variable's factory so subsequent missing-key reads return
  // the factory's zero value instead of raising KeyError.
  // (defaultdict_factories registration happens in convert_assign
  // because we don't know the assignment target here; see the
  // _defaultdict_factory_pending hint we attach to the result.)
  // Counter is NOT lowered here: Counter(iterable) counts the iterable's
  // elements, which the library class models exactly (an empty dict here
  // ignored the iterable -- `Counter([4, 4])[4] == 0` was proved).
  else if(
    collections_imports.count(func_name) > 0 &&
    collections_imports[func_name] == "defaultdict")
  {
    // Determine factory and corresponding value type.
    std::string factory;
    if(collections_imports[func_name] == "Counter")
      factory = "int"; // Counter values default to 0
    else if(args.is_array() && !as_array(args).empty())
    {
      const jsont &fa = *as_array(args).begin();
      if(is_node_type(fa, "Name"))
        factory = json_string(json_member(fa, "id"));
      else if(is_node_type(fa, "Constant"))
      {
        const jsont &cv = json_member(fa, "value");
        if(cv.is_null())
          factory = ""; // defaultdict(None) → plain dict
      }
    }
    typet val_type = python_int_type();
    if(factory == "str")
      val_type = python_string_type();
    else if(factory == "list")
      val_type = python_list_type(python_int_type());
    else if(factory == "float")
      val_type = double_type();
    typet dict_type = python_dict_type(python_string_type(), val_type);
    exprt empty = safe_zero(dict_type);
    pending_defaultdict_factory = factory;
    return empty;
  }
  // PLib stdtypes: set(iterable) — deduplicate elements
  else if(func_name == "dict")
  {
    const jsont &keywords = json_member(expr, "keywords");
    const bool has_keywords =
      keywords.is_array() && !as_array(keywords).empty();
    // dict(mapping) or dict(iterable of pairs)
    if(args.is_array() && as_array(args).size() == 1 && !has_keywords)
    {
      const exprt arg = convert_expression(*as_array(args).begin());
      // a copy of the dict
      if(is_python_dict_type(arg.type()))
        return arg;
      if(is_python_list_type(arg.type()))
      {
        exprt d = dict_of_pairs(arg, get_location(expr));
        if(d.is_not_nil())
          return d;
      }
    }
    // dict(a=1, b=2) — construct from keyword arguments
    if(has_keywords && (!args.is_array() || as_array(args).empty()))
    {
      typet dict_type =
        python_dict_type(python_string_type(), python_int_type());
      // Determine value type from first keyword
      exprt first_val =
        convert_expression(json_member(*as_array(keywords).begin(), "value"));
      dict_type = python_dict_type(python_string_type(), first_val.type());
      const auto &dict_st = to_struct_type(dict_type);
      const auto &keys_arr_type = to_array_type(dict_st.components()[1].type());
      const auto &vals_arr_type = to_array_type(dict_st.components()[2].type());

      exprt::operandst keys, vals;
      for(const auto &kw : as_array(keywords))
      {
        std::string kname = json_string(json_member(kw, "arg"));
        exprt kval = convert_expression(json_member(kw, "value"));
        // Native: intern the key to a string-id handle (the dict()
        // constructor's kwargs twin of the call-site packing fix).
        keys.push_back(coerce_element(
          python_string_literal(kname), keys_arr_type.element_type()));
        if(kval.type() != vals_arr_type.element_type())
          kval = coerce_element(kval, vals_arr_type.element_type());
        vals.push_back(kval);
      }
      while(keys.size() < PYTHON_MAX_DICT_SIZE)
      {
        keys.push_back(safe_zero(keys_arr_type.element_type()));
        vals.push_back(safe_zero(vals_arr_type.element_type()));
      }
      return struct_exprt{
        {from_integer(
           static_cast<long long>(as_array(keywords).size()),
           python_int_type()),
         build_list_data(std::move(keys), keys_arr_type),
         build_list_data(std::move(vals), vals_arr_type)},
        dict_type};
    }
    // dict() with no args — empty dict
    if(!args.is_array() || as_array(args).empty())
    {
      typet dict_type =
        python_dict_type(python_string_type(), python_int_type());
      return safe_zero(dict_type);
    }
    return side_effect_expr_nondett{
      python_dict_type(python_string_type(), python_int_type()),
      get_location(expr)};
  }
  else if(func_name == "set")
  {
    if(args.is_array() && !as_array(args).empty())
    {
      exprt arg = convert_expression(*as_array(args).begin());
      // PLR §6.10.2: set(constant_string) — fold to a bitmap
      // with one bit per unique character. The bit positions
      // are arbitrary (we use 0..N-1), since the only ops we
      // support on string-set values are popcount(len) and
      // truthiness (== empty). For larger consumer ops with
      // string-set, fall back to nondet.
      if(is_python_string_type(arg.type()))
      {
        auto sv = extract_string_value(arg);
        if(!sv.has_value() && arg.id() == ID_symbol)
        {
          auto it = string_constants.find(to_symbol_expr(arg).get_identifier());
          if(it != string_constants.end())
            sv = it->second;
        }
        if(sv.has_value())
        {
          std::set<char> uniq(sv.value().begin(), sv.value().end());
          std::size_t n = uniq.size();
          if(n <= 64)
          {
            // Build bitmap with bits 0..n-1 set: (1 << n) - 1
            // (using uint128 trick for n=64).
            std::uint64_t bm = n == 64
                                 ? ~static_cast<std::uint64_t>(0)
                                 : ((static_cast<std::uint64_t>(1) << n) - 1);
            return struct_exprt{
              {from_integer(bm, unsignedbv_typet{64}),
               from_integer(0, signedbv_typet{64})},
              python_set_type()};
          }
        }
      }
      // PLR §6.10.2: set(list_of_ints) — build a bitmap-set so it
      // interoperates with set literals {1,2,3} and the binary
      // operators (|, &, -, ^). For non-int element types we
      // fall through to the legacy list-backed path.
      if(
        is_python_list_type(arg.type()) &&
        to_array_type(to_struct_type(arg.type()).components()[1].type())
            .element_type()
            .id() == ID_signedbv &&
        !is_python_string_handle_type(
          to_array_type(to_struct_type(arg.type()).components()[1].type())
            .element_type()))
      {
        const auto &list_st = to_struct_type(arg.type());
        const auto &data_type = to_array_type(list_st.components()[1].type());
        member_exprt src_data{arg, "data", data_type};
        member_exprt src_len{arg, "length", signedbv_typet{64}};

        // Build the bitmap by OR-ing 1 << data[i] for each
        // i in [0, length).
        static unsigned bm_set_ctr = 0;
        std::string bm_name = "__set_bm_" + std::to_string(bm_set_ctr++);
        std::string bm_qname = qualify_name(bm_name);
        irep_idt bm_id{bm_qname};
        if(symbol_table.lookup(bm_id) == nullptr)
        {
          symbolt bm_sym{bm_id, unsignedbv_typet{64}, "python"};
          bm_sym.base_name = bm_name;
          bm_sym.is_lvalue = true;
          bm_sym.is_state_var = true;
          symbol_table.add(bm_sym);
        }
        symbol_exprt bm = symbol_table.lookup_ref(bm_id).symbol_expr();
        pending_checks.push_back(
          code_frontend_assignt{bm, from_integer(0, unsignedbv_typet{64})});
        for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
        {
          exprt idx = from_integer(i, signedbv_typet{64});
          exprt elem = index_exprt{src_data, idx};
          // An element that is actually included (idx < src_len) must lie in
          // the bitmap range, else `1 << elem` drops it silently (unsound).
          emit_set_range_guard(
            pending_checks,
            elem,
            get_location(expr),
            binary_relation_exprt{idx, ID_lt, src_len});
          // shift = 1 << elem (as unsigned 64).
          exprt shift_amt = typecast_exprt{elem, unsignedbv_typet{64}};
          exprt one_shifted =
            shl_exprt{from_integer(1, unsignedbv_typet{64}), shift_amt};
          pending_checks.push_back(code_ifthenelset{
            binary_relation_exprt{idx, ID_lt, src_len},
            code_frontend_assignt{bm, bitor_exprt{bm, one_shifted}}});
        }
        return struct_exprt{
          {bm, from_integer(0, signedbv_typet{64})}, python_set_type()};
      }
      // (a set held in a list: a set of the same elements)
      if(is_python_list_type(arg.type()))
      {
        const std::string ck = container_kind_through_pointer(arg);
        if(ck == "set" || ck == "frozenset")
        {
          exprt copy = arg;
          copy.set("#python_frozenset", false);
          copy.set("#python_set_semantic", true);
          return copy;
        }
        return set_of_list(arg, get_location(expr));
      }
    }
    // PLR 4.10.2: set(iterable) has the iterable's elements. An argument
    // not expanded above (a dict, a str that is not constant, a set, an
    // instance) gives some set: the empty set it gave made
    // `set(t) == {1, 2, 3}` of a tuple false (a false proof).
    if(args.is_array() && !as_array(args).empty())
    {
      const exprt arg = convert_expression(*as_array(args).begin());
      if(is_python_set_type(arg.type()))
        return arg;
      const auto &set_st = python_set_struct_def();
      exprt::operandst ops;
      for(const auto &c : set_st.components())
        ops.push_back(
          c.get_name() == "bitmap"
            ? exprt{side_effect_expr_nondett{c.type(), get_location(expr)}}
            : safe_zero(c.type()));
      return struct_exprt{std::move(ops), python_set_type()};
    }
    // set() with no argument: the empty set (bitmap=0, offset=0), so the
    // set-op and set-compare fast paths fire (they require python_set_type
    // on both sides).
    {
      typet st_t = python_set_type();
      // Build a constant struct with the underlying field types.
      // python_set_struct_def() gives us { bitmap: u64, offset: i64 }.
      const auto &set_st = python_set_struct_def();
      exprt::operandst zeros;
      for(const auto &c : set_st.components())
        zeros.push_back(safe_zero(c.type()));
      return struct_exprt{std::move(zeros), st_t};
    }
  }
  // tuple() — tuple(iterable). PLR §6.10: a tuple with the same elements as the
  // iterable. Fixed-arity python_tuple can only represent a KNOWN length, so
  // fold when the argument resolves to a constant list/tuple (directly, or a
  // Name via list_literals/tuple_literals). Otherwise return nullopt so the
  // known_nondet_builtins fallback applies (previously ALL tuple() calls fell
  // there -> `tuple(xs).index(v)` never raised, a false proof / imprecision).
  else if(func_name == "tuple")
  {
    if(args.is_array() && !as_array(args).empty())
    {
      exprt arg = convert_expression(*as_array(args).begin());
      // Already a tuple: identity.
      if(is_python_tuple_type(arg.type()))
        return arg;
      // Resolve a Name to a tracked constant list literal.
      const exprt *cl = nullptr;
      if(arg.id() == ID_struct && is_python_list_type(arg.type()))
        cl = &arg;
      else if(arg.id() == ID_symbol)
      {
        auto it = list_literals.find(to_symbol_expr(arg).get_identifier());
        if(
          it != list_literals.end() && it->second.id() == ID_struct &&
          is_python_list_type(it->second.type()))
          cl = &it->second;
      }
      if(
        cl != nullptr && cl->operands().size() >= 2 &&
        cl->operands()[0].is_constant() && cl->operands()[1].id() == ID_array)
      {
        mp_integer n;
        if(
          !to_integer(to_constant_expr(cl->operands()[0]), n) && n >= 0 &&
          n <= (long)PYTHON_MAX_LIST_LENGTH)
        {
          const exprt::operandst &data = cl->operands()[1].operands();
          const typet &et =
            to_array_type(to_struct_type(cl->type()).components()[1].type())
              .element_type();
          struct_typet::componentst comps;
          exprt::operandst vals;
          const long nl = n.to_long();
          for(long i = 0; i < nl && i < (long)data.size(); i++)
          {
            comps.push_back(
              struct_typet::componentt{"_" + std::to_string(i), et});
            vals.push_back(data[i]);
          }
          struct_typet tt{comps};
          tt.set_tag("python_tuple");
          return struct_exprt{std::move(vals), tt};
        }
      }
      // PLR 4.6.5: the tuple of the list's elements, of a length known only
      // at run time: boxed (box_tuple's layout, list[python_value]), a copy
      // of the list's elements.
      if(is_python_list_type(arg.type()))
      {
        const auto &dt =
          to_array_type(to_struct_type(arg.type()).components()[1].type());
        const exprt pvl = is_python_value_type(dt.element_type())
                            ? arg
                            : rebuild_list_as_pv(arg);
        const typet lt = python_list_type(python_value_type());
        static unsigned tuple_of_ctr = 0;
        const std::string tn = "__tuple_of_" + std::to_string(tuple_of_ctr++);
        const irep_idt tid{qualify_name(tn)};
        const pointer_typet pt{lt, 64};
        if(symbol_table.lookup(tid) == nullptr)
        {
          symbolt ts{tid, pt, "python"};
          ts.base_name = tn;
          ts.is_lvalue = true;
          ts.is_state_var = true;
          symbol_table.add(ts);
        }
        const symbol_exprt p = symbol_table.lookup_ref(tid).symbol_expr();
        namespacet ns{symbol_table};
        pending_checks.push_back(code_frontend_assignt{
          p,
          side_effect_exprt{
            ID_allocate,
            {from_integer(
               pointer_offset_size(lt, ns).value_or(bytest{8}), size_type()),
             false_exprt{}},
            pt,
            source_locationt{}}});
        pending_checks.push_back(
          code_frontend_assignt{dereference_exprt{p}, pvl});
        const dereference_exprt stored{p};
        const array_typet data_t =
          to_array_type(to_struct_type(lt).components()[1].type());
        return tuple_box_with_hashability(
          make_python_value(python_type_tagt::TUPLE, p),
          member_exprt{stored, "length", signedbv_typet{64}},
          member_exprt{stored, "data", data_t},
          numeric_cast_v<std::size_t>(to_constant_expr(data_t.size())),
          [this](const exprt &e) { return tagged_unhashable(e); });
      }
    }
    // Non-constant iterable (e.g. `tuple(zip(...))`): a fixed-arity python_tuple
    // cannot represent the unknown length, and the python_int nondet fallback
    // was MISTYPED (`tuple(zip(xs,xs)).index(v)` never raised -- a false proof).
    // Return a nondet python_value (Any): its type is unknown, so the
    // method-dispatch routes `.index` through the python_value path where an
    // unresolved-receiver `.index` soundly may-raises; `len`/`isinstance`/`[i]`
    // stay nondet (sound). A wrong fixed arity is NOT used (would false-prove
    // `len(t) != N`).
    return side_effect_expr_nondett{python_value_type(), get_location(expr)};
  }
  // list() / reversed() — return copy or nondet
  else if(func_name == "list" || func_name == "reversed")
  {
    // list() is a new empty list, the same as [].
    if(
      func_name == "list" && (!args.is_array() || as_array(args).empty()) &&
      (!json_member(expr, "keywords").is_array() ||
       as_array(json_member(expr, "keywords")).empty()))
    {
      json_objectt empty;
      empty["_type"] = json_stringt("List");
      empty["elts"] = json_arrayt{};
      for(const char *k :
          {"lineno", "col_offset", "end_lineno", "end_col_offset"})
        if(!json_member(expr, k).is_null())
          empty[k] = json_member(expr, k);
      return convert_expression(empty);
    }
    if(args.is_array() && !as_array(args).empty())
    {
      const jsont &list_arg_ast = *as_array(args).begin();
      exprt arg = convert_expression(list_arg_ast);
      if(is_python_list_type(arg.type()))
      {
        // PLR §6.2.9: `list(gen)` over a partially-consumed generator
        // materialises only the REMAINING items `data[cursor:length]` and marks
        // it exhausted. (reversed() over a generator is a separate concern —
        // handled only for a fresh/whole list here.)
        const auto lcur = (func_name == "list")
                            ? generator_cursor_for_arg(list_arg_ast)
                            : std::optional<symbol_exprt>{};
        if(lcur)
        {
          const auto &lst_st = to_struct_type(arg.type());
          const auto &ldata_t = to_array_type(lst_st.components()[1].type());
          const typet et = ldata_t.element_type();
          const member_exprt old_len{arg, "length", signedbv_typet{64}};
          const member_exprt old_data{arg, "data", ldata_t};
          const exprt cur = *lcur;
          static unsigned genlist_ctr = 0;
          const std::string nm = "__genlist_" + std::to_string(genlist_ctr++);
          const irep_idt rid{qualify_name(nm)};
          if(symbol_table.lookup(rid) == nullptr)
          {
            symbolt rs{rid, arg.type(), "python"};
            rs.base_name = nm;
            rs.is_lvalue = true;
            rs.is_state_var = true;
            symbol_table.add(rs);
          }
          const symbol_exprt res = symbol_table.lookup_ref(rid).symbol_expr();
          // res.length = old_len - cursor
          pending_checks.push_back(code_frontend_assignt{
            member_exprt{res, "length", signedbv_typet{64}},
            minus_exprt{old_len, cur}});
          // res.data[i] = (cursor + i < old_len) ? old_data[cursor + i] : 0
          for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
          {
            const exprt idx = from_integer(i, signedbv_typet{64});
            const exprt src = plus_exprt{cur, idx};
            const exprt val = if_exprt{
              binary_relation_exprt{src, ID_lt, old_len},
              index_exprt{old_data, src},
              safe_zero(et)};
            pending_checks.push_back(code_frontend_assignt{
              index_exprt{member_exprt{res, "data", ldata_t}, idx}, val});
          }
          // Mark the generator exhausted (cursor = length).
          pending_checks.push_back(code_frontend_assignt{*lcur, old_len});
          return std::move(res);
        }
        // PLR §6.2.9: reversed(list) returns the elements in REVERSE order --
        // `return arg` (unchanged) was wrong (it computed reversed(xs) == xs, a
        // false proof found by the negated value-oracle). Build the reversed
        // copy: result.data[i] = arg.data[length-1-i] for i < length. `list(xs)`
        // is an ordered copy, so it keeps `return arg`.
        if(func_name == "reversed")
        {
          // Constant-fold: if arg resolves to a constant list literal, reverse
          // its constant elements at conversion time -> a CONSTANT struct that
          // downstream folds recognise (tuple(reversed(const)) / ==), mirroring
          // sorted(). The symbolic build below handles the non-constant case.
          const exprt *cl = nullptr;
          if(arg.id() == ID_struct)
            cl = &arg;
          else if(arg.id() == ID_symbol)
          {
            auto it = list_literals.find(to_symbol_expr(arg).get_identifier());
            if(it != list_literals.end() && it->second.id() == ID_struct)
              cl = &it->second;
          }
          if(
            cl != nullptr && cl->operands().size() >= 2 &&
            cl->operands()[0].is_constant() &&
            cl->operands()[1].id() == ID_array)
          {
            mp_integer n;
            if(
              !to_integer(to_constant_expr(cl->operands()[0]), n) && n >= 0 &&
              n <= (long)PYTHON_MAX_LIST_LENGTH)
            {
              const exprt::operandst &src = cl->operands()[1].operands();
              const long nl = n.to_long();
              const auto &clst = to_struct_type(cl->type());
              const auto &cdt = to_array_type(clst.components()[1].type());
              bool foldable = true;
              for(long i = 0; i < nl && i < (long)src.size(); i++)
                if(!src[i].is_constant() && src[i].id() != ID_struct)
                {
                  foldable = false;
                  break;
                }
              if(foldable)
              {
                exprt::operandst rev;
                for(long i = 0; i < (long)PYTHON_MAX_LIST_LENGTH; i++)
                {
                  const long srci = nl - 1 - i;
                  if(i < nl && srci >= 0 && srci < (long)src.size())
                    rev.push_back(src[srci]);
                  else
                    rev.push_back(safe_zero(cdt.element_type()));
                }
                return struct_exprt{
                  {cl->operands()[0], build_list_data(std::move(rev), cdt)},
                  cl->type()};
              }
            }
          }
          const auto &lst_st = to_struct_type(arg.type());
          const auto &ldata_t = to_array_type(lst_st.components()[1].type());
          const member_exprt alen{arg, "length", signedbv_typet{64}};
          const member_exprt adata{arg, "data", ldata_t};
          exprt::operandst rev;
          rev.reserve(PYTHON_MAX_LIST_LENGTH);
          for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
          {
            const exprt idx = from_integer(i, signedbv_typet{64});
            const exprt src = minus_exprt{
              minus_exprt{alen, from_integer(1, signedbv_typet{64})}, idx};
            rev.push_back(if_exprt{
              binary_relation_exprt{idx, ID_lt, alen},
              index_exprt{adata, src},
              safe_zero(ldata_t.element_type())});
          }
          return struct_exprt{
            {alen, build_list_data(std::move(rev), ldata_t)}, arg.type()};
        }
        // (a set held in a list: the list of its elements is a list, not
        // the set; a new object)
        const std::string ck = container_kind_through_pointer(arg);
        if(ck == "set" || ck == "frozenset")
        {
          static unsigned los_ctr = 0;
          const std::string tn = "__list_of_set_" + std::to_string(los_ctr++);
          const irep_idt tid{qualify_name(tn)};
          symbolt ts{tid, arg.type(), "python"};
          ts.base_name = tn;
          ts.is_lvalue = true;
          ts.is_state_var = true;
          ts.is_static_lifetime = current_function.empty();
          symbol_table.add(ts);
          const symbol_exprt t = symbol_table.lookup_ref(tid).symbol_expr();
          exprt v = arg;
          v.set("#python_set_semantic", false);
          v.set("#python_frozenset", false);
          pending_checks.push_back(code_frontend_assignt{t, v});
          container_kinds[tid] = "list";
          exprt r = t;
          r.set("#python_list_display", true);
          return r;
        }
        return arg;
      }
      // list(<dict>) / reversed(<dict>): PLR 6.2.5 + 4.7 -- iterating
      // a dict yields its KEYS in insertion order, which the
      // array-based dict representation preserves positionally.
      // Previously this fell to the nondet fallback (even
      // len(list(d)) was unknown -- pyhard's key-order
      // reconciliation false-alarmed). The result list shares the
      // dict's length and reads keys[i] through the logical-key
      // unbox (native string handles become denotations).
      if(is_python_dict_type(arg.type()) && func_name == "list")
        return dict_keys_list(arg, get_location(expr));

      // list(<tuple>) / reversed(<tuple>): materialise a list from the tuple's
      // fields (PLR §6.2.5 — a tuple is an iterable). Without this the call
      // fell through to a nondet list (so even len() was unknown). The element
      // type is the tuple's common field type, or python_value if the fields
      // are heterogeneous (each field then wrapped via coerce_element).
      if(is_python_tuple_type(arg.type()))
      {
        const auto &tup_st = to_struct_type(arg.type());
        const auto &comps = tup_st.components();
        exprt::operandst elems;
        for(const auto &c : comps)
          elems.push_back(member_exprt{arg, c.get_name(), c.type()});
        if(func_name == "reversed")
          std::reverse(elems.begin(), elems.end());
        typet elem_type =
          elems.empty() ? python_int_type() : elems.front().type();
        for(const auto &e : elems)
          if(e.type() != elem_type)
          {
            elem_type = python_value_type();
            break;
          }
        for(auto &e : elems)
          if(e.type() != elem_type)
            e = coerce_element(e, elem_type);
        const std::size_t n = elems.size();
        const std::size_t sz = std::max<std::size_t>(PYTHON_MAX_LIST_LENGTH, n);
        struct_typet list_type = python_list_type(elem_type);
        {
          auto &lc = list_type.components();
          if(lc.size() == 2)
            lc[1].type() =
              array_typet{elem_type, from_integer(sz, signedbv_typet{64})};
        }
        array_typet data_type{elem_type, from_integer(sz, signedbv_typet{64})};
        while(elems.size() < sz)
          elems.push_back(safe_zero(elem_type));
        return struct_exprt{
          {from_integer(static_cast<long long>(n), signedbv_typet{64}),
           build_list_data(std::move(elems), data_type)},
          list_type};
      }
      // list(<str>) / reversed(<str>) iterate the string's CODE POINTS,
      // producing a list of single-character strings (PLR §4.7.1). For a
      // constant string we materialise this precisely.
      auto sv = extract_string_value(arg);
      if(sv.has_value())
      {
        const std::string &s = sv.value();
        std::vector<std::string> chars;
        for(std::size_t i = 0; i < s.size();)
        {
          const unsigned char b = static_cast<unsigned char>(s[i]);
          std::size_t clen = 1;
          if(b >= 0xF0)
            clen = 4;
          else if(b >= 0xE0)
            clen = 3;
          else if(b >= 0xC0)
            clen = 2;
          chars.push_back(s.substr(i, clen));
          i += clen;
        }
        if(func_name == "reversed")
          std::reverse(chars.begin(), chars.end());
        const std::size_t sz =
          std::max<std::size_t>(PYTHON_MAX_LIST_LENGTH, chars.size());
        struct_typet list_type = python_list_type(python_string_type());
        // the stored type: a string handle under the native back end
        const typet elem_type =
          to_array_type(list_type.components()[1].type()).element_type();
        {
          auto &comps = list_type.components();
          if(comps.size() == 2)
            comps[1].type() =
              array_typet{elem_type, from_integer(sz, signedbv_typet{64})};
        }
        array_typet data_type{elem_type, from_integer(sz, signedbv_typet{64})};
        exprt::operandst data_elems;
        for(const auto &c : chars)
          data_elems.push_back(
            coerce_element(python_string_literal(c), elem_type));
        while(data_elems.size() < sz)
          data_elems.push_back(safe_zero(elem_type));
        return struct_exprt{
          {from_integer(
             static_cast<long long>(chars.size()), signedbv_typet{64}),
           build_list_data(std::move(data_elems), data_type)},
          list_type};
      }
      // A symbolic string: the list of its characters.
      if(is_python_string_type(arg.type()))
        return list_of_characters(
          arg, func_name == "reversed", get_location(expr));
    }
    return side_effect_expr_nondett{
      python_list_type(python_int_type()), get_location(expr)};
  }
  // enumerate(iterable, start=0) → list of (start+i, element) tuples
  else if(func_name == "enumerate")
  {
    // PLR: enumerate(iterable, start=0) requires the iterable and takes at
    // most two positional args. Flag arity violations as an uncaught
    // TypeError (enumerate() with no iterable; >2 positional args).
    {
      std::size_t n_pos = 0;
      bool has_starred = false;
      if(args.is_array())
        for(const auto &a : as_array(args))
        {
          if(is_node_type(a, "Starred"))
            has_starred = true;
          else
            ++n_pos;
        }
      bool has_iterable_kw = false;
      const jsont &ekw = json_member(expr, "keywords");
      if(ekw.is_array())
        for(const auto &k : as_array(ekw))
          if(json_string(json_member(k, "arg")) == "iterable")
            has_iterable_kw = true;
      if(!has_starred && ((n_pos == 0 && !has_iterable_kw) || n_pos > 2))
      {
        emit_conditional_exception(true_exprt{}, "TypeError");
        return side_effect_expr_nondett{python_int_type(), get_location(expr)};
      }
    }
    if(args.is_array() && !as_array(args).empty())
    {
      auto arg_it = as_array(args).begin();
      exprt arg = convert_expression(*arg_it);

      // Parse the optional second positional argument (start) and
      // the start=... keyword. Default is 0. PLib §enumerate.
      mp_integer start_val{0};
      ++arg_it;
      if(arg_it != as_array(args).end())
      {
        exprt s = convert_expression(*arg_it);
        if(s.is_constant())
        {
          mp_integer v;
          if(!to_integer(to_constant_expr(s), v))
            start_val = v;
        }
      }
      const jsont &enum_kw = json_member(expr, "keywords");
      if(enum_kw.is_array())
      {
        for(const auto &k : as_array(enum_kw))
        {
          if(json_string(json_member(k, "arg")) == "start")
          {
            exprt s = convert_expression(json_member(k, "value"));
            if(s.is_constant())
            {
              mp_integer v;
              if(!to_integer(to_constant_expr(s), v))
                start_val = v;
            }
          }
        }
      }

      if(is_python_list_type(arg.type()))
      {
        const auto &list_st = to_struct_type(arg.type());
        const auto &data_type = to_array_type(list_st.components()[1].type());
        typet elem_type = data_type.element_type();
        member_exprt length{arg, "length", signedbv_typet{64}};
        member_exprt data{arg, "data", data_type};
        struct_typet::componentst comps;
        comps.push_back(struct_typet::componentt{"_0", python_int_type()});
        comps.push_back(struct_typet::componentt{"_1", elem_type});
        struct_typet tuple_type{comps};
        tuple_type.set_tag("python_tuple");
        struct_typet result_list_type = python_list_type(tuple_type);
        const auto &result_data_type =
          to_array_type(result_list_type.components()[1].type());
        exprt::operandst elems;
        for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
        {
          exprt idx = from_integer(i, signedbv_typet{64});
          elems.push_back(struct_exprt{
            {from_integer(start_val + mp_integer{i}, python_int_type()),
             index_exprt{data, idx}},
            tuple_type});
        }
        return struct_exprt{
          {length, build_list_data(std::move(elems), result_data_type)},
          result_list_type};
      }
    }
    return side_effect_expr_nondett{
      python_list_type(python_int_type()), get_location(expr)};
  }
  // PLib builtins: sorted(iterable) — return sorted copy
  else if(func_name == "sorted")
  {
    // Fold-soundness rule: the body models reverse= and two narrow key=
    // shapes (subscript-index / attribute); any OTHER keyword falls to
    // the nondet fallback here, and an UNRECOGNISED key= shape falls
    // back inside the body (sorted(xs, key=lambda v: -v) used to fold
    // ascending -- a false proof).
    if(
      args.is_array() && !as_array(args).empty() &&
      fold_covers_call_shape(expr, 1, {"key", "reverse"}))
    {
      exprt arg = convert_expression(*as_array(args).begin());
      // PLR 3.2: sorted(d) sorts d's keys
      if(!arg.is_nil() && is_python_dict_type(arg.type()))
        arg = dict_keys_list(arg, get_location(expr));
      // PLR §6.10.1: sorting a list whose CONSTANT elements span 2+ distinct
      // orderable categories raises TypeError (a number compared with a str,
      // int with a list, ...). Shared with min()/max() via
      // constant_list_orderable_conflict, which also resolves a Name bound to a
      // list literal. No key= (a key could remap the compared values); a
      // symbolic/Any element is never flagged (no false positive).
      if(constant_list_orderable_conflict(arg))
      {
        const jsont &kw = json_member(expr, "keywords");
        bool has_key = false;
        if(kw.is_array())
          for(const auto &k : as_array(kw))
            if(json_string(json_member(k, "arg")) == "key")
              has_key = true;
        if(!has_key)
        {
          emit_conditional_exception(true_exprt{}, "TypeError");
          return side_effect_expr_nondett{arg.type(), get_location(expr)};
        }
      }
      // Pick up the reverse=... keyword; key= is supported for
      // a narrow but common shape: key=lambda x: x[N] where N
      // is a constant integer. For each element (assumed to
      // be a tuple-like struct or a constant list/dict
      // entry), the key is element[N], evaluated as a member
      // access.
      bool sorted_reverse = false;
      // -1 means "no key" (identity).
      long long sorted_key_index = -1;
      // key=lambda o: o.attr — sort by an object attribute.
      std::string sorted_key_attr;
      // An UNRECOGNISED key= shape must NOT be silently ignored (the
      // default ordering is then wrong -- a false proof); it degrades to
      // the nondet fallback below.
      bool sorted_key_present = false;
      bool sorted_key_len = false;
      const jsont &sorted_kw = json_member(expr, "keywords");
      if(sorted_kw.is_array())
      {
        for(const auto &k : as_array(sorted_kw))
        {
          std::string kn = json_string(json_member(k, "arg"));
          if(kn == "key")
            sorted_key_present = true;
          if(kn == "reverse")
          {
            exprt kv = convert_expression(json_member(k, "value"));
            if(kv.is_true())
              sorted_reverse = true;
          }
          else if(kn == "key")
          {
            // Detect `lambda x: x[N]`. AST shape:
            //   Lambda(args=arguments(args=[arg('x')]),
            //          body=Subscript(Name('x'),
            //                         Constant(N)))
            const jsont &kv_node = json_member(k, "value");
            // key=len over constant strings: sort by code-point length
            // (stable, so equal lengths keep input order -- CPython).
            if(
              is_node_type(kv_node, "Name") &&
              json_string(json_member(kv_node, "id")) == "len")
              sorted_key_len = true;
            if(is_node_type(kv_node, "Lambda"))
            {
              const jsont &body = json_member(kv_node, "body");
              if(is_node_type(body, "Subscript"))
              {
                const jsont &slice = json_member(body, "slice");
                if(is_node_type(slice, "Constant"))
                {
                  const jsont &v = json_member(slice, "value");
                  if(v.is_number())
                  {
                    try
                    {
                      sorted_key_index = std::stoll(v.value);
                    }
                    catch(...)
                    {
                    }
                  }
                }
              }
              // key=lambda o: o.attr  →  sort by the attribute.
              else if(is_node_type(body, "Attribute"))
              {
                const jsont &av = json_member(body, "value");
                if(is_node_type(av, "Name"))
                  sorted_key_attr = json_string(json_member(body, "attr"));
              }
            }
          }
        }
      }
      // A key: called on each element, the list ordered by the keys
      // (sorted_by_key), whatever its form
      if(sorted_key_present && is_python_list_type(arg.type()))
        for(const auto &k : as_array(sorted_kw))
          if(json_string(json_member(k, "arg")) == "key")
            if(
              auto r = sorted_by_key(
                arg, json_member(k, "value"), sorted_reverse, expr))
              return *r;
      if(
        sorted_key_present && sorted_key_index < 0 && sorted_key_attr.empty() &&
        !sorted_key_len)
      {
        if(is_python_list_type(arg.type()))
          for(const auto &k : as_array(sorted_kw))
            if(json_string(json_member(k, "arg")) == "key")
              if(
                auto r = sorted_by_key(
                  arg, json_member(k, "value"), sorted_reverse, expr))
                return *r;
        // key= present but not modelled
        return side_effect_expr_nondett{
          is_python_list_type(arg.type())
            ? arg.type()
            : python_list_type(python_value_type()),
          get_location(expr)};
      }
      // sorted(<str>) sorts the string's CODE POINTS into a list of
      // single-character strings (UTF-8 byte order == code-point order).
      if(sorted_key_index < 0 && sorted_key_attr.empty() && !sorted_key_len)
      {
        auto sv = extract_string_value(arg);
        if(sv.has_value() && !is_python_list_type(arg.type()))
        {
          const std::string &s = sv.value();
          std::vector<std::string> chars;
          for(std::size_t i = 0; i < s.size();)
          {
            const unsigned char b = static_cast<unsigned char>(s[i]);
            std::size_t clen = 1;
            if(b >= 0xF0)
              clen = 4;
            else if(b >= 0xE0)
              clen = 3;
            else if(b >= 0xC0)
              clen = 2;
            chars.push_back(s.substr(i, clen));
            i += clen;
          }
          std::sort(chars.begin(), chars.end());
          if(sorted_reverse)
            std::reverse(chars.begin(), chars.end());
          const typet elem_type = python_string_type();
          const std::size_t sz =
            std::max<std::size_t>(PYTHON_MAX_LIST_LENGTH, chars.size());
          struct_typet list_type = python_list_type(elem_type);
          {
            auto &comps = list_type.components();
            if(comps.size() == 2)
              comps[1].type() =
                array_typet{elem_type, from_integer(sz, signedbv_typet{64})};
          }
          array_typet data_type{
            elem_type, from_integer(sz, signedbv_typet{64})};
          exprt::operandst data_elems;
          for(const auto &c : chars)
            data_elems.push_back(python_string_literal(c));
          while(data_elems.size() < sz)
            data_elems.push_back(safe_zero(elem_type));
          return struct_exprt{
            {from_integer(
               static_cast<long long>(chars.size()), signedbv_typet{64}),
             build_list_data(std::move(data_elems), data_type)},
            list_type};
        }
      }
      if(is_python_list_type(arg.type()))
      {
        // Parse-time fast path: literal or tracked list sorted
        // in C++; returns a pre-sorted list_exprt.
        const exprt *lit = nullptr;
        if(arg.id() == ID_struct)
          lit = &arg;
        else if(arg.id() == ID_symbol)
        {
          auto it = list_literals.find(to_symbol_expr(arg).get_identifier());
          if(it != list_literals.end())
            lit = &it->second;
        }
        if(
          lit != nullptr && lit->operands().size() >= 2 &&
          lit->operands()[0].is_constant())
        {
          mp_integer lv;
          if(!to_integer(to_constant_expr(lit->operands()[0]), lv))
          {
            const exprt &data_arr = lit->operands()[1];
            // Try int elements first, fall back to string elements.
            std::vector<std::pair<mp_integer, exprt>> int_pairs;
            std::vector<std::pair<std::string, exprt>> str_pairs;
            bool all_const_int = true;
            bool all_const_str = true;
            for(mp_integer i = 0; i < lv; ++i)
            {
              auto idx = i.to_ulong();
              if(idx >= data_arr.operands().size())
              {
                all_const_int = false;
                all_const_str = false;
                break;
              }
              const exprt &raw_e = data_arr.operands()[idx];
              // PLR §4.4.4 sorted(key=...): with a key=lambda
              // x: x[N], extract the Nth tuple field as the
              // sort key. The element itself stays unchanged
              // for the result list.
              exprt sort_key_e = raw_e;
              if(sorted_key_index >= 0 && raw_e.id() == ID_struct)
              {
                const auto &est = to_struct_type(raw_e.type());
                std::size_t fi = static_cast<std::size_t>(sorted_key_index);
                if(fi < est.components().size() && fi < raw_e.operands().size())
                  sort_key_e = raw_e.operands()[fi];
              }
              if(sorted_key_len)
              {
                auto sv = extract_string_value(
                  is_python_string_handle_type(raw_e.type())
                    ? python_string_handle_denotation(raw_e)
                    : raw_e);
                if(!sv.has_value())
                {
                  all_const_int = false;
                  all_const_str = false;
                  break;
                }
                // Code-point count (PLR §3.6), matching len().
                long long cps = 0;
                for(std::size_t ci = 0; ci < sv->size(); ci++)
                {
                  const unsigned char b = static_cast<unsigned char>((*sv)[ci]);
                  if(b < 0x80 || b >= 0xC0)
                    cps++;
                }
                sort_key_e = from_integer(cps, signedbv_typet{64});
              }
              // a native string's handle (an id) denotes its string
              const exprt e = is_python_string_handle_type(sort_key_e.type())
                                ? python_string_handle_denotation(sort_key_e)
                                : sort_key_e;
              if(all_const_int)
              {
                if(!e.is_constant() || e.type().id() != ID_signedbv)
                {
                  all_const_int = false;
                }
                else
                {
                  mp_integer val;
                  if(to_integer(to_constant_expr(e), val))
                    all_const_int = false;
                  else
                    int_pairs.emplace_back(val, raw_e);
                }
              }
              if(all_const_str)
              {
                auto sv = extract_string_value(e);
                if(!sv.has_value())
                  all_const_str = false;
                else
                  str_pairs.emplace_back(sv.value(), raw_e);
              }
            }
            if(all_const_int && !int_pairs.empty())
            {
              if(sorted_reverse)
                std::sort(
                  int_pairs.begin(),
                  int_pairs.end(),
                  [](const auto &a, const auto &b)
                  { return a.first > b.first; });
              else
                std::sort(
                  int_pairs.begin(),
                  int_pairs.end(),
                  [](const auto &a, const auto &b)
                  { return a.first < b.first; });
              const auto &list_st = to_struct_type(arg.type());
              const auto &data_type =
                to_array_type(list_st.components()[1].type());
              exprt::operandst sorted_elems;
              for(const auto &p : int_pairs)
                sorted_elems.push_back(p.second);
              return struct_exprt{
                {lit->operands()[0],
                 build_list_data(std::move(sorted_elems), data_type)},
                arg.type()};
            }
            // PLR §6.10: when all elements are constant strings,
            // sort lexicographically. Avoids the runtime
            // bubble-sort that would emit O(n²) string-solver
            // comparisons and time out.
            if(all_const_str && !str_pairs.empty())
            {
              if(sorted_reverse)
                std::sort(
                  str_pairs.begin(),
                  str_pairs.end(),
                  [](const auto &a, const auto &b)
                  { return a.first > b.first; });
              else
                std::sort(
                  str_pairs.begin(),
                  str_pairs.end(),
                  [](const auto &a, const auto &b)
                  { return a.first < b.first; });
              const auto &list_st = to_struct_type(arg.type());
              const auto &data_type =
                to_array_type(list_st.components()[1].type());
              exprt::operandst sorted_elems;
              for(const auto &p : str_pairs)
                sorted_elems.push_back(p.second);
              return struct_exprt{
                {lit->operands()[0],
                 build_list_data(std::move(sorted_elems), data_type)},
                arg.type()};
            }
          }
        }
        // Create a copy and sort it
        static unsigned sorted_counter = 0;
        std::string tmp_name = "__sorted_" + std::to_string(sorted_counter++);
        std::string tmp_qname = qualify_name(tmp_name);
        irep_idt tmp_id{tmp_qname};
        if(symbol_table.lookup(tmp_id) == nullptr)
        {
          symbolt tmp_sym{tmp_id, arg.type(), "python"};
          tmp_sym.base_name = tmp_name;
          tmp_sym.is_lvalue = true;
          tmp_sym.is_state_var = true;
          symbol_table.add(tmp_sym);
        }
        symbol_exprt tmp = symbol_table.lookup_ref(tmp_id).symbol_expr();
        pending_checks.push_back(code_frontend_assignt{tmp, arg});
        // Bubble sort the copy
        const auto &list_st = to_struct_type(arg.type());
        const auto &data_type = to_array_type(list_st.components()[1].type());
        member_exprt data{tmp, "data", data_type};
        member_exprt length{tmp, "length", signedbv_typet{64}};
        // Comparison key for each element. With `key=lambda o: o.attr`
        // over object elements (a class struct), compare the named
        // attribute rather than the whole struct (a struct `>` is
        // meaningless). Other element types compare directly.
        auto key_of = [&](const exprt &elem) -> exprt
        {
          // Reference-semantics instances: object elements are
          // POINTERS (identity-preserving container storage) --
          // project the key through the deref. The swap reorders
          // the pointers; the pointees (and their identities) are
          // untouched, exactly sorted()'s semantics.
          typet et = data_type.element_type();
          exprt e2 = elem;
          if(!sorted_key_attr.empty() && et.id() == ID_pointer)
          {
            et = to_pointer_type(et).base_type();
            e2 = dereference_exprt{elem};
          }
          if(!sorted_key_attr.empty() && et.id() == ID_struct)
          {
            const auto &est = to_struct_type(et);
            if(est.has_component(sorted_key_attr))
              return member_exprt{
                e2, sorted_key_attr, est.component_type(sorted_key_attr)};
          }
          // Reference-semantics instances in a python_value list:
          // the element is a CLASS-BOXED value (__class_ptr holds
          // the identity pointer). When exactly ONE known class
          // defines the key attribute, project through the cast
          // pointer -- unambiguous; otherwise fall through (the
          // direct comparison keeps the old conservative shape).
          if(!sorted_key_attr.empty() && is_python_value_type(et))
          {
            const struct_typet *only_cls = nullptr;
            std::size_t hits = 0;
            for(const auto &ct : class_types)
              if(ct.second.has_component(sorted_key_attr))
              {
                only_cls = &ct.second;
                ++hits;
              }
            if(hits == 1)
            {
              const pointer_typet cpt{*only_cls, 64};
              dereference_exprt obj{
                typecast_exprt{python_value_class_ptr(e2), cpt}};
              return member_exprt{
                obj,
                sorted_key_attr,
                only_cls->component_type(sorted_key_attr)};
            }
          }
          // key=len: the element's length (a str's code points)
          if(sorted_key_len)
          {
            exprt str = elem;
            if(is_python_string_handle_type(str.type()))
              str = python_string_handle_denotation(str);
            if(is_python_string_type(str.type()))
              return native_or_member_string_length(str);
            if(is_python_list_type(et))
              return member_exprt{elem, "length", signedbv_typet{64}};
            return nil_exprt{};
          }
          // key=lambda x: x[N] on tuple elements
          if(sorted_key_index >= 0)
          {
            if(et.id() == ID_struct && is_python_tuple_type(et))
            {
              const std::string f = "_" + std::to_string(sorted_key_index);
              const auto &est = to_struct_type(et);
              if(est.has_component(f))
                return member_exprt{elem, f, est.component_type(f)};
            }
            return nil_exprt{};
          }
          // key=attribute not found on the element
          if(!sorted_key_attr.empty())
            return nil_exprt{};
          return elem;
        };
        for(std::size_t pass = 0; pass < PYTHON_MAX_LIST_LENGTH; pass++)
        {
          for(std::size_t i = 0; i + 1 < PYTHON_MAX_LIST_LENGTH; i++)
          {
            exprt idx = from_integer(i, signedbv_typet{64});
            exprt next = from_integer(i + 1, signedbv_typet{64});
            exprt ka = key_of(index_exprt{data, idx});
            exprt kb = key_of(index_exprt{data, next});
            const irep_idt rel = sorted_reverse ? ID_lt : ID_gt;
            exprt out_of_order;
            if(ka.is_nil() || kb.is_nil())
            {
              // a key the model does not apply to these elements: some
              // order (the elements are kept, a sound over-approximation)
              out_of_order =
                side_effect_expr_nondett{bool_typet{}, get_location(expr)};
            }
            else if(
              is_python_value_type(ka.type()) &&
              is_python_value_type(kb.type()))
            {
              // Runtime-typed elements compare by their runtime values
              // (PLR 6.10.1): numbers numerically (bool as 0/1, int vs float
              // via float); other or mixed kinds are not decided here (an
              // unconstrained swap decision: a sound over-approximation).
              // Comparing the boxes themselves compared their raw fields.
              auto num = [&](const exprt &v) -> exprt
              {
                return if_exprt{
                  python_value_is(v, python_type_tagt::FLOAT),
                  python_value_float(v),
                  typecast_exprt{
                    if_exprt{
                      python_value_is(v, python_type_tagt::BOOL),
                      if_exprt{
                        typecast_exprt{python_value_bool(v), bool_typet{}},
                        from_integer(1, python_int_type()),
                        from_integer(0, python_int_type())},
                      typecast_exprt::conditional_cast(
                        python_value_int(v), python_int_type())},
                    double_type()}};
              };
              auto is_num = [&](const exprt &v) -> exprt
              {
                return or_exprt{
                  python_value_is(v, python_type_tagt::INT),
                  python_value_is(v, python_type_tagt::BOOL),
                  python_value_is(v, python_type_tagt::FLOAT)};
              };
              auto is_intlike = [&](const exprt &v) -> exprt
              {
                return or_exprt{
                  python_value_is(v, python_type_tagt::INT),
                  python_value_is(v, python_type_tagt::BOOL)};
              };
              auto ival = [&](const exprt &v) -> exprt
              {
                return if_exprt{
                  python_value_is(v, python_type_tagt::BOOL),
                  if_exprt{
                    typecast_exprt{python_value_bool(v), bool_typet{}},
                    from_integer(1, python_int_type()),
                    from_integer(0, python_int_type())},
                  typecast_exprt::conditional_cast(
                    python_value_int(v), python_int_type())};
              };
              out_of_order = if_exprt{
                and_exprt{is_intlike(ka), is_intlike(kb)},
                binary_relation_exprt{ival(ka), rel, ival(kb)},
                if_exprt{
                  and_exprt{is_num(ka), is_num(kb)},
                  binary_relation_exprt{num(ka), rel, num(kb)},
                  side_effect_expr_nondett{bool_typet{}, get_location(expr)}}};
            }
            else if(
              auto r = python_order_compare(
                sorted_reverse ? "Lt" : "Gt", ka, kb, get_location(expr)))
              // PLR 6.10.1 via the ordering of python_order_compare: str
              // lexicographically, tuples lexicographically, numbers (also
              // int and float) exactly. A relation on string or tuple
              // structs was not converted by the back end ("ignoring >="),
              // so the result was an arbitrary permutation.
              out_of_order = *r;
            else
            {
              log_overapprox(
                "sorted() of values the model does not order: some order");
              out_of_order =
                side_effect_expr_nondett{bool_typet{}, get_location(expr)};
            }
            exprt guard = and_exprt{
              binary_relation_exprt{next, ID_lt, length}, out_of_order};
            static unsigned stmp = 0;
            std::string sn = "__stmp_" + std::to_string(stmp++);
            std::string sq = qualify_name(sn);
            irep_idt si{sq};
            if(symbol_table.lookup(si) == nullptr)
            {
              symbolt ss{si, data_type.element_type(), "python"};
              ss.base_name = sn;
              ss.is_lvalue = true;
              ss.is_state_var = true;
              symbol_table.add(ss);
            }
            symbol_exprt sv = symbol_table.lookup_ref(si).symbol_expr();
            code_blockt swap;
            swap.add(code_frontend_assignt{sv, index_exprt{data, idx}});
            swap.add(code_frontend_assignt{
              index_exprt{data, idx}, index_exprt{data, next}});
            swap.add(code_frontend_assignt{index_exprt{data, next}, sv});
            pending_checks.push_back(code_ifthenelset{guard, std::move(swap)});
          }
        }
        return std::move(tmp);
      }
      // PLR §6.10.2: sorted() on a bitmap-int-set materialises
      // the set's elements as a list, then sorts. We iterate
      // bits 0..63 of the bitmap and fill the list with the
      // bits that are set (already in numeric order, so the
      // forward pass produces a sorted list).
      if(is_python_set_type(arg.type()))
      {
        member_exprt bm{arg, "bitmap", unsignedbv_typet{64}};
        member_exprt off{arg, "offset", signedbv_typet{64}};
        typet lt = python_list_type(python_int_type());
        const auto &slist_st = to_struct_type(lt);
        const auto &sdata_type = to_array_type(slist_st.components()[1].type());
        static unsigned setsort_ctr = 0;
        std::string tn = "__set_sort_" + std::to_string(setsort_ctr++);
        std::string tq = qualify_name(tn);
        irep_idt ti{tq};
        if(symbol_table.lookup(ti) == nullptr)
        {
          symbolt ts{ti, lt, "python"};
          ts.base_name = tn;
          ts.is_lvalue = true;
          ts.is_state_var = true;
          symbol_table.add(ts);
        }
        symbol_exprt stmp = symbol_table.lookup_ref(ti).symbol_expr();
        member_exprt sdata{stmp, "data", sdata_type};
        member_exprt slength{stmp, "length", signedbv_typet{64}};
        // PLR §6.10.1: zero-init the data buffer so positions
        // beyond the materialised length match a literal's
        // trailing zeros at struct-equality time.
        {
          exprt::operandst zeros;
          pending_checks.push_back(code_frontend_assignt{
            sdata, build_list_data(std::move(zeros), sdata_type)});
        }
        pending_checks.push_back(
          code_frontend_assignt{slength, from_integer(0, signedbv_typet{64})});
        for(std::size_t bit = 0; bit < 64; bit++)
        {
          exprt bit_set = notequal_exprt{
            bitand_exprt{
              bm, from_integer(mp_integer{1} << bit, unsignedbv_typet{64})},
            from_integer(0, unsignedbv_typet{64})};
          exprt val = plus_exprt{
            off, from_integer(static_cast<long long>(bit), signedbv_typet{64})};
          if(val.type() != sdata_type.element_type())
            val = coerce_element(val, sdata_type.element_type());
          code_blockt append;
          append.add(code_frontend_assignt{index_exprt{sdata, slength}, val});
          append.add(code_frontend_assignt{
            slength, plus_exprt{slength, from_integer(1, signedbv_typet{64})}});
          pending_checks.push_back(
            code_ifthenelset{bit_set, std::move(append)});
        }
        if(sorted_reverse)
        {
          for(std::size_t i = 0; i < 32; i++)
          {
            exprt il = from_integer(i, signedbv_typet{64});
            exprt ir = minus_exprt{
              minus_exprt{slength, from_integer(1, signedbv_typet{64})}, il};
            exprt do_swap = binary_relation_exprt{il, ID_lt, ir};
            static unsigned swap_ctr = 0;
            std::string sn = "__set_sort_swap_" + std::to_string(swap_ctr++);
            std::string sq = qualify_name(sn);
            irep_idt si{sq};
            if(symbol_table.lookup(si) == nullptr)
            {
              symbolt ss{si, sdata_type.element_type(), "python"};
              ss.base_name = sn;
              ss.is_lvalue = true;
              ss.is_state_var = true;
              symbol_table.add(ss);
            }
            symbol_exprt sv = symbol_table.lookup_ref(si).symbol_expr();
            code_blockt swap;
            swap.add(code_frontend_assignt{sv, index_exprt{sdata, il}});
            swap.add(code_frontend_assignt{
              index_exprt{sdata, il}, index_exprt{sdata, ir}});
            swap.add(code_frontend_assignt{index_exprt{sdata, ir}, sv});
            pending_checks.push_back(
              code_ifthenelset{do_swap, std::move(swap)});
          }
        }
        return std::move(stmp);
      }
    }
    // An iterable the model does not sort: a list of any values (its
    // elements are not ints: a list of ints compared unequal to every list
    // of str, a false proof).
    return side_effect_expr_nondett{
      python_list_type(python_value_type()), get_location(expr)};
  }
  // PLib builtins: sum(iterable) — sum of elements
  else if(func_name == "sum")
  {
    // PLR: sum(iterable, /, start=0). The fold below models the ITERABLE
    // only; the start value is added to the result afterwards. A keyword
    // (start=...) or **spread is not folded (fold-soundness rule:
    // sum([1,2,3], 10) folded to 6 -- a false proof).
    if(
      args.is_array() && !as_array(args).empty() &&
      fold_covers_call_shape(expr, 2))
    {
      const jsont &sum_arg_ast = *as_array(args).begin();
      exprt arg = convert_expression(sum_arg_ast);
      if(!arg.is_nil() && is_python_list_type(arg.type()))
      {
        // PLR §6.2.9: sum() over a generator consumes its REMAINING items. If
        // the arg is a Name-bound generator with a live cursor, start from
        // data[cursor:] (not 0) and mark it exhausted; otherwise start at 0.
        const auto sum_cursor = generator_cursor_for_arg(sum_arg_ast);
        const exprt sum_start = sum_cursor
                                  ? static_cast<exprt>(*sum_cursor)
                                  : from_integer(0, signedbv_typet{64});
        const auto &list_st = to_struct_type(arg.type());
        const auto &data_type = to_array_type(list_st.components()[1].type());
        member_exprt length{arg, "length", signedbv_typet{64}};
        member_exprt data{arg, "data", data_type};
        emit_scan_bound_guard(length, get_location(expr));

        // PLR §6.10: sum() starts at 0 and adds each element, so a concretely
        // non-numeric element type (str/list/...) raises TypeError
        // ('unsupported operand type(s) for +'). python_value (Any, e.g. *args)
        // is NOT flagged -- a violation cannot be proven.
        {
          const typet &et = data_type.element_type();
          const bool numeric = et.id() == ID_signedbv ||
                               et.id() == ID_unsignedbv ||
                               et.id() == ID_floatbv || et.id() == ID_c_bool ||
                               et.id() == ID_bool || et.id() == ID_fixedbv;
          if(!numeric && !is_python_value_type(et))
          {
            // (an empty sequence adds nothing: sum is the start, 0)
            const exprt nonempty =
              binary_relation_exprt{length, ID_gt, sum_start};
            emit_conditional_exception(nonempty, "TypeError");
            if(as_array(args).size() == 1)
              return if_exprt{
                nonempty,
                side_effect_expr_nondett{python_int_type(), get_location(expr)},
                from_integer(0, python_int_type())};
            return side_effect_expr_nondett{
              python_int_type(), get_location(expr)};
          }
        }

        // PLR §6.2.5: if the list element type is python_value
        // (typical for *args), unwrap each element to its
        // numeric content. Otherwise accumulate at the element
        // type directly.
        bool elem_is_value = is_python_value_type(data_type.element_type());
        // PLR builtins sum: start + e0 + e1 + ..., each `+` by the operands'
        // runtime types. Tagged elements are added by tagged_arithmetic (an
        // int accumulator read each element's int payload: a float element
        // counted as 0). A non-numeric element raises TypeError.
        if(elem_is_value)
        {
          exprt acc = wrap_value(from_integer(0, python_int_type()));
          if(as_array(args).size() >= 2)
          {
            exprt st = convert_expression(*std::next(as_array(args).begin()));
            if(
              st.is_nil() ||
              (st.type().id() != ID_signedbv && st.type().id() != ID_integer &&
               st.type().id() != ID_floatbv && st.type().id() != ID_bool &&
               !is_python_value_type(st.type())))
              return side_effect_expr_nondett{
                python_value_type(), get_location(expr)};
            acc = is_python_value_type(st.type()) ? st : wrap_value(st);
          }
          static unsigned tsum_ctr = 0;
          const std::string nm = "__tagged_sum_" + std::to_string(tsum_ctr++);
          const irep_idt id{qualify_name(nm)};
          symbolt ts{id, python_value_type(), "python"};
          ts.base_name = nm;
          ts.is_lvalue = true;
          ts.is_state_var = true;
          ts.is_static_lifetime = current_function.empty();
          symbol_table.add(ts);
          const symbol_exprt t = symbol_table.lookup_ref(id).symbol_expr();
          pending_checks.push_back(code_frontend_assignt{t, acc});
          // CPython 3.12 (builtin_sum_impl): ints add exactly while the
          // sum is an int; from the first float on (or a float start) the
          // sum is a float, compensated (float_sum_state)
          float_sum_statet fs = float_sum_state(get_location(expr));
          pending_checks.push_back(code_frontend_assignt{
            fs.active, python_value_is(t, python_type_tagt::FLOAT)});
          pending_checks.push_back(
            code_frontend_assignt{fs.hi, python_value_float(t)});
          for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
          {
            const exprt idx = from_integer(i, signedbv_typet{64});
            const exprt in_range = and_exprt{
              binary_relation_exprt{idx, ID_ge, sum_start},
              binary_relation_exprt{idx, ID_lt, length}};
            const index_exprt elem{data, idx};
            const std::size_t before = pending_checks.size();
            const exprt is_float =
              python_value_is(elem, python_type_tagt::FLOAT);
            emit_conditional_exception(
              not_exprt{or_exprt{
                or_exprt{
                  python_value_is(elem, python_type_tagt::INT),
                  python_value_is(elem, python_type_tagt::BOOL)},
                is_float}},
              "TypeError");
            const exprt elem_double = if_exprt{
              is_float,
              python_value_float(elem),
              typecast_exprt{
                unwrap_value(elem, python_int_type()), double_type()}};
            // the int sum and its first float: added plainly
            code_blockt start_float;
            start_float.add(code_frontend_assignt{
              fs.hi,
              plus_exprt{
                typecast_exprt{
                  unwrap_value(t, python_int_type()), double_type()},
                python_value_float(elem)}});
            start_float.add(code_frontend_assignt{fs.active, true_exprt{}});
            code_blockt int_add;
            int_add.add(code_frontend_assignt{
              t, tagged_arithmetic("Add", t, elem, expr)});
            pending_checks.push_back(code_ifthenelset{
              fs.active,
              float_sum_add(fs, elem_double),
              code_ifthenelset{is_float, start_float, int_add}});
            guard_pending_checks(before, in_range);
          }
          pending_checks.push_back(code_ifthenelset{
            fs.active,
            code_frontend_assignt{
              t,
              make_python_value(
                python_type_tagt::FLOAT, float_sum_result(fs))}});
          if(sum_cursor)
            pending_checks.push_back(
              code_frontend_assignt{*sum_cursor, length});
          return std::move(t);
        }
        // builtin_sum_impl: start + e0 + e1 + ... by the operands' types.
        // An int start (default 0) with int or bool items sums as an int
        // (True + True is 2); a float start, or the first float item,
        // makes the sum a float, compensated from there on (cs_add). A
        // float list summed from an int start is that int when empty.
        const typet &et = data_type.element_type();
        const bool elem_float = et.id() == ID_floatbv;
        exprt start = from_integer(0, python_int_type());
        if(as_array(args).size() >= 2)
        {
          exprt st = convert_expression(*std::next(as_array(args).begin()));
          if(
            st.is_nil() ||
            (st.type().id() != ID_signedbv && st.type().id() != ID_integer &&
             st.type().id() != ID_floatbv && st.type().id() != ID_bool))
          {
            return side_effect_expr_nondett{
              python_int_type(), get_location(expr)};
          }
          start = st;
        }
        const bool start_float = start.type().id() == ID_floatbv;
        // a start that is neither exactly an int nor a float (a bool) takes
        // the generic path: plain additions, and the start itself when
        // nothing is added
        const bool start_generic = start.type().id() == ID_bool;
        const exprt nonempty = simplify_expr(
          binary_relation_exprt{length, ID_gt, sum_start},
          namespacet{symbol_table});
        auto start_or = [&](const exprt &sum) -> exprt
        {
          if(!start_generic || nonempty.is_true())
            return sum;
          return if_exprt{
            binary_relation_exprt{length, ID_gt, sum_start},
            wrap_value(sum),
            wrap_value(start)};
        };
        auto as_int = [&](const exprt &e) -> exprt
        {
          if(e.type().id() == ID_bool)
            return if_exprt{
              e,
              from_integer(1, python_int_type()),
              from_integer(0, python_int_type())};
          return typecast_exprt::conditional_cast(e, python_int_type());
        };
        auto fresh = [&](const typet &t)
        {
          static unsigned sum_counter = 0;
          const std::string nm = "__sum_" + std::to_string(sum_counter++);
          const irep_idt id{qualify_name(nm)};
          symbolt ts{id, t, "python"};
          ts.base_name = nm;
          ts.is_lvalue = true;
          ts.is_state_var = true;
          ts.is_static_lifetime = current_function.empty();
          symbol_table.add(ts);
          return symbol_table.lookup_ref(id).symbol_expr();
        };
        auto in_range_at = [&](std::size_t i)
        {
          const exprt idx = from_integer(i, signedbv_typet{64});
          return and_exprt{
            binary_relation_exprt{idx, ID_ge, sum_start},
            binary_relation_exprt{idx, ID_lt, length}};
        };
        auto item = [&](std::size_t i)
        { return index_exprt{data, from_integer(i, signedbv_typet{64})}; };
        const namespacet ns{symbol_table};
        if(!elem_float && !start_float)
        {
          // An int sum. Constant items: computed here, with the model bound
          // of the 64-bit int model.
          const exprt len_c = simplify_expr(length, ns);
          const exprt from_c = simplify_expr(sum_start, ns);
          mp_integer n, from, acc;
          bool folded = len_c.is_constant() && from_c.is_constant() &&
                        !to_integer(to_constant_expr(len_c), n) &&
                        !to_integer(to_constant_expr(from_c), from);
          if(folded)
          {
            const exprt s0 = simplify_expr(as_int(start), ns);
            folded = s0.is_constant() && !to_integer(to_constant_expr(s0), acc);
          }
          for(mp_integer i = from; folded && i < n; ++i)
          {
            mp_integer v;
            const exprt e = simplify_expr(
              as_int(index_exprt{data, from_integer(i, signedbv_typet{64})}),
              ns);
            folded = e.is_constant() && !to_integer(to_constant_expr(e), v);
            acc += v;
          }
          if(folded)
          {
            const typet t = python_int_type();
            if(
              t.id() == ID_signedbv &&
              (acc >= power(2, 63) || acc < -power(2, 63)))
            {
              emit_int_overflow_guard(false_exprt{}, get_location(expr));
              return side_effect_expr_nondett{t, get_location(expr)};
            }
            if(sum_cursor)
              pending_checks.push_back(
                code_frontend_assignt{*sum_cursor, length});
            if(start_generic && n <= from)
              return start;
            return from_integer(acc, t);
          }
          const symbol_exprt tmp = fresh(python_int_type());
          pending_checks.push_back(code_frontend_assignt{tmp, as_int(start)});
          for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
            pending_checks.push_back(code_ifthenelset{
              in_range_at(i),
              code_frontend_assignt{tmp, plus_exprt{tmp, as_int(item(i))}}});
          if(sum_cursor)
            pending_checks.push_back(
              code_frontend_assignt{*sum_cursor, length});
          return start_or(tmp);
        }
        // A float sum (float_sum_state); int items of a float start are
        // converted to the nearest double (PyLong_AsDouble)
        const float_sum_statet fs = float_sum_state(get_location(expr));
        pending_checks.push_back(code_frontend_assignt{
          fs.active,
          constant_exprt{start_float ? ID_true : ID_false, bool_typet{}}});
        pending_checks.push_back(code_frontend_assignt{
          fs.hi,
          start_float ? start
                      : exprt{typecast_exprt{as_int(start), double_type()}}});
        for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
        {
          const exprt x =
            elem_float ? exprt{item(i)}
                       : exprt{typecast_exprt{as_int(item(i)), double_type()}};
          code_blockt first;
          first.add(code_frontend_assignt{fs.hi, plus_exprt{fs.hi, x}});
          first.add(code_frontend_assignt{fs.active, true_exprt{}});
          // (the generic path adds plainly)
          codet next =
            start_generic
              ? codet{code_frontend_assignt{fs.hi, plus_exprt{fs.hi, x}}}
              : float_sum_add(fs, x);
          pending_checks.push_back(code_ifthenelset{
            in_range_at(i),
            code_ifthenelset{fs.active, std::move(next), std::move(first)}});
        }
        if(sum_cursor)
          pending_checks.push_back(code_frontend_assignt{*sum_cursor, length});
        const symbol_exprt tmp = fresh(double_type());
        pending_checks.push_back(
          code_frontend_assignt{tmp, float_sum_result(fs)});
        // the int start of an empty float list (or the start itself)
        if(start_float || nonempty.is_true())
          return std::move(tmp);
        return if_exprt{
          fs.active,
          wrap_value(tmp),
          wrap_value(start_generic ? start : as_int(start))};
      }
    }
    return side_effect_expr_nondett{python_int_type(), get_location(expr)};
  }
  // PLib builtins: range() as expression → list
  else if(func_name == "range")
  {
    // PLR §6.10.2: arity (0 or >3 positional -> TypeError). The zero-step
    // ValueError is emitted after the step is converted, below.
    if(emit_range_arg_checks(args, nullptr))
      return side_effect_expr_nondett{
        python_list_type(python_int_type()), get_location(expr)};
    if(args.is_array() && !as_array(args).empty())
    {
      exprt start, stop, step;
      auto it = as_array(args).begin();
      if(as_array(args).size() == 1)
      {
        start = from_integer(0, python_int_type());
        stop = convert_expression(*it);
        step = from_integer(1, python_int_type());
      }
      else
      {
        start = convert_expression(*it);
        ++it;
        stop = convert_expression(*it);
        step = from_integer(1, python_int_type());
        if(as_array(args).size() >= 3)
        {
          ++it;
          step = convert_expression(*it);
        }
      }
      start = safe_typecast(start, python_int_type());
      stop = safe_typecast(stop, python_int_type());
      step = safe_typecast(step, python_int_type());
      // PLR §6.10.2: zero step -> ValueError (literal or symbolic).
      if(as_array(args).size() >= 3)
        emit_conditional_exception(
          equal_exprt{step, from_integer(0, step.type())}, "ValueError");

      return materialise_range(start, stop, step, get_location(expr));
    }
    return side_effect_expr_nondett{
      python_list_type(python_int_type()), get_location(expr)};
  }
  // PLib builtins: round(number) → nearest integer
  else if(func_name == "round")
  {
    // Library "Built-in Functions": round(number, ndigits=None). Without
    // ndigits (or with None) the result is an int; with ndigits it has the
    // type of number (float.__round__ returns a float, int.__round__ an
    // int). Halfway cases are rounded to even, on the exact binary value of
    // a float: round(2.5) == 2, round(0.125, 2) == 0.12.
    if(!args.is_array() || as_array(args).empty())
      return side_effect_expr_nondett{python_int_type(), get_location(expr)};
    const source_locationt loc = get_location(expr);
    auto ait = as_array(args).begin();
    exprt arg = convert_expression(*ait);
    // PLR §6.10: round(x) requires a number (or a __round__ method). A str
    // operand raises TypeError ('type str doesn't define __round__ method').
    if(is_python_string_type(arg.type()))
    {
      emit_conditional_exception(true_exprt{}, "TypeError");
      return side_effect_expr_nondett{python_int_type(), loc};
    }
    std::optional<exprt> nd;
    if(++ait != as_array(args).end())
    {
      const jsont &j = *ait;
      if(!(is_node_type(j, "Constant") && json_member(j, "value").is_null()))
        nd = convert_expression(j);
    }
    const bool is_float = arg.type().id() == ID_floatbv;
    const bool is_int =
      arg.type().id() == ID_signedbv || arg.type().id() == ID_unsignedbv ||
      arg.type().id() == ID_integer || arg.type().id() == ID_bool;
    const typet result_type =
      nd.has_value() && is_float ? typet{double_type()} : python_int_type();
    if(!is_float && !is_int)
      return side_effect_expr_nondett{result_type, loc};
    // ndigits must be an int ('float' object cannot be interpreted as an
    // integer).
    std::optional<mp_integer> ndv;
    if(nd.has_value())
    {
      if(nd->type().id() == ID_floatbv)
      {
        emit_conditional_exception(true_exprt{}, "TypeError");
        return side_effect_expr_nondett{result_type, loc};
      }
      const exprt nds = simplify_expr(*nd, namespacet{symbol_table});
      if(nds.is_constant())
      {
        mp_integer v;
        if(nds.type().id() == ID_bool)
          ndv = mp_integer{nds.is_true() ? 1 : 0};
        else if(!to_integer(to_constant_expr(nds), v))
          ndv = v;
      }
    }
    const long n = ndv.has_value() ? (*ndv > 100000    ? 100000
                                      : *ndv < -100000 ? -100000
                                                       : ndv->to_long())
                                   : 0;
    // An int value of the model: exact, or the definite-overflow report.
    auto int_result = [&](const mp_integer &k) -> exprt
    {
      const typet &it = python_int_type();
      if(it.id() == ID_signedbv)
      {
        const auto &bt = to_signedbv_type(it);
        if(k < bt.smallest() || k > bt.largest())
        {
          emit_int_overflow_guard(false_exprt{}, loc);
          return from_integer(0, it);
        }
      }
      return from_integer(k, it);
    };
    if(is_float)
    {
      const auto xv = try_eval_double(arg);
      if(xv.has_value() && (!nd.has_value() || ndv.has_value()))
      {
        const double x = *xv;
        if(!nd.has_value())
        {
          if(std::isnan(x))
          {
            emit_conditional_exception(true_exprt{}, "ValueError");
            return side_effect_expr_nondett{python_int_type(), loc};
          }
          if(std::isinf(x))
          {
            emit_conditional_exception(true_exprt{}, "OverflowError");
            return side_effect_expr_nondett{python_int_type(), loc};
          }
          return int_result(python_round_float_to_int(x));
        }
        if(!std::isfinite(x))
          return double_to_floatbv(x);
        const auto r = python_round_float(x, n);
        if(!r.has_value())
        {
          // 'rounded value too large to represent'
          emit_conditional_exception(true_exprt{}, "OverflowError");
          return side_effect_expr_nondett{double_type(), loc};
        }
        return double_to_floatbv(*r);
      }
      if(!nd.has_value())
      {
        // A float value: the integral value nearest to it, ties to even
        // (an infinity raises OverflowError, a NaN ValueError).
        emit_conditional_exception(isinf_exprt{arg}, "OverflowError");
        emit_conditional_exception(isnan_exprt{arg}, "ValueError");
        return float_to_python_int(
          arg, ieee_floatt::rounding_modet::ROUND_TO_EVEN, loc);
      }
      return side_effect_expr_nondett{double_type(), loc};
    }
    // An int (or bool): itself, unless ndigits is negative.
    exprt xi = arg.type().id() == ID_bool
                 ? exprt{if_exprt{
                     arg,
                     from_integer(1, python_int_type()),
                     from_integer(0, python_int_type())}}
                 : typecast_exprt::conditional_cast(arg, python_int_type());
    if(!nd.has_value() || (ndv.has_value() && *ndv >= 0))
      return xi;
    if(ndv.has_value())
    {
      const exprt xs = simplify_expr(xi, namespacet{symbol_table});
      mp_integer xv;
      if(xs.is_constant() && !to_integer(to_constant_expr(xs), xv))
        return int_result(python_round_int(xv, n));
    }
    return side_effect_expr_nondett{python_int_type(), loc};
  }
  // PLib builtins: divmod(a, b) returns (a // b, a % b)
  else if(func_name == "divmod")
  {
    if(args.is_array() && as_array(args).size() >= 2)
    {
      auto it = as_array(args).begin();
      exprt a = convert_expression(*it);
      ++it;
      exprt b = convert_expression(*it);
      // PLR §6.7: divmod with any float arg → float result
      // (using true division and floor). Detect float BEFORE
      // typecasting to int, otherwise 7.5 becomes 7 and the
      // remainder is wrong.
      bool is_float =
        a.type().id() == ID_floatbv || b.type().id() == ID_floatbv;
      typet result_type = is_float ? double_type() : python_int_type();
      if(is_float)
      {
        a = safe_typecast(a, double_type());
        b = safe_typecast(b, double_type());
      }
      else
      {
        a = safe_typecast(a, python_int_type());
        b = safe_typecast(b, python_int_type());
      }
      // PLR §6.7: divmod(a, 0) raises ZeroDivisionError (mirrors a // 0 / a % 0,
      // which were already checked but divmod was not).
      emit_conditional_exception(
        is_float ? exprt{ieee_float_equal_exprt{b, safe_zero(b.type())}}
                 : exprt{equal_exprt{b, safe_zero(b.type())}},
        "ZeroDivisionError");
      struct_typet::componentst comps;
      comps.push_back(struct_typet::componentt{"_0", result_type});
      comps.push_back(struct_typet::componentt{"_1", result_type});
      struct_typet tuple_type{comps};
      tuple_type.set_tag("python_tuple");
      // PLR §6.7: divmod uses floor division and Python modulo
      if(result_type.id() == ID_floatbv)
      {
        // Float divmod: CPython's _float_div_mod
        const auto qr = python_float_divmod(a, b, get_location(expr));
        return struct_exprt{{qr.first, qr.second}, tuple_type};
      }
      exprt quotient = div_exprt{a, b};
      exprt remainder = mod_exprt{a, b};
      exprt has_remainder =
        notequal_exprt{remainder, from_integer(0, a.type())};
      // Signs differ; bitwise xor is not defined on unbounded ints.
      exprt diff_sign = notequal_exprt{
        binary_relation_exprt{a, ID_lt, from_integer(0, a.type())},
        binary_relation_exprt{b, ID_lt, from_integer(0, b.type())}};
      exprt floor_q = minus_exprt{
        quotient,
        if_exprt{
          and_exprt{has_remainder, diff_sign},
          from_integer(1, a.type()),
          from_integer(0, a.type())}};
      exprt py_mod = if_exprt{
        and_exprt{has_remainder, diff_sign},
        plus_exprt{remainder, b},
        remainder};
      return struct_exprt{{floor_q, py_mod}, tuple_type};
    }
    return side_effect_expr_nondett{python_int_type(), get_location(expr)};
  }
  // str() — return nondet string
  else if(func_name == "str")
  {
    // str() of a type object: `<class 'int'>`
    if(
      args.is_array() && as_array(args).size() == 1 &&
      type_object_id(*as_array(args).begin(), false))
      return type_object_name(
        *type_object_id(*as_array(args).begin()), true, get_location(expr));
    if(args.is_array() && !as_array(args).empty())
    {
      exprt arg = convert_expression(*as_array(args).begin());
      // str(string) — return as-is
      if(is_python_string_type(arg.type()))
        return arg;
      // str(bool) — "True" or "False"
      if(arg.type().id() == ID_bool || arg.type().id() == ID_c_bool)
      {
        if(arg.is_true())
          return python_string_literal("True");
        if(arg.is_false())
          return python_string_literal("False");
      }
      // str() of a runtime-typed value: by its run-time type.
      if(is_python_value_type(arg.type()))
        return python_value_to_str(arg, get_location(expr));
      // str(exception object): its class's __str__, else BaseException's
      // (PLR 7.8, library "Built-in Exceptions").
      {
        exprt obj = arg;
        if(
          obj.type().id() == ID_pointer &&
          is_exception_object_struct(to_pointer_type(obj.type()).base_type()))
          obj = dereference_exprt{obj};
        if(is_exception_object_struct(obj.type()))
          return exception_object_str(obj, get_location(expr));
      }
      // str(class_instance) — call __str__ if available
      if(arg.type().id() == ID_struct)
      {
        const auto &tag = to_struct_type(arg.type()).get_tag();
        if(id2string(tag) == "python_complex")
        {
          // PLR §6.10.1: str(complex) follows CPython format:
          //   0+0j → "0j"
          //   real == 0 → "Nj" / "-Nj" (compact form)
          //   imag == 0 → "(N+0j)" / "(-N+0j)"
          //   mixed → "(real+imagj)" / "(real-imagj)"
          // Constant-fold via try_eval_double on the struct fields.
          if(arg.id() == ID_struct && arg.operands().size() >= 2)
          {
            auto re = try_eval_double(arg.operands()[0]);
            auto im = try_eval_double(arg.operands()[1]);
            if(re.has_value() && im.has_value())
            {
              double r = re.value(), i = im.value();
              auto fmt = [](double d) -> std::string
              {
                if(d == std::floor(d) && std::abs(d) < 1e15)
                  return std::to_string(static_cast<long long>(d));
                std::ostringstream oss;
                oss << d;
                std::string s = oss.str();
                if(s.find('.') != std::string::npos)
                  while(s.size() > 1 && s.back() == '0' &&
                        s[s.size() - 2] != '.')
                    s.pop_back();
                return s;
              };
              std::string out;
              if(r == 0.0 && i == 0.0)
                out = "0j";
              else if(r == 0.0)
                out = fmt(i) + "j";
              else
              {
                std::string sr = fmt(r);
                std::string sep = i >= 0 ? "+" : "-";
                std::string si = fmt(std::fabs(i));
                out = "(" + sr + sep + si + "j)";
              }
              return python_string_literal(out);
            }
          }
          // Symbol bound via complex_literals — look up the
          // struct value and recurse.
          if(arg.id() == ID_symbol)
          {
            auto sid = to_symbol_expr(arg).get_identifier();
            auto it = complex_literals.find(sid);
            if(
              it != complex_literals.end() && it->second.id() == ID_struct &&
              it->second.operands().size() >= 2)
            {
              auto re = try_eval_double(it->second.operands()[0]);
              auto im = try_eval_double(it->second.operands()[1]);
              if(re.has_value() && im.has_value())
              {
                double r = re.value(), i = im.value();
                auto fmt = [](double d) -> std::string
                {
                  if(d == std::floor(d) && std::abs(d) < 1e15)
                    return std::to_string(static_cast<long long>(d));
                  std::ostringstream oss;
                  oss << d;
                  std::string s = oss.str();
                  if(s.find('.') != std::string::npos)
                    while(s.size() > 1 && s.back() == '0' &&
                          s[s.size() - 2] != '.')
                      s.pop_back();
                  return s;
                };
                std::string out;
                if(r == 0.0 && i == 0.0)
                  out = "0j";
                else if(r == 0.0)
                  out = fmt(i) + "j";
                else
                {
                  std::string sr = fmt(r);
                  std::string sep = i >= 0 ? "+" : "-";
                  std::string si = fmt(std::fabs(i));
                  out = "(" + sr + sep + si + "j)";
                }
                return python_string_literal(out);
              }
            }
          }
          // Non-constant python_complex (e.g., result of
          // complex arithmetic) — return a placeholder string
          // matching CPython-incompatible-but-test-friendly
          // behaviour. This is a tradeoff: precision-folding
          // for arithmetic results would require carrying
          // through the addition / multiplication symbolically.
          if(arg.id() == ID_struct || arg.id() == ID_symbol)
            return python_string_literal("(complex)");
        }
        if(id2string(tag).substr(0, 13) == "python_class_")
        {
          std::string cls = id2string(tag).substr(13); // strip "python_class_"
          irep_idt str_id{"python::" + cls + "::__str__"};
          const symbolt *str_sym = symbol_table.lookup(str_id);
          if(str_sym != nullptr)
          {
            // PLR §3.3.1: __str__ must return a str. A concretely non-str
            // return type raises TypeError ('__str__ returned non-string').
            if(dunder_return_type_violation(str_sym, "str"))
              return python_string_literal("");
            exprt self_ptr = address_of_exprt{arg};
            side_effect_expr_function_callt call{
              str_sym->symbol_expr(),
              {self_ptr},
              python_string_type(),
              get_location(expr)};
            return std::move(call);
          }
        }
      }
      // str(float) — convert at conversion time via try_eval_double.
      // Integers are EXCLUDED here and handled exactly below
      // (to_integer for a constant, cprover_string_of_int for a
      // symbolic int): routing an integer through try_eval_double's
      // `double` loses precision above 2^53 — e.g. str(9007199515875289)
      // became "9.0072e+15". Floats legitimately use the double path
      // (it is their representation).
      // A bool (PLR 3.2, `str(True)` is "True"; the double fold below
      // printed a folded True as "1").
      if(arg.type().id() == ID_bool)
      {
        const exprt b = simplify_expr(arg, namespacet{symbol_table});
        if(b.is_true())
          return python_string_literal("True");
        if(b.is_false())
          return python_string_literal("False");
        return if_exprt{
          arg, python_string_literal("True"), python_string_literal("False")};
      }
      if(arg.type().id() != ID_signedbv && arg.type().id() != ID_integer)
      {
        auto ev = try_eval_double(arg);
        if(ev.has_value())
        {
          double d = ev.value();
          std::string s;
          // An integer-typed operand routed here (rare) prints without a
          // decimal point; a genuine FLOAT uses CPython's repr
          // (py_float_repr) -- the previous 6-digit ostream path both
          // truncated precision (str(0.1234567) -> "0.123457") and
          // dropped the ".0" on whole floats (str(1.0) -> "1"), WRONG
          // constants that could be asserted (a false proof).
          if(
            d == std::floor(d) && std::abs(d) < 1e15 &&
            (arg.type().id() == ID_signedbv || arg.type().id() == ID_integer ||
             (arg.id() == ID_symbol && arg.type().id() != ID_floatbv)))
            s = std::to_string(static_cast<long long>(d));
          else
            s = py_float_repr(d);
          return python_string_literal(s);
        }
      }
      // str(float_constant): CPython repr (see py_float_repr).
      if(arg.is_constant() && arg.type().id() == ID_floatbv)
      {
        auto fev = try_eval_double(arg);
        if(fev.has_value())
          return python_string_literal(py_float_repr(*fev));
      }
      // An int: exact (also beyond int64 for constants).
      if(arg.type().id() == ID_signedbv || arg.type().id() == ID_integer)
        return python_string_of_int(arg, get_location(expr));
      // Symbolic float: string_of_float (Python floats are
      // double-precision).
      if(arg.type().id() == ID_floatbv)
        return string_of_float(arg, get_location(expr));

      return side_effect_expr_nondett{python_string_type(), get_location(expr)};
    }
    // str() with no arguments → empty string
    return python_string_literal("");
  }
  // all(genexp) / any(genexp) — unroll for literal iterables
  else if(func_name == "all" || func_name == "any")
  {
    if(args.is_array() && !as_array(args).empty())
    {
      const jsont &arg = *as_array(args).begin();
      if(is_node_type(arg, "GeneratorExp"))
      {
        const jsont &elt = json_member(arg, "elt");
        const jsont &generators = json_member(arg, "generators");
        // 2-level nested generator: `all(EXPR for x in xs for y in ys)`.
        // Both iter sources may be literal lists or Name
        // references that bind to list literals; no var
        // shadowing (xs's loop var != ys's loop var). Unrolls
        // the cartesian product, substitutes both vars in EXPR,
        // and accumulates via AND/OR. Higher-arity nesting and
        // var-shadowing fall through to the single-generator
        // path below.
        if(
          generators.is_array() && as_array(generators).size() == 2 &&
          !as_array(generators).empty())
        {
          // Helper: extract list elements as exprts when iter is
          // a Name binding to a list literal.
          auto fetch_struct_elements =
            [&](const jsont &iter_node) -> std::vector<exprt>
          {
            std::vector<exprt> out;
            if(is_node_type(iter_node, "Name"))
            {
              std::string nm = json_string(json_member(iter_node, "id"));
              irep_idt sid{qualify_name(nm)};
              auto it = list_literals.find(sid);
              if(
                it != list_literals.end() && it->second.id() == ID_struct &&
                it->second.operands().size() >= 2)
              {
                const exprt &len_e = it->second.operands()[0];
                const exprt &data = it->second.operands()[1];
                if(len_e.is_constant() && data.id() == ID_array)
                {
                  mp_integer len_v;
                  if(!to_integer(to_constant_expr(len_e), len_v))
                  {
                    auto n = static_cast<std::size_t>(len_v.to_long());
                    for(std::size_t k = 0; k < n && k < data.operands().size();
                        ++k)
                      out.push_back(data.operands()[k]);
                  }
                }
              }
            }
            return out;
          };
          auto gens_it = as_array(generators).begin();
          const jsont &gen_outer = *gens_it++;
          const jsont &gen_inner = *gens_it;
          const jsont &outer_iter = json_member(gen_outer, "iter");
          const jsont &inner_iter = json_member(gen_inner, "iter");
          std::string outer_var =
            json_string(json_member(json_member(gen_outer, "target"), "id"));
          std::string inner_var =
            json_string(json_member(json_member(gen_inner, "target"), "id"));
          if(outer_var != inner_var)
          {
            // Build the outer / inner element vectors.
            std::vector<exprt> outer_vals;
            std::vector<exprt> inner_vals;
            if(is_node_type(outer_iter, "List"))
            {
              const jsont &el = json_member(outer_iter, "elts");
              if(el.is_array())
                for(const auto &e : as_array(el))
                  outer_vals.push_back(convert_expression(e));
            }
            else
            {
              outer_vals = fetch_struct_elements(outer_iter);
            }
            if(is_node_type(inner_iter, "List"))
            {
              const jsont &el = json_member(inner_iter, "elts");
              if(el.is_array())
                for(const auto &e : as_array(el))
                  inner_vals.push_back(convert_expression(e));
            }
            else
            {
              inner_vals = fetch_struct_elements(inner_iter);
            }
            if(!outer_vals.empty() && !inner_vals.empty())
            {
              irep_idt o_id{qualify_name(outer_var)};
              irep_idt i_id{qualify_name(inner_var)};
              if(symbol_table.lookup(o_id) == nullptr)
              {
                symbolt s{o_id, python_int_type(), "python"};
                s.base_name = outer_var;
                s.is_lvalue = true;
                s.is_state_var = true;
                symbol_table.add(s);
              }
              if(symbol_table.lookup(i_id) == nullptr)
              {
                symbolt s{i_id, python_int_type(), "python"};
                s.base_name = inner_var;
                s.is_lvalue = true;
                s.is_state_var = true;
                symbol_table.add(s);
              }
              exprt result = (func_name == "all") ? exprt{true_exprt{}}
                                                  : exprt{false_exprt{}};
              const jsont &outer_ifs = json_member(gen_outer, "ifs");
              const jsont &inner_ifs = json_member(gen_inner, "ifs");
              auto subst_pair =
                [&](exprt &e, const exprt &outer_v, const exprt &inner_v)
              {
                std::function<void(exprt &)> sub = [&](exprt &x)
                {
                  if(x.id() == ID_symbol)
                  {
                    auto sid = to_symbol_expr(x).get_identifier();
                    if(sid == o_id)
                      x = outer_v;
                    else if(sid == i_id)
                      x = inner_v;
                    return;
                  }
                  for(auto &op : x.operands())
                    sub(op);
                };
                sub(e);
              };
              for(const exprt &outer_val : outer_vals)
              {
                for(const exprt &inner_val : inner_vals)
                {
                  exprt elt_expr = convert_expression(elt);
                  subst_pair(elt_expr, outer_val, inner_val);
                  if(elt_expr.type() != bool_typet{})
                    elt_expr = typecast_exprt{elt_expr, bool_typet{}};
                  exprt filter = true_exprt{};
                  auto add_filter = [&](const jsont &ifs_node)
                  {
                    if(!ifs_node.is_array())
                      return;
                    for(const auto &fn : as_array(ifs_node))
                    {
                      exprt fp = convert_expression(fn);
                      subst_pair(fp, outer_val, inner_val);
                      if(fp.type() != bool_typet{})
                        fp = safe_typecast(fp, bool_typet{});
                      filter = and_exprt{filter, fp};
                    }
                  };
                  add_filter(outer_ifs);
                  add_filter(inner_ifs);
                  if(func_name == "all")
                    result =
                      and_exprt{result, or_exprt{not_exprt{filter}, elt_expr}};
                  else
                    result = or_exprt{result, and_exprt{filter, elt_expr}};
                }
              }
              return result;
            }
          }
        }
        if(generators.is_array() && !as_array(generators).empty())
        {
          const jsont &gen = *as_array(generators).begin();
          const jsont &gen_iter = json_member(gen, "iter");
          const jsont &gen_target = json_member(gen, "target");
          std::string iter_var = json_string(json_member(gen_target, "id"));
          // PLR §6.2.4: 'for x in xs if PRED(x)' filter clause —
          // skip elements that fail PRED. We support a single
          // generator with zero-or-more 'if' clauses ANDed
          // together (the common case).
          const jsont &gen_ifs = json_member(gen, "ifs");

          if(
            is_node_type(gen_iter, "List") || is_node_type(gen_iter, "Name") ||
            is_node_type(gen_iter, "Call"))
          {
            // Get the iterable elements
            exprt iterable = convert_expression(gen_iter);
            const jsont *elts_json = nullptr;
            if(is_node_type(gen_iter, "List"))
              elts_json = &json_member(gen_iter, "elts");

            if(elts_json != nullptr && elts_json->is_array())
            {
              // Literal list: unroll
              std::string qname = qualify_name(iter_var);
              irep_idt iter_sym_id{qname};
              if(symbol_table.lookup(iter_sym_id) == nullptr)
              {
                symbolt sym{iter_sym_id, python_int_type(), "python"};
                sym.base_name = iter_var;
                sym.is_lvalue = true;
                sym.is_state_var = true;
                symbol_table.add(sym);
              }

              exprt result = (func_name == "all") ? exprt{true_exprt{}}
                                                  : exprt{false_exprt{}};

              static unsigned genexp_unroll_ctr = 0;
              for(const auto &val_json : as_array(*elts_json))
              {
                exprt val = convert_expression(val_json);
                // Bind the generator variable BY ASSIGNMENT for this
                // element: retype the symbol to the element's type,
                // emit `var = val` as a pending check, and convert the
                // body with the symbol in scope. The previous
                // post-conversion raw substitution could not retype an
                // already-built expression (a str element compared
                // against an Any-typed outer variable produced
                // ill-typed equalities that reached the solver as
                // invariant failures), and it missed occurrences of
                // the symbol inside auxiliary statements the body
                // conversion emits (e.g. string-solver applications),
                // which then read a stale or garbage binding.
                //
                // Each element's contribution is captured in a fresh
                // bool temporary assigned IMMEDIATELY after the
                // binding, because the accumulated result expression is
                // only evaluated once at the end — reading `var` there
                // would see the LAST element's binding for every
                // disjunct (a false-proof bug caught by ground-truth
                // probes during development).
                // PLR, built-ins any/all: the first element that decides
                // stops the iteration; the later ones are not evaluated
                // (their effects and exceptions do not happen). An
                // element's statements run only while the result is
                // undecided; its contribution is neutral otherwise.
                const exprt undecided =
                  func_name == "all" ? result : exprt{not_exprt{result}};
                const std::size_t element_start = pending_checks.size();
                // (the generator's own variable, one per element: its
                // type is the element's)
                const std::string vn =
                  iter_var + "$genexp" + std::to_string(genexp_unroll_ctr++);
                const irep_idt vid{qualify_name(vn)};
                {
                  symbolt vs{vid, val.type(), "python"};
                  vs.base_name = vn;
                  vs.is_lvalue = true;
                  vs.is_state_var = true;
                  vs.is_static_lifetime = current_function.empty();
                  symbol_table.add(vs);
                }
                symbol_exprt var_sym =
                  symbol_table.lookup_ref(vid).symbol_expr();
                pending_checks.push_back(code_frontend_assignt{var_sym, val});
                const auto shadowed = comprehension_var_redirect.find(iter_var);
                const std::optional<irep_idt> previous =
                  shadowed == comprehension_var_redirect.end()
                    ? std::optional<irep_idt>{}
                    : std::optional<irep_idt>{shadowed->second};
                comprehension_var_redirect[iter_var] = vid;
                exprt elt_expr = convert_expression(elt);

                // (the element's truth value, PLR 6.11)
                if(elt_expr.type() != bool_typet{})
                  elt_expr = python_truthiness(elt_expr);

                // PLR §6.2.4: apply 'if' filter clauses. The
                // generator only yields when all 'if' predicates
                // hold; for filtered-out elements all() vacuously
                // succeeds and any() doesn't contribute.
                exprt filter_pred = true_exprt{};
                if(gen_ifs.is_array())
                {
                  for(const auto &if_node : as_array(gen_ifs))
                  {
                    exprt fp = convert_expression(if_node);
                    if(fp.is_nil())
                      continue;
                    if(fp.type() != bool_typet{})
                      fp = python_truthiness(fp);
                    filter_pred = and_exprt{filter_pred, fp};
                  }
                }
                if(previous.has_value())
                  comprehension_var_redirect[iter_var] = *previous;
                else
                  comprehension_var_redirect.erase(iter_var);

                // Fresh per-element temporary, assigned while this
                // element's binding is live.
                irep_idt tmp_id{qualify_name(
                  "__genexp_elt_" + std::to_string(genexp_unroll_ctr++))};
                symbolt tmp_sym{tmp_id, bool_typet{}, "python"};
                tmp_sym.base_name = tmp_id;
                tmp_sym.is_lvalue = true;
                tmp_sym.is_state_var = true;
                tmp_sym.is_static_lifetime = current_function.empty();
                symbol_table.add(tmp_sym);
                symbol_exprt tmp_expr =
                  symbol_table.lookup_ref(tmp_id).symbol_expr();
                exprt contribution =
                  (func_name == "all")
                    ? exprt{or_exprt{not_exprt{filter_pred}, elt_expr}}
                    : exprt{and_exprt{filter_pred, elt_expr}};
                pending_checks.push_back(
                  code_frontend_assignt{tmp_expr, contribution});
                guard_pending_checks(element_start, undecided);
                // (the neutral value when the element is not evaluated)
                pending_checks.insert(
                  pending_checks.begin() + element_start,
                  code_frontend_assignt{
                    tmp_expr,
                    func_name == "all" ? exprt{true_exprt{}}
                                       : exprt{false_exprt{}}});

                if(func_name == "all")
                  result = and_exprt{result, tmp_expr};
                else
                  result = or_exprt{result, tmp_expr};
              }
              return result;
            }

            // Closed-form quantified lowering (comprehension-
            // closedform plan, Tier 2; --python-smt-containers):
            // all(p(x) for x in xs [if q(x)]) == forall j in
            // [0,len): q(data[j]) => p(data[j]); any == exists j:
            // q(data[j]) and p(data[j]). EXACT at any symbolic
            // length (the bounded scan below truncates at 16), and
            // PLR 5.6's empty-iterable values fall out vacuously
            // (all(()) is True, any(()) is False). Short-circuiting
            // is unobservable under the purity gate: the predicate
            // and filters must convert WITHOUT emitting statements
            // (no may-raise ops, no side-effecting or user calls) --
            // impure genexps keep the bounded lowering, whose
            // per-element checks stay range-guarded.
            if(!iterable.is_nil())
            {
              auto view = make_iteration_view(iterable);
              if(view.has_value())
              {
                std::string qname = qualify_name(iter_var);
                irep_idt iter_sym_id{qname};
                if(symbol_table.lookup(iter_sym_id) == nullptr)
                {
                  symbolt sym{iter_sym_id, view->element_type, "python"};
                  sym.base_name = iter_var;
                  sym.is_lvalue = true;
                  sym.is_state_var = true;
                  symbol_table.add(sym);
                }
                else
                {
                  symbol_table.get_writeable_ref(iter_sym_id).type =
                    view->element_type;
                }
                symbol_exprt var_sym =
                  symbol_table.lookup_ref(iter_sym_id).symbol_expr();
                const std::size_t pc_before = pending_checks.size();
                exprt pred = convert_expression(elt);
                exprt filter = true_exprt{};
                if(gen_ifs.is_array())
                  for(const auto &if_node : as_array(gen_ifs))
                  {
                    exprt fp = convert_expression(if_node);
                    if(fp.is_nil())
                      continue;
                    if(fp.type() != bool_typet{})
                      fp = safe_typecast(fp, bool_typet{});
                    filter = and_exprt{filter, fp};
                  }
                if(
                  pending_checks.size() == pc_before && !pred.is_nil() &&
                  quantifier_safe_term(pred) && quantifier_safe_term(filter))
                {
                  if(pred.type() != bool_typet{})
                    pred = safe_typecast(pred, bool_typet{});
                  symbol_exprt j = fresh_bound_index("__genexp_j_");
                  exprt elem = view->elem(j);
                  replace_expr(var_sym, elem, pred);
                  replace_expr(var_sym, elem, filter);
                  if(func_name == "all")
                    return forall_in_range(
                      j,
                      view->length,
                      implies_exprt{std::move(filter), std::move(pred)});
                  return exists_in_range(
                    j,
                    view->length,
                    and_exprt{std::move(filter), std::move(pred)});
                }
                // impure: discard the trial conversion's checks and
                // fall through to the bounded lowering, which will
                // re-convert with per-element guards.
                pending_checks.erase(
                  pending_checks.begin() + pc_before, pending_checks.end());
              }
            }

            // Variable iterable: iterate over list data array
            if(!iterable.is_nil() && is_python_list_type(iterable.type()))
            {
              const auto &list_st = to_struct_type(iterable.type());
              const auto &data_type =
                to_array_type(list_st.components()[1].type());
              member_exprt data{iterable, "data", data_type};
              member_exprt length{iterable, "length", signedbv_typet{64}};

              std::string qname = qualify_name(iter_var);
              irep_idt iter_sym_id{qname};
              if(symbol_table.lookup(iter_sym_id) == nullptr)
              {
                symbolt sym{iter_sym_id, data_type.element_type(), "python"};
                sym.base_name = iter_var;
                sym.is_lvalue = true;
                sym.is_state_var = true;
                symbol_table.add(sym);
              }

              // PLR 6.2.4, built-ins any/all: each element is evaluated
              // with the generator's own variable bound to it (assigned,
              // so what the element's conversion emits reads it), and the
              // first element that decides stops the iteration: the later
              // ones' statements are guarded, their contribution neutral
              exprt result = (func_name == "all") ? exprt{true_exprt{}}
                                                  : exprt{false_exprt{}};
              static unsigned genexp_scan_ctr = 0;
              const std::string vn =
                iter_var + "$genexp" + std::to_string(genexp_scan_ctr++);
              const irep_idt vid{qualify_name(vn)};
              {
                symbolt vs{vid, data_type.element_type(), "python"};
                vs.base_name = vn;
                vs.is_lvalue = true;
                vs.is_state_var = true;
                vs.is_static_lifetime = current_function.empty();
                symbol_table.add(vs);
              }
              const symbol_exprt local_var =
                symbol_table.lookup_ref(vid).symbol_expr();
              const auto shadowed = comprehension_var_redirect.find(iter_var);
              const std::optional<irep_idt> previous =
                shadowed == comprehension_var_redirect.end()
                  ? std::optional<irep_idt>{}
                  : std::optional<irep_idt>{shadowed->second};
              comprehension_var_redirect[iter_var] = vid;
              for(std::size_t i = 0;
                  i < std::min(
                        static_cast<std::size_t>(16),
                        static_cast<std::size_t>(PYTHON_MAX_LIST_LENGTH));
                  i++)
              {
                exprt idx = from_integer(i, signedbv_typet{64});
                exprt in_range = binary_relation_exprt{idx, ID_lt, length};
                const exprt undecided =
                  func_name == "all" ? result : exprt{not_exprt{result}};
                const std::size_t element_start = pending_checks.size();
                pending_checks.push_back(
                  code_frontend_assignt{local_var, index_exprt{data, idx}});
                exprt elt_expr = convert_expression(elt);
                if(elt_expr.type() != bool_typet{})
                  elt_expr = python_truthiness(elt_expr);
                exprt filter_pred = true_exprt{};
                if(gen_ifs.is_array())
                  for(const auto &if_node : as_array(gen_ifs))
                  {
                    exprt fp = convert_expression(if_node);
                    if(fp.is_nil())
                      continue;
                    if(fp.type() != bool_typet{})
                      fp = python_truthiness(fp);
                    filter_pred = and_exprt{filter_pred, fp};
                  }
                const std::string tn =
                  "__genexp_elt_s" + std::to_string(genexp_scan_ctr++);
                const irep_idt tid{qualify_name(tn)};
                symbolt ts{tid, bool_typet{}, "python"};
                ts.base_name = tn;
                ts.is_lvalue = true;
                ts.is_state_var = true;
                ts.is_static_lifetime = current_function.empty();
                symbol_table.add(ts);
                const symbol_exprt tmp =
                  symbol_table.lookup_ref(tid).symbol_expr();
                pending_checks.push_back(code_frontend_assignt{
                  tmp,
                  func_name == "all"
                    ? exprt{or_exprt{not_exprt{filter_pred}, elt_expr}}
                    : exprt{and_exprt{filter_pred, elt_expr}}});
                guard_pending_checks(
                  element_start, and_exprt{in_range, undecided});
                pending_checks.insert(
                  pending_checks.begin() + element_start,
                  code_frontend_assignt{
                    tmp,
                    func_name == "all" ? exprt{true_exprt{}}
                                       : exprt{false_exprt{}}});
                if(func_name == "all")
                  result = and_exprt{result, tmp};
                else
                  result = or_exprt{result, tmp};
              }
              if(previous.has_value())
                comprehension_var_redirect[iter_var] = *previous;
              else
                comprehension_var_redirect.erase(iter_var);
              return result;
            }

            // Variable iterable: iterate over string bytes
            // (P2.B). Unrolls up to MAX_UNROLL=16 iterations,
            // each binding the loop variable to a single-char
            // python_string struct backed by a fresh local
            // 1-byte array containing *(s.data + i).
            //
            // This produces struct literals where the byte-OR
            // fast-paths in compare ('c in const_string',
            // 'c == const_char') already fire — no
            // cprover_string_contains_func calls per iteration,
            // avoiding the SAT-loop crash that the previous
            // attempt hit on github_3036_6.
            if(!iterable.is_nil() && is_python_string_type(iterable.type()))
            {
              // Constant-string fast-path: when the iterable's
              // content is statically known (constant struct
              // literal or string_constants-tracked symbol),
              // unroll the genexp at the AST level with
              // string_constants[iter_sym_id] = "<char>" per
              // iteration. This lets the elt expression (e.g.
              // c.lower(), c.isalpha()) fold per character
              // instead of routing through the refined-string
              // solver — required for github_3036-style
              // `'a' <= c.lower() <= 'z'`.
              {
                std::optional<std::string> sv = extract_string_value(iterable);
                if(!sv.has_value() && iterable.id() == ID_symbol)
                {
                  auto sit = string_constants.find(
                    to_symbol_expr(iterable).get_identifier());
                  if(sit != string_constants.end())
                    sv = sit->second;
                }
                if(sv.has_value())
                {
                  std::string qname = qualify_name(iter_var);
                  irep_idt iter_sym_id_const{qname};
                  if(symbol_table.lookup(iter_sym_id_const) == nullptr)
                  {
                    symbolt sym{
                      iter_sym_id_const, python_string_type(), "python"};
                    sym.base_name = iter_var;
                    sym.is_lvalue = true;
                    sym.is_state_var = true;
                    symbol_table.add(sym);
                  }
                  else if(
                    symbol_table.lookup_ref(iter_sym_id_const).type !=
                    python_string_type())
                  {
                    symbol_table.get_writeable_ref(iter_sym_id_const).type =
                      python_string_type();
                  }
                  exprt result = (func_name == "all") ? exprt{true_exprt{}}
                                                      : exprt{false_exprt{}};
                  for(char ch : sv.value())
                  {
                    std::string ch_str(1, ch);
                    string_constants[iter_sym_id_const] = ch_str;
                    exprt elt_expr = convert_expression(elt);
                    if(elt_expr.type() != bool_typet{})
                      elt_expr = safe_typecast(elt_expr, bool_typet{});
                    exprt filter_pred = true_exprt{};
                    if(gen_ifs.is_array())
                    {
                      for(const auto &if_node : as_array(gen_ifs))
                      {
                        exprt fp = convert_expression(if_node);
                        if(fp.type() != bool_typet{})
                          fp = safe_typecast(fp, bool_typet{});
                        filter_pred = and_exprt{filter_pred, fp};
                      }
                    }
                    if(func_name == "all")
                      result = and_exprt{
                        result, or_exprt{not_exprt{filter_pred}, elt_expr}};
                    else
                      result =
                        or_exprt{result, and_exprt{filter_pred, elt_expr}};
                  }
                  string_constants.erase(iter_sym_id_const);
                  return result;
                }
              }

              member_exprt str_length{iterable, "length", signedbv_typet{64}};
              member_exprt data_ptr{
                iterable, "data", pointer_typet(unsignedbv_typet{8}, 64)};

              std::string qname = qualify_name(iter_var);
              irep_idt iter_sym_id{qname};
              if(symbol_table.lookup(iter_sym_id) == nullptr)
              {
                symbolt sym{iter_sym_id, python_string_type(), "python"};
                sym.base_name = iter_var;
                sym.is_lvalue = true;
                sym.is_state_var = true;
                symbol_table.add(sym);
              }
              else if(
                symbol_table.lookup_ref(iter_sym_id).type !=
                python_string_type())
              {
                symbol_table.get_writeable_ref(iter_sym_id).type =
                  python_string_type();
              }

              constexpr std::size_t MAX_STR_GENEXP_UNROLL = 16;
              exprt result = (func_name == "all") ? exprt{true_exprt{}}
                                                  : exprt{false_exprt{}};
              for(std::size_t i = 0; i < MAX_STR_GENEXP_UNROLL; i++)
              {
                exprt idx = from_integer(i, signedbv_typet{64});
                exprt in_range = binary_relation_exprt{idx, ID_lt, str_length};

                // Build the per-iteration char struct
                // {1, address_of(arr[0])} where arr[0] = byte_i.
                // The byte-OR fast-paths in compare detect this
                // shape and bypass the refined-string solver.
                dereference_exprt byte_i{plus_exprt{data_ptr, idx}};
                exprt::operandst chars;
                chars.push_back(byte_i);
                array_typet at{
                  unsignedbv_typet{8}, from_integer(1, signedbv_typet{64})};
                array_exprt arr{std::move(chars), at};
                exprt ptr = address_of_exprt{index_exprt{
                  arr,
                  from_integer(0, signedbv_typet{64}),
                  unsignedbv_typet{8}}};
                exprt len_one = from_integer(1, signedbv_typet{64});
                exprt char_struct =
                  struct_exprt{{len_one, ptr}, python_string_type()};

                std::size_t pc_before = pending_checks.size();
                exprt elt_expr = convert_expression(elt);
                std::function<void(exprt &)> subst = [&](exprt &e)
                {
                  if(
                    e.id() == ID_symbol &&
                    to_symbol_expr(e).get_identifier() == iter_sym_id)
                    e = char_struct;
                  else
                    for(auto &op : e.operands())
                      subst(op);
                };
                subst(elt_expr);
                // Guard pending checks emitted while converting
                // elt by `i < length`.
                for(std::size_t pi = pc_before; pi < pending_checks.size();
                    pi++)
                {
                  codet &pc = pending_checks[pi];
                  std::function<void(exprt &)> esubst = [&](exprt &e)
                  {
                    if(
                      e.id() == ID_symbol &&
                      to_symbol_expr(e).get_identifier() == iter_sym_id)
                      e = char_struct;
                    else
                      for(auto &op : e.operands())
                        esubst(op);
                  };
                  for(auto &op : pc.operands())
                    esubst(op);
                  pc = code_ifthenelset{in_range, std::move(pc)};
                }

                if(elt_expr.type() != bool_typet{})
                  elt_expr = safe_typecast(elt_expr, bool_typet{});

                // Apply optional 'if' filter clauses.
                exprt filter_pred = true_exprt{};
                if(gen_ifs.is_array())
                {
                  for(const auto &if_node : as_array(gen_ifs))
                  {
                    exprt fp = convert_expression(if_node);
                    std::function<void(exprt &)> fsubst = [&](exprt &e)
                    {
                      if(
                        e.id() == ID_symbol &&
                        to_symbol_expr(e).get_identifier() == iter_sym_id)
                        e = char_struct;
                      else
                        for(auto &op : e.operands())
                          fsubst(op);
                    };
                    fsubst(fp);
                    if(fp.type() != bool_typet{})
                      fp = safe_typecast(fp, bool_typet{});
                    filter_pred = and_exprt{filter_pred, fp};
                  }
                }
                exprt eff_in_range = and_exprt{in_range, filter_pred};

                if(func_name == "all")
                  result = and_exprt{
                    result, or_exprt{not_exprt{eff_in_range}, elt_expr}};
                else
                  result = or_exprt{result, and_exprt{eff_in_range, elt_expr}};
              }
              return result;
            }
          }
        }
      }
      // Non-generator argument: all([x, y]) / any([x, y])
      exprt arg_expr = convert_expression(arg);
      if(!arg_expr.is_nil() && is_python_list_type(arg_expr.type()))
      {
        // Iterate over list elements
        const auto &list_st = to_struct_type(arg_expr.type());
        const auto &data_type = to_array_type(list_st.components()[1].type());
        member_exprt data{arg_expr, "data", data_type};
        member_exprt length{arg_expr, "length", signedbv_typet{64}};

        exprt result =
          (func_name == "all") ? exprt{true_exprt{}} : exprt{false_exprt{}};
        for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
        {
          exprt idx = from_integer(i, signedbv_typet{64});
          exprt in_range = binary_relation_exprt{idx, ID_lt, length};
          exprt elem = index_exprt{data, idx};
          // PLR §4.4: use python_truthiness so None / 0 / 0.0 /
          // empty containers / 0+0j are all correctly recognised
          // as falsy. safe_typecast(..., bool) routes through
          // unwrap_value which doesn't recognise the None
          // sentinel for INT-tagged python_value entries.
          exprt truthy = python_truthiness(elem);

          if(func_name == "all")
            result = and_exprt{result, or_exprt{not_exprt{in_range}, truthy}};
          else
            result = or_exprt{result, and_exprt{in_range, truthy}};
        }
        return result;
      }
      if(!arg_expr.is_nil())
        return side_effect_expr_nondett{bool_typet{}, get_location(expr)};
    }
    return side_effect_expr_nondett{bool_typet{}, get_location(expr)};
  }
  // PLib builtins: type(obj) — return the type of an object
  // We model this as a static type tag for comparison with type names.
  else if(func_name == "hasattr" || func_name == "callable")
  {
    // Library "Built-in Functions": hasattr(obj, name) is whether
    // getattr(obj, name) raises AttributeError; callable(obj) whether obj
    // has __call__ (attribute_presence: the interpreter's attributes of the
    // built-in types, a class's body, MRO and constructed fields, an
    // unknown answer a nondet bool).
    const bool is_callable = func_name == "callable";
    if(
      args.is_array() &&
      as_array(args).size() == (is_callable ? std::size_t{1} : std::size_t{2}))
    {
      auto it = as_array(args).begin();
      std::string attr = "__call__";
      if(!is_callable)
      {
        auto nit = it;
        ++nit;
        if(
          is_node_type(*nit, "Constant") &&
          json_member(*nit, "value").is_string())
          attr = json_string(json_member(*nit, "value"));
        else
          attr.clear();
      }
      // a class or function name (not bound to a value) is callable
      if(is_callable && is_node_type(*it, "Name"))
      {
        const std::string n = json_string(json_member(*it, "id"));
        const symbolt *s = symbol_table.lookup("python::" + n);
        if(
          (class_types.count(n) > 0 && s != nullptr &&
           s->type == class_types.at(n)) ||
          (s != nullptr && s->type.id() == ID_code))
          return true_exprt{};
      }
      exprt obj = convert_expression(*it);
      if(!attr.empty() && !obj.is_nil())
      {
        obj = evaluate_once(obj);
        return presence_value(attribute_presence(obj, attr));
      }
      // a name the model does not know: evaluated, some bool
      if(!is_callable)
      {
        auto nit = it;
        ++nit;
        (void)convert_expression(*nit);
      }
    }
    return side_effect_expr_nondett{bool_typet{}, get_location(expr)};
  }
  // Library "Built-in Functions": setattr(obj, name, value) is the
  // statement `obj.name = value`, delattr(obj, name) the statement `del
  // obj.name`, for a constant name; both return None. With another name
  // the attributes of a class instance become unknown (each field any
  // value); of another object, not encoded.
  else if(
    (func_name == "setattr" && args.is_array() && as_array(args).size() == 3) ||
    (func_name == "delattr" && args.is_array() && as_array(args).size() == 2))
  {
    auto it = as_array(args).begin();
    const jsont &obj_node = *it;
    const jsont &name_node = *++it;
    const bool is_set = func_name == "setattr";
    if(
      is_node_type(name_node, "Constant") &&
      json_member(name_node, "value").is_string())
    {
      json_objectt target;
      for(const char *k :
          {"lineno", "col_offset", "end_lineno", "end_col_offset"})
      {
        const jsont &v = json_member(expr, k);
        if(!v.is_null())
          target[k] = v;
      }
      json_objectt stmt = target;
      target["_type"] = json_stringt{"Attribute"};
      target["value"] = obj_node;
      target["attr"] =
        json_stringt{json_string(json_member(name_node, "value"))};
      json_objectt ctx;
      ctx["_type"] = json_stringt{is_set ? "Store" : "Del"};
      target["ctx"] = ctx;
      json_arrayt targets;
      targets.push_back(target);
      stmt["_type"] = json_stringt{is_set ? "Assign" : "Delete"};
      stmt["targets"] = targets;
      if(is_set)
        stmt["value"] = *++it;
      codet c = convert_statement(stmt);
      pending_checks.push_back(std::move(c));
      return python_none_value();
    }
    exprt obj = convert_expression(obj_node);
    (void)convert_expression(name_node);
    if(is_set)
      (void)convert_expression(*++it);
    typet t = obj.is_nil() ? typet{} : obj.type();
    exprt inst = obj;
    if(t.id() == ID_pointer)
    {
      t = to_pointer_type(t).base_type();
      inst = dereference_exprt{obj};
    }
    if(
      t.id() == ID_struct &&
      id2string(to_struct_type(t).get_tag()).rfind("python_class_", 0) == 0)
    {
      for(const auto &c : to_struct_type(t).components())
        if(c.get_name() != "__class_tag")
          pending_checks.push_back(code_frontend_assignt{
            member_exprt{inst, c.get_name(), c.type()},
            side_effect_expr_nondett{c.type(), get_location(expr)}});
      emit_may_raise("AttributeError");
      return python_none_value();
    }
    source_locationt nloc = get_location(expr);
    nloc.set_property_class("python-not-encoded");
    nloc.set_comment(
      func_name +
      " with a name the converter does not know, on an object "
      "that is not a class instance");
    code_assertt na{false_exprt{}};
    na.add_source_location() = nloc;
    pending_checks.push_back(std::move(na));
    return python_none_value();
  }
  // Library "Built-in Functions": getattr(obj, name[, default]) is the
  // attribute read obj.name, for a constant name; with a default, the
  // default when obj has no attribute name.
  else if(
    func_name == "getattr" && args.is_array() &&
    (as_array(args).size() == 2 || as_array(args).size() == 3))
  {
    auto it = as_array(args).begin();
    const jsont &obj_node = *it;
    const jsont &name_node = *++it;
    const bool has_default = as_array(args).size() == 3;
    const bool constant_name = is_node_type(name_node, "Constant") &&
                               json_member(name_node, "value").is_string();
    // the object is read twice below (its presence, the read): a name or a
    // chain without calls
    const bool reread = is_node_type(obj_node, "Name") ||
                        ((is_node_type(obj_node, "Attribute") ||
                          is_node_type(obj_node, "Subscript")) &&
                         !json_has_call(obj_node));
    if(constant_name)
    {
      jsont read = obj_node;
      // an object read once (PLR 6.3.4): bound to a temporary the read
      // names
      exprt bound_obj = nil_exprt{};
      if(has_default && !reread)
      {
        bound_obj = convert_expression(obj_node);
        if(!bound_obj.is_nil())
        {
          static unsigned ctr = 0;
          const std::string nm = "__getattr_obj_" + std::to_string(ctr++);
          const irep_idt id{qualify_name(nm)};
          symbolt ts{id, bound_obj.type(), "python"};
          ts.base_name = nm;
          ts.is_lvalue = true;
          ts.is_state_var = true;
          ts.is_static_lifetime = current_function.empty();
          symbol_table.add(ts);
          const symbol_exprt t = symbol_table.lookup_ref(id).symbol_expr();
          pending_checks.push_back(code_frontend_assignt{t, bound_obj});
          bound_obj = t;
          json_objectt name;
          name["_type"] = json_stringt{"Name"};
          name["id"] = json_stringt{nm};
          json_objectt lctx;
          lctx["_type"] = json_stringt{"Load"};
          name["ctx"] = lctx;
          read = name;
        }
      }
      json_objectt &r = to_json_object(read);
      json_objectt node;
      for(const char *k :
          {"lineno", "col_offset", "end_lineno", "end_col_offset"})
      {
        const jsont &v = json_member(expr, k);
        if(!v.is_null())
          node[k] = v;
      }
      node["_type"] = json_stringt{"Attribute"};
      node["value"] = r;
      node["attr"] = json_stringt{json_string(json_member(name_node, "value"))};
      json_objectt ctx;
      ctx["_type"] = json_stringt{"Load"};
      node["ctx"] = ctx;
      if(!has_default)
        return convert_expression(node);
      exprt obj =
        bound_obj.is_not_nil() ? bound_obj : convert_expression(obj_node);
      if(!obj.is_nil())
      {
        const exprt present = presence_value(attribute_presence(
          obj, json_string(json_member(name_node, "value"))));
        const exprt dflt = convert_expression(*++it);
        // the read and its checks only where the attribute is present
        std::vector<codet> saved;
        saved.swap(pending_checks);
        exprt value = convert_expression(node);
        std::vector<codet> read_checks;
        read_checks.swap(pending_checks);
        pending_checks.swap(saved);
        code_blockt guarded;
        for(auto &c : read_checks)
          guarded.add(std::move(c));
        if(!guarded.statements().empty())
          pending_checks.push_back(
            code_ifthenelset{present, std::move(guarded)});
        if(!value.is_nil() && !dflt.is_nil())
        {
          exprt a = value, b = dflt;
          if(a.type() != b.type())
          {
            a = is_python_value_type(a.type()) ? a : wrap_value(a);
            b = is_python_value_type(b.type()) ? b : wrap_value(b);
          }
          if(a.type() == b.type())
            return if_exprt{present, a, b};
        }
      }
    }
    // a name the model does not know
    for(const auto &a : as_array(args))
      (void)convert_expression(a);
    if(!has_default)
      emit_may_raise("AttributeError");
    return side_effect_expr_nondett{python_value_type(), get_location(expr)};
  }
  else if(
    func_name == "TypeVar" || func_name == "NewType" ||
    func_name == "overload" || func_name == "dataclass" || func_name == "field")
  {
    // typing/dataclass decorators and constructors — return nondet
    return side_effect_expr_nondett{python_int_type(), get_location(expr)};
  }
  else if(func_name == "type")
  {
    if(args.is_array() && !as_array(args).empty())
    {
      exprt arg = convert_expression(*as_array(args).begin());
      // PLR 3.1: the object's type, its exact class at run time (a class
      // id; an unknown kind is some id, not one that equals nothing)
      if(!arg.is_nil())
        return runtime_class_id(arg);
    }
    return side_effect_expr_nondett{python_int_type(), get_location(expr)};
  }
  // PLR §6.10.2: isinstance(obj, classinfo)
  // "Return True if the object argument is an instance of the classinfo
  // argument, or of a (direct, indirect, or virtual) subclass thereof."
  else if(func_name == "isinstance")
  {
    if(args.is_array() && as_array(args).size() == 2)
    {
      // PLR 8.4, 7.8: a caught exception or its __cause__.
      auto a = as_array(args).begin();
      const jsont &x = *a;
      exprt r = caught_exception_isinstance(x, *++a);
      if(r.is_not_nil())
        return r;
    }
    if(args.is_array() && as_array(args).size() >= 2)
    {
      auto it = as_array(args).begin();
      // PLR §6.10.2: if the first argument is the literal
      // 'None', isinstance(None, X) is False for every X
      // except type(None) / NoneType. We special-case the
      // common 'isinstance(None, builtin_type)' shape here so
      // None doesn't match int/str/list etc. (None is encoded
      // as a python_int sentinel, which the standard signedbv
      // dispatch below would otherwise accept as int).
      if(is_node_type(*it, "Constant") && json_member(*it, "value").is_null())
      {
        auto cls_it = it;
        ++cls_it;
        if(is_node_type(*cls_it, "Name"))
        {
          std::string nm = json_string(json_member(*cls_it, "id"));
          static const std::set<std::string> non_none_builtins = {
            "int",
            "float",
            "bool",
            "str",
            "list",
            "tuple",
            "dict",
            "set",
            "frozenset",
            "bytes",
            "bytearray",
            "complex"};
          if(non_none_builtins.count(nm) > 0)
            return false_exprt{};
        }
      }
      exprt obj = convert_expression(*it);
      // reference-semantics: an instance held BY REFERENCE (a concrete-class
      // param / field, or an alias) is a pointer-to-struct. Dereference it so
      // the __class_tag dispatch below sees the instance struct. (Fixes the
      // pre-existing isinstance-on-by-ref-param gap too.)
      if(
        obj.type().id() == ID_pointer &&
        to_pointer_type(obj.type()).base_type().id() == ID_struct)
        obj = dereference_exprt{obj};
      ++it;
      return isinstance_of(
        obj, *it, *as_array(args).begin(), get_location(expr));
    }
    return false_exprt{};
  }
  // PLR §6 / §3.3.8: pow(a, b) == a ** b; pow(a, b, m) == (a ** b) % m. Route
  // through the operator lowering (synthesise a BinOp) so the **/% precision is
  // reused instead of returning nondet. 2 or 3 positional args.
  else if(
    func_name == "pow" && args.is_array() &&
    (as_array(args).size() == 2 || as_array(args).size() == 3))
  {
    auto mk_binop =
      [&](const jsont &l, const jsont &r, const char *opname) -> jsont
    {
      jsont node = expr; // inherit source-location fields
      json_objectt &o = to_json_object(node);
      o["_type"] = json_stringt("BinOp");
      o["left"] = l;
      o["right"] = r;
      json_objectt op;
      op["_type"] = json_stringt(opname);
      o["op"] = op;
      return node;
    };
    auto it = as_array(args).begin();
    const jsont &a = *it;
    ++it;
    const jsont &b = *it;
    jsont powexpr = mk_binop(a, b, "Pow");
    if(as_array(args).size() == 3)
    {
      ++it;
      powexpr = mk_binop(powexpr, *it, "Mod");
    }
    return convert_expression(powexpr);
  }
  // abs()
  else if(func_name == "abs")
  {
    if(args.is_array() && !as_array(args).empty())
    {
      exprt arg = convert_expression(*as_array(args).begin());
      if(!arg.is_nil())
      {
        // Evaluate-once: abs() duplicates its operand across the tag/sign
        // dispatch branches; a side-effecting call operand must run once.
        arg = materialize_call_operand(arg);
        // abs() of a str, a container or None: TypeError ("bad operand
        // type for abs()")
        if(
          is_python_string_type(arg.type()) ||
          is_python_list_type(arg.type()) || is_python_tuple_type(arg.type()) ||
          is_python_dict_type(arg.type()) || is_python_set_type(arg.type()) ||
          is_python_none(arg, symbol_table))
        {
          emit_conditional_exception(true_exprt{}, "TypeError");
          return side_effect_expr_nondett{
            python_int_type(), get_location(expr)};
        }
        if(is_python_value_type(arg.type()))
        {
          using T = python_type_tagt;
          exprt::operandst bad;
          for(T tag :
              {T::NONE,
               T::STR,
               T::LIST,
               T::TUPLE,
               T::DICT,
               T::SET,
               T::CLOSURE,
               T::MODULE,
               T::NOT_IMPLEMENTED})
            bad.push_back(python_value_is(arg, tag));
          emit_conditional_exception(disjunction(bad), "TypeError");
        }
        // PLib builtins: abs(complex) = sqrt(real² + imag²)
        if(
          arg.type().id() == ID_struct &&
          to_struct_type(arg.type()).get_tag() == "python_complex")
        {
          // For struct_exprt (literal complex), compute at conversion time
          if(arg.id() == ID_struct && arg.operands().size() == 2)
          {
            const exprt &re = arg.operands()[0];
            const exprt &im = arg.operands()[1];
            if(re.is_constant() && im.is_constant())
            {
              ieee_floatt rv{
                ieee_float_spect::double_precision(),
                ieee_floatt::rounding_modet::ROUND_TO_EVEN};
              rv.from_expr(to_constant_expr(re));
              ieee_floatt iv{
                ieee_float_spect::double_precision(),
                ieee_floatt::rounding_modet::ROUND_TO_EVEN};
              iv.from_expr(to_constant_expr(im));
              // Round-trip via strtod (exception-free). std::stod
              // throws for out-of-range denormals and would unwind
              // out of the frontend.
              const std::string rs = rv.to_ansi_c_string();
              const std::string is = iv.to_ansi_c_string();
              errno = 0;
              char *re_endp = nullptr;
              const double rd = std::strtod(rs.c_str(), &re_endp);
              char *im_endp = nullptr;
              const double id = std::strtod(is.c_str(), &im_endp);
              if(
                re_endp == rs.c_str() + rs.size() &&
                im_endp == is.c_str() + is.size())
                return double_to_floatbv(std::sqrt(rd * rd + id * id));
              // Round-trip failed; fall through to the nondet path.
            }
          }
          // Variable complex: sqrt(real² + imag²)
          {
            member_exprt re{arg, "real", double_type()};
            member_exprt im{arg, "imag", double_type()};
            exprt sum = plus_exprt{mult_exprt{re, re}, mult_exprt{im, im}};
            // Return nondet >= 0 (sound overapproximation of sqrt)
            static unsigned abs_ctr = 0;
            std::string tn = "__abs_" + std::to_string(abs_ctr++);
            std::string tq = qualify_name(tn);
            irep_idt ti{tq};
            if(symbol_table.lookup(ti) == nullptr)
            {
              symbolt ts{ti, double_type(), "python"};
              ts.base_name = tn;
              ts.is_lvalue = true;
              ts.is_state_var = true;
              symbol_table.add(ts);
            }
            symbol_exprt tmp = symbol_table.lookup_ref(ti).symbol_expr();
            pending_checks.push_back(code_frontend_assignt{
              tmp,
              side_effect_expr_nondett{double_type(), source_locationt{}}});
            pending_checks.push_back(code_assumet{
              binary_relation_exprt{tmp, ID_ge, safe_zero(double_type())}});
            // Constrain the sqrt precisely at the IEEE boundaries.
            // A bare `tmp*tmp == sum` is non-injective there because
            // squaring underflows to 0 and overflows to inf — so it
            // fails to pin abs(0+0j)==0 and isinf(abs(inf+...j)).
            // Keep `tmp*tmp == sum` for finite strictly-positive
            // sums; pin the zero / inf / nan cases explicitly.
            exprt fzero = safe_zero(double_type());
            pending_checks.push_back(code_assumet{or_exprt{
              not_exprt{and_exprt{
                isfinite_exprt{sum}, binary_relation_exprt{sum, ID_gt, fzero}}},
              ieee_float_equal_exprt{mult_exprt{tmp, tmp}, sum}}});
            pending_checks.push_back(code_assumet{or_exprt{
              not_exprt{ieee_float_equal_exprt{sum, fzero}},
              ieee_float_equal_exprt{tmp, fzero}}});
            pending_checks.push_back(code_assumet{
              or_exprt{not_exprt{isinf_exprt{sum}}, isinf_exprt{tmp}}});
            pending_checks.push_back(code_assumet{
              or_exprt{not_exprt{isnan_exprt{sum}}, isnan_exprt{tmp}}});
            // A magnitude is non-negative: |z| has a clear sign bit, so
            // abs(complex(-0.0,-0.0)) is +0.0, not -0.0 (the `tmp >= 0`
            // / `tmp == 0` constraints above both admit -0.0 under IEEE).
            pending_checks.push_back(
              code_assumet{not_exprt{ieee_signbit(tmp)}});
            return std::move(tmp);
          }
        }
        // abs(x) = x >= 0 ? x : -x
        if(arg.type().id() == ID_signedbv)
        {
          return if_exprt{
            binary_relation_exprt{arg, ID_ge, safe_zero(arg.type())},
            arg,
            unary_minus_exprt{arg}};
        }
        // abs(float): IEEE magnitude (sign bit cleared), so abs(-0.0)
        // is +0.0 — a `>= 0 ? x : -x` test would wrongly keep -0.0.
        if(arg.type().id() == ID_floatbv)
          return ieee_fabs(arg);
        // PLR §6.10.2: abs() on a tagged-union value dispatches
        // on the runtime tag — return abs(int_val) when tag==INT,
        // abs(float_val) when tag==FLOAT, abs(complex) shape
        // when tag==COMPLEX, nondet otherwise. Wraps the result
        // back into python_value so 'r = abs(diff); r ==
        // expected' works downstream.
        if(is_python_value_type(arg.type()))
        {
          exprt iv = python_value_int(arg);
          exprt fv = python_value_float(arg);
          exprt abs_int = if_exprt{
            binary_relation_exprt{iv, ID_ge, safe_zero(iv.type())},
            iv,
            unary_minus_exprt{iv}};
          exprt abs_float = if_exprt{
            binary_relation_exprt{fv, ID_ge, safe_zero(fv.type())},
            fv,
            unary_minus_exprt{fv}};
          exprt int_wrapped = make_python_value(
            python_type_tagt::INT, box_int_for_storage(abs_int));
          exprt float_wrapped =
            make_python_value(python_type_tagt::FLOAT, abs_float);
          return if_exprt{
            python_value_is(arg, python_type_tagt::FLOAT),
            float_wrapped,
            int_wrapped};
        }
        // TypeError for non-numeric types
        if(
          is_python_string_type(arg.type()) ||
          is_python_list_type(arg.type()) || is_python_dict_type(arg.type()))
        {
          emit_conditional_exception(true_exprt{}, "TypeError");
        }
        return side_effect_expr_nondett{arg.type(), get_location(expr)};
      }
    }
    return side_effect_expr_nondett{python_int_type(), get_location(expr)};
  }
  // min(), max()
  else if(func_name == "min" || func_name == "max")
  {
    // Fold-soundness rule: key= is handled EXPLICITLY by the keyed
    // constant fold just below (recognised shapes fold; anything else
    // degrades to nondet -- never silently ignored: max(xs, key=abs)
    // used to fold to the plain max, a false proof). Other keywords
    // (default=) fall to the nondet fallback here.
    if(
      args.is_array() && !as_array(args).empty() &&
      fold_covers_call_shape(expr, SIZE_MAX, {"key"}))
    {
      // key= handling: a CONVERSION-TIME keyed fold over a constant
      // literal sequence, for the recognisable key shapes (abs, len,
      // lambda p: p[N]). Anything else with key= present degrades to
      // NONDET below -- silently ignoring the key was a false-proof
      // class (max([1,-5,3], key=abs) folded to 3; CPython: -5).
      {
        const jsont &mm_kw = json_member(expr, "keywords");
        bool key_present = false;
        std::string key_builtin;  // "abs" / "len"
        long long key_index = -1; // lambda p: p[N]
        if(mm_kw.is_array())
        {
          for(const auto &k : as_array(mm_kw))
          {
            if(json_string(json_member(k, "arg")) != "key")
              continue;
            key_present = true;
            const jsont &kv = json_member(k, "value");
            if(is_node_type(kv, "Name"))
              key_builtin = json_string(json_member(kv, "id"));
            else if(is_node_type(kv, "Lambda"))
            {
              const jsont &body = json_member(kv, "body");
              if(is_node_type(body, "Subscript"))
              {
                const jsont &sl = json_member(body, "slice");
                if(is_node_type(sl, "Constant"))
                {
                  const jsont &v = json_member(sl, "value");
                  if(v.is_number())
                  {
                    try
                    {
                      key_index = std::stoll(v.value);
                    }
                    catch(...)
                    {
                    }
                  }
                }
              }
            }
          }
        }
        if(key_present)
        {
          exprt arg = convert_expression(*as_array(args).begin());
          // a key of any form, of one iterable: called on each element,
          // the first element of the extreme key (extreme_by_key)
          if(as_array(args).size() == 1 && is_python_list_type(arg.type()))
            for(const auto &k : as_array(mm_kw))
              if(json_string(json_member(k, "arg")) == "key")
                if(
                  auto r = extreme_by_key(
                    arg, json_member(k, "value"), func_name == "max", expr))
                  return *r;
          // Resolve a Name-bound literal.
          if(arg.id() == ID_symbol)
          {
            auto lit = list_literals.find(to_symbol_expr(arg).get_identifier());
            if(lit != list_literals.end())
              arg = lit->second;
            else
            {
              auto tl =
                tuple_literals.find(to_symbol_expr(arg).get_identifier());
              if(tl != tuple_literals.end())
                arg = tl->second;
            }
          }
          // Structural p[N] access on a LITERAL element: a {len, data}
          // list struct reads data[N]; any other struct (tuple structs
          // are anonymous inline structs -- no python_tuple tag survives
          // element storage) reads operand N directly.
          auto keyed_subterm =
            [&](const exprt &e, long long n) -> std::optional<exprt>
          {
            if(e.id() != ID_struct)
              return std::nullopt;
            if(is_python_list_type(e.type()) && e.operands().size() >= 2)
            {
              auto el = list_literal_element(
                e.operands()[1], static_cast<std::size_t>(n));
              if(el.has_value())
                return *el;
              return std::nullopt;
            }
            if(n < (long long)e.operands().size())
              return e.operands()[n];
            return std::nullopt;
          };
          // The keyed comparand of element e, as a double (numeric keys)
          // or a string (string keys); nullopt = not foldable.
          auto keyed_num = [&](const exprt &e) -> std::optional<double>
          {
            if(key_builtin == "abs")
            {
              auto v = try_eval_double(e);
              if(v.has_value())
                return std::fabs(*v);
              return std::nullopt;
            }
            if(key_builtin == "len")
            {
              auto sv = extract_string_value(e);
              if(sv.has_value())
                return static_cast<double>(sv->size());
              if(
                (is_python_list_type(e.type()) ||
                 is_python_tuple_type(e.type())) &&
                e.id() == ID_struct && !e.operands().empty() &&
                e.operands()[0].is_constant())
              {
                auto lv = try_eval_double(e.operands()[0]);
                if(lv.has_value())
                  return lv;
              }
              return std::nullopt;
            }
            if(key_index >= 0)
            {
              auto sub = keyed_subterm(e, key_index);
              if(sub.has_value())
                return try_eval_double(*sub);
              return std::nullopt;
            }
            return std::nullopt;
          };
          auto keyed_str = [&](const exprt &e) -> std::optional<std::string>
          {
            if(key_index < 0)
              return std::nullopt;
            auto sub = keyed_subterm(e, key_index);
            if(sub.has_value())
              return extract_string_value(*sub);
            return std::nullopt;
          };
          // Collect the elements of a LITERAL sequence.
          std::vector<exprt> elems;
          bool have_elems = false;
          if(
            is_python_list_type(arg.type()) && arg.id() == ID_struct &&
            arg.operands().size() >= 2 && arg.operands()[0].is_constant())
          {
            mp_integer n;
            if(!to_integer(to_constant_expr(arg.operands()[0]), n) && n > 0)
            {
              for(mp_integer i = 0; i < n; ++i)
              {
                auto el = list_literal_element(arg.operands()[1], i.to_ulong());
                if(!el.has_value())
                  break;
                elems.push_back(std::move(*el));
              }
              have_elems = !elems.empty();
            }
          }
          else if(is_python_tuple_type(arg.type()) && arg.id() == ID_struct)
          {
            for(const auto &op : arg.operands())
              elems.push_back(op);
            have_elems = !elems.empty();
          }
          if(have_elems)
          {
            // Try numeric keys first, then string keys; PLR §5.2.3:
            // ties keep the FIRST extremal element.
            std::optional<std::size_t> best;
            bool ok = true;
            {
              std::vector<double> kd;
              for(const auto &e : elems)
              {
                auto v = keyed_num(e);
                if(!v.has_value())
                {
                  ok = false;
                  break;
                }
                kd.push_back(*v);
              }
              if(ok)
              {
                std::size_t bi = 0;
                for(std::size_t i = 1; i < kd.size(); i++)
                {
                  const bool better =
                    func_name == "min" ? kd[i] < kd[bi] : kd[i] > kd[bi];
                  if(better)
                    bi = i;
                }
                best = bi;
              }
            }
            if(!best.has_value())
            {
              std::vector<std::string> ks;
              bool oks = true;
              for(const auto &e : elems)
              {
                auto v = keyed_str(e);
                if(!v.has_value())
                {
                  oks = false;
                  break;
                }
                ks.push_back(*v);
              }
              if(oks)
              {
                std::size_t bi = 0;
                for(std::size_t i = 1; i < ks.size(); i++)
                {
                  const bool better =
                    func_name == "min" ? ks[i] < ks[bi] : ks[i] > ks[bi];
                  if(better)
                    bi = i;
                }
                best = bi;
              }
            }
            if(best.has_value())
              return elems[*best];
          }
          // Any other key, of one iterable: called on each element, the
          // first element of the extreme key (extreme_by_key)
          if(as_array(args).size() == 1 && is_python_list_type(arg.type()))
            for(const auto &k : as_array(mm_kw))
              if(json_string(json_member(k, "arg")) == "key")
                if(
                  auto r = extreme_by_key(
                    arg, json_member(k, "value"), func_name == "max", expr))
                  return *r;
          // key= present but not foldable: nondet (never ignore the key).
          return side_effect_expr_nondett{
            python_value_type(), get_location(expr)};
        }
      }
      // Helper: classify a type as numeric (int / float) — anything
      // else (string structs, list structs, python_value tagged
      // unions, etc.) is left to the existing fallback paths so we
      // don't regress lexicographic string comparisons or
      // tagged-union value handling.
      // (a native string's handle is an id of 64 bits, not a number)
      auto is_numeric = [](const typet &t)
      {
        return (t.id() == ID_signedbv && !is_python_string_handle_type(t)) ||
               t.id() == ID_unsignedbv || t.id() == ID_integer ||
               t.id() == ID_floatbv || t.id() == ID_bool;
      };

      irep_idt op = (func_name == "min") ? ID_lt : ID_gt;

      // Single-argument list form on numeric element types: walk
      // a constant list and compute via chained if-then-else.
      if(as_array(args).size() == 1)
      {
        exprt arg = convert_expression(*as_array(args).begin());
        // PLR §6.10.1: min()/max() compare elements pairwise, so a constant
        // list spanning mixed orderable categories (e.g. int + str) raises
        // TypeError -- the same rule sorted() enforces. No key= (a key remaps
        // the compared values).
        if(constant_list_orderable_conflict(arg))
        {
          const jsont &mkw = json_member(expr, "keywords");
          bool has_key = false;
          if(mkw.is_array())
            for(const auto &k : as_array(mkw))
              if(json_string(json_member(k, "arg")) == "key")
                has_key = true;
          if(!has_key)
          {
            emit_conditional_exception(true_exprt{}, "TypeError");
            return side_effect_expr_nondett{
              python_value_type(), get_location(expr)};
          }
        }
        // Constant-STRING sequence: lexicographic min/max at conversion
        // time (PLR §6.10.1 string ordering). Previously these fell to
        // the nil tail and the enclosing assert was silently DROPPED
        // (max(['a','b','c']) == 'c' passed vacuously); the honest fold
        // proves it, and symbolic string elements stay nondet.
        {
          exprt seq = arg;
          if(seq.id() == ID_symbol)
          {
            auto lit = list_literals.find(to_symbol_expr(seq).get_identifier());
            if(lit != list_literals.end())
              seq = lit->second;
            else
            {
              auto tl =
                tuple_literals.find(to_symbol_expr(seq).get_identifier());
              if(tl != tuple_literals.end())
                seq = tl->second;
            }
          }
          std::vector<exprt> selems;
          // min/max over a constant STRING iterates its CODE POINTS
          // (PLR §3.6): elements are the single-character strings.
          {
            auto sv = extract_string_value(seq);
            if(sv.has_value() && !is_python_list_type(seq.type()))
            {
              const std::string &sc = *sv;
              for(std::size_t ci = 0; ci < sc.size();)
              {
                const unsigned char b = static_cast<unsigned char>(sc[ci]);
                std::size_t clen = 1;
                if(b >= 0xF0)
                  clen = 4;
                else if(b >= 0xE0)
                  clen = 3;
                else if(b >= 0xC0)
                  clen = 2;
                selems.push_back(python_string_literal(sc.substr(ci, clen)));
                ci += clen;
              }
            }
          }
          if(
            selems.empty() && is_python_list_type(seq.type()) &&
            seq.id() == ID_struct && seq.operands().size() >= 2 &&
            seq.operands()[0].is_constant() &&
            seq.operands()[1].id() == ID_array)
          {
            mp_integer n;
            if(!to_integer(to_constant_expr(seq.operands()[0]), n) && n > 0)
            {
              for(mp_integer i = 0; i < n; ++i)
              {
                auto el = list_literal_element(seq.operands()[1], i.to_ulong());
                if(!el.has_value())
                  break;
                selems.push_back(std::move(*el));
              }
            }
          }
          else if(is_python_tuple_type(seq.type()) && seq.id() == ID_struct)
            for(const auto &op : seq.operands())
              selems.push_back(op);
          if(!selems.empty())
          {
            std::vector<std::string> vals;
            bool all_str = true;
            for(const auto &e : selems)
            {
              // a native string's handle denotes its string
              auto sv = extract_string_value(
                is_python_string_handle_type(e.type())
                  ? python_string_handle_denotation(e)
                  : e);
              if(!sv.has_value())
              {
                all_str = false;
                break;
              }
              vals.push_back(*sv);
            }
            if(all_str)
            {
              std::size_t bi = 0;
              for(std::size_t i = 1; i < vals.size(); i++)
              {
                const bool better =
                  func_name == "min" ? vals[i] < vals[bi] : vals[i] > vals[bi];
                if(better)
                  bi = i;
              }
              return python_string_literal(vals[bi]);
            }
          }
        }
        // Tuple-argument form: walk the struct.s components in
        // order. PLR §6.10.2 treats tuples and lists uniformly
        // for min()/max().
        if(!arg.is_nil() && is_python_tuple_type(arg.type()))
        {
          // Tuple is empty when it has no components.
          const auto &tuple_st = to_struct_type(arg.type());
          if(tuple_st.components().empty())
          {
            emit_conditional_exception(true_exprt{}, "ValueError");
            return side_effect_expr_nondett{
              python_int_type(), get_location(expr)};
          }
          // Resolve a symbol-bound tuple to its tracked literal so
          // the constant-fold path fires for `t = (...); min(t)`.
          const exprt *tuple_val = nullptr;
          if(arg.id() == ID_struct)
            tuple_val = &arg;
          else if(arg.id() == ID_symbol)
          {
            auto it = tuple_literals.find(to_symbol_expr(arg).get_identifier());
            if(it != tuple_literals.end())
              tuple_val = &it->second;
          }
          // Constant tuple fast path: walk the operands.
          if(
            tuple_val != nullptr && tuple_val->id() == ID_struct &&
            tuple_val->operands().size() == tuple_st.components().size())
          {
            std::vector<exprt> elems;
            for(const auto &op : tuple_val->operands())
              elems.push_back(op);
            bool all_num = !elems.empty() &&
                           std::all_of(
                             elems.begin(),
                             elems.end(),
                             [&](const exprt &e)
                             {
                               const typet &t = e.type();
                               return t.id() == ID_signedbv ||
                                      t.id() == ID_unsignedbv ||
                                      t.id() == ID_floatbv ||
                                      t.id() == ID_bool || t.id() == ID_integer;
                             });
            if(all_num)
            {
              bool any_float = std::any_of(
                elems.begin(),
                elems.end(),
                [](const exprt &e) { return e.type().id() == ID_floatbv; });
              if(any_float)
              {
                for(auto &e : elems)
                  if(e.type().id() != ID_floatbv)
                    e = safe_typecast(e, double_type());
              }
              else
              {
                for(std::size_t i = 1; i < elems.size(); i++)
                  if(elems[i].type() != elems[0].type())
                    elems[i] = safe_typecast(elems[i], elems[0].type());
              }
              exprt result = elems[0];
              for(std::size_t i = 1; i < elems.size(); i++)
                result = if_exprt{
                  binary_relation_exprt{elems[i], op, result},
                  elems[i],
                  result};
              return result;
            }
          }
        }
        if(!arg.is_nil() && is_python_list_type(arg.type()))
        {
          const auto &lt = to_struct_type(arg.type());
          typet elem_type =
            to_array_type(lt.components()[1].type()).element_type();
          // PLR builtins: min()/max() on an empty sequence raises
          // ValueError. The check uses the list's runtime length
          // member, so it works for both literal-empty lists like
          // \`max([])\` and runtime-empty lists.
          {
            // PLR 8.4: the empty-sequence ValueError is CATCHABLE
            // (`try: max([]) except ValueError:` must catch). The
            // previous add_check emitted a bare property that
            // try/except could not intercept; the conditional-
            // exception channel keeps it loud when uncaught and
            // catchable when handled.
            member_exprt list_length{arg, "length", signedbv_typet{64}};
            emit_conditional_exception(
              binary_relation_exprt{
                list_length, ID_le, from_integer(0, signedbv_typet{64})},
              "ValueError");
          }
          // Constant-list fast path (numeric or value-tagged).
          const exprt *list_val = nullptr;
          if(arg.id() == ID_struct)
            list_val = &arg;
          else if(arg.id() == ID_symbol)
          {
            auto it = list_literals.find(to_symbol_expr(arg).get_identifier());
            if(it != list_literals.end())
              list_val = &it->second;
          }
          if(
            list_val != nullptr && list_val->operands().size() >= 2 &&
            list_val->operands()[0].is_constant())
          {
            mp_integer lv;
            if(!to_integer(to_constant_expr(list_val->operands()[0]), lv))
            {
              const exprt &data_arr = list_val->operands()[1];
              std::vector<exprt> elems;
              for(mp_integer i = 0; i < lv; ++i)
              {
                auto idx = i.to_ulong();
                if(idx < data_arr.operands().size())
                  elems.push_back(data_arr.operands()[idx]);
              }
              // Only handle homogeneous-numeric lists here. Mixed
              // int/float or non-numeric (string) is left to fall
              // through to the existing fallback (so we don't
              // regress lexicographic string comparison).
              bool all_int =
                !elems.empty() && std::all_of(
                                    elems.begin(),
                                    elems.end(),
                                    [&](const exprt &e)
                                    {
                                      return is_numeric(e.type()) &&
                                             e.type().id() != ID_floatbv &&
                                             e.type().id() != ID_integer;
                                    });
              bool all_num = !elems.empty() && std::all_of(
                                                 elems.begin(),
                                                 elems.end(),
                                                 [&](const exprt &e) {
                                                   return is_numeric(e.type());
                                                 });
              if(all_int)
              {
                exprt result = elems[0];
                for(std::size_t i = 1; i < elems.size(); i++)
                  result = if_exprt{
                    binary_relation_exprt{elems[i], op, result},
                    elems[i],
                    result};
                return result;
              }
              if(all_num)
              {
                // Mixed int/float — promote everything to double.
                std::vector<exprt> promoted;
                for(auto &e : elems)
                  promoted.push_back(
                    e.type().id() == ID_floatbv
                      ? e
                      : safe_typecast(e, double_type()));
                exprt result = promoted[0];
                for(std::size_t i = 1; i < promoted.size(); i++)
                  result = if_exprt{
                    binary_relation_exprt{promoted[i], op, result},
                    promoted[i],
                    result};
                // Cast back to the declared element type when it's
                // an int (so that `max([1, 2.5, 3]) == 3` works:
                // the assertion compares to an int constant).
                if(elem_type != double_type() && is_numeric(elem_type))
                  result = safe_typecast(result, elem_type);
                return result;
              }
              // Heterogeneous list whose declared element type is
              // python_value_type (a tagged-union). Inspect the
              // tag/int_val/float_val fields of each constant
              // operand and unwrap to a concrete numeric value.
              if(
                !elems.empty() && is_python_value_type(elems[0].type()) &&
                std::all_of(
                  elems.begin(),
                  elems.end(),
                  [](const exprt &e)
                  {
                    return is_python_value_type(e.type()) &&
                           e.id() == ID_struct && e.operands().size() >= 3;
                  }))
              {
                std::vector<exprt> unwrapped;
                bool all_int_or_float = true;
                bool any_float = false;
                for(const auto &e : elems)
                {
                  // tag (int32) is field 0, int_val (int64) is
                  // field 1, float_val (double) is field 2.
                  const exprt &tag_e = e.operands()[0];
                  if(!tag_e.is_constant())
                  {
                    all_int_or_float = false;
                    break;
                  }
                  mp_integer tag_v;
                  if(to_integer(to_constant_expr(tag_e), tag_v))
                  {
                    all_int_or_float = false;
                    break;
                  }
                  if(tag_v == static_cast<int>(python_type_tagt::INT))
                    unwrapped.push_back(e.operands()[1]);
                  else if(tag_v == static_cast<int>(python_type_tagt::FLOAT))
                  {
                    unwrapped.push_back(e.operands()[2]);
                    any_float = true;
                  }
                  else
                  {
                    all_int_or_float = false;
                    break;
                  }
                }
                if(all_int_or_float && !unwrapped.empty())
                {
                  if(any_float)
                  {
                    for(auto &e : unwrapped)
                      if(e.type().id() != ID_floatbv)
                        e = safe_typecast(e, double_type());
                  }
                  else
                  {
                    for(std::size_t i = 1; i < unwrapped.size(); i++)
                      if(unwrapped[i].type() != unwrapped[0].type())
                        unwrapped[i] =
                          safe_typecast(unwrapped[i], unwrapped[0].type());
                  }
                  exprt result = unwrapped[0];
                  for(std::size_t i = 1; i < unwrapped.size(); i++)
                    result = if_exprt{
                      binary_relation_exprt{unwrapped[i], op, result},
                      unwrapped[i],
                      result};
                  return result;
                }
              }
            }
          }
          // Non-literal numeric list with a numeric element type:
          // PLR §6.10.2: emit a runtime reduction. Walk the data
          // array up to length, accumulating min/max via guarded
          // updates. This handles min(args) / max(args) where args
          // is a *args list of python_value, the typical case in
          // user-defined varargs functions.
          // Closed-form min/max (comprehension-closedform plan, P3;
          // --python-smt-containers): the witness pattern -- a fresh
          // m with assume(len > 0 =>
          //   (exists j: data[j] == m) AND (forall j: data[j] <= m))
          // (>= for min). Exact at any symbolic length; the empty-
          // sequence ValueError is already emitted above. INTEGER
          // elements only: for floats, `forall j: data[j] <= m` is
          // FALSE when any element is NaN (IEEE: NaN comparisons are
          // unordered), while CPython's min/max IGNORE or PROPAGATE
          // NaN depending on its position -- the quantified encoding
          // would raise a spurious unsatisfiable-assume (vacuous
          // proofs). Floats keep the bounded reduction below.
          if(python_smt_containers_flag() && is_python_list_type(arg.type()))
          {
            const auto &st_q = to_struct_type(arg.type());
            const auto &data_t_q = to_array_type(st_q.components()[1].type());
            if(
              data_t_q.element_type().id() == ID_signedbv ||
              data_t_q.element_type().id() == ID_unsignedbv)
            {
              const typet &et = data_t_q.element_type();
              member_exprt d_q{arg, "data", data_t_q};
              member_exprt l_q{arg, "length", signedbv_typet{64}};
              symbol_exprt m = mint_witness_symbol("__mm_w_", et);
              symbol_exprt wj = fresh_bound_index("__mm_j_");
              exprt witness =
                exists_in_range(wj, l_q, equal_exprt{index_exprt{d_q, wj}, m});
              symbol_exprt bj = fresh_bound_index("__mm_b_");
              const irep_idt bound_op = (func_name == "min") ? ID_ge : ID_le;
              exprt bound = forall_in_range(
                bj,
                l_q,
                binary_relation_exprt{index_exprt{d_q, bj}, bound_op, m});
              exprt nonempty = binary_relation_exprt{
                l_q, ID_gt, from_integer(0, signedbv_typet{64})};
              pending_checks.push_back(code_assumet{implies_exprt{
                std::move(nonempty),
                and_exprt{std::move(witness), std::move(bound)}}});
              if(m.type() != python_int_type())
                return typecast_exprt{m, python_int_type()};
              return std::move(m);
            }
          }

          if(is_python_list_type(arg.type()))
          {
            const auto &list_st_mm = to_struct_type(arg.type());
            const auto &data_t_mm =
              to_array_type(list_st_mm.components()[1].type());
            const typet &elem_t_mm = data_t_mm.element_type();
            bool elem_is_value_mm = is_python_value_type(elem_t_mm);
            typet acc_type = elem_is_value_mm ? python_int_type() : elem_t_mm;
            // str, tuple and tagged elements: the reduction with the
            // ordering of python_order_compare (PLR 6.10.1; min/max return
            // the first least/greatest element; tagged elements read as ints
            // gave an int for a list of strs)
            if(
              elem_is_value_mm || is_python_string_type(elem_t_mm) ||
              is_python_string_handle_type(elem_t_mm) ||
              is_python_tuple_type(elem_t_mm))
            {
              member_exprt llen{arg, "length", signedbv_typet{64}};
              member_exprt ldata{arg, "data", data_t_mm};
              static unsigned mms_ctr = 0;
              const std::string mn = std::string{"__"} + id2string(func_name) +
                                     "_s_" + std::to_string(mms_ctr++);
              symbolt ms{irep_idt{qualify_name(mn)}, elem_t_mm, "python"};
              ms.base_name = mn;
              ms.is_lvalue = true;
              ms.is_state_var = true;
              symbol_table.add(ms);
              const symbol_exprt acc =
                symbol_table.lookup_ref(qualify_name(mn)).symbol_expr();
              pending_checks.push_back(code_frontend_assignt{
                acc, index_exprt{ldata, from_integer(0, signedbv_typet{64})}});
              emit_scan_bound_guard(llen, get_location(expr));
              bool ordered = true;
              for(std::size_t i = 1; i < PYTHON_MAX_LIST_LENGTH && ordered; i++)
              {
                const exprt idx = from_integer(i, signedbv_typet{64});
                const exprt elem = index_exprt{ldata, idx};
                const auto better = python_order_compare(
                  func_name == "min" ? "Lt" : "Gt",
                  elem,
                  acc,
                  get_location(expr));
                if(!better.has_value())
                {
                  ordered = false;
                  break;
                }
                pending_checks.push_back(code_ifthenelset{
                  and_exprt{binary_relation_exprt{idx, ID_lt, llen}, *better},
                  code_frontend_assignt{acc, elem}});
              }
              if(ordered)
                return is_python_string_handle_type(elem_t_mm)
                         ? python_string_handle_denotation(acc)
                         : exprt{acc};
            }
            if(is_numeric(acc_type) || elem_is_value_mm)
            {
              member_exprt llen{arg, "length", signedbv_typet{64}};
              member_exprt ldata{arg, "data", data_t_mm};
              static unsigned mm_ctr = 0;
              std::string mn = std::string{"__"} + id2string(func_name) + "_" +
                               std::to_string(mm_ctr++);
              std::string mq = qualify_name(mn);
              irep_idt mi{mq};
              if(symbol_table.lookup(mi) == nullptr)
              {
                symbolt ms{mi, acc_type, "python"};
                ms.base_name = mn;
                ms.is_lvalue = true;
                ms.is_state_var = true;
                symbol_table.add(ms);
              }
              symbol_exprt acc = symbol_table.lookup_ref(mi).symbol_expr();
              // Initialise with the first element (data[0]).
              {
                exprt e0 =
                  index_exprt{ldata, from_integer(0, signedbv_typet{64})};
                if(elem_is_value_mm)
                  e0 = unwrap_value(e0, acc_type);
                else if(e0.type() != acc_type)
                  e0 = safe_typecast(e0, acc_type);
                pending_checks.push_back(code_frontend_assignt{acc, e0});
              }
              // For i in 1..MAX, if i < length, update acc.
              emit_scan_bound_guard(llen, get_location(expr));
              for(std::size_t i = 1; i < PYTHON_MAX_LIST_LENGTH; i++)
              {
                exprt idx = from_integer(i, signedbv_typet{64});
                exprt elem = index_exprt{ldata, idx};
                if(elem_is_value_mm)
                  elem = unwrap_value(elem, acc_type);
                else if(elem.type() != acc_type)
                  elem = safe_typecast(elem, acc_type);
                exprt better = binary_relation_exprt{elem, op, acc};
                exprt in_range = binary_relation_exprt{idx, ID_lt, llen};
                pending_checks.push_back(code_ifthenelset{
                  and_exprt{in_range, better},
                  code_frontend_assignt{acc, elem}});
              }
              return std::move(acc);
            }
          }
        }
      }

      // Variadic numeric form: min(a, b, c, ...).
      if(as_array(args).size() >= 2)
      {
        std::vector<exprt> elems;
        bool all_num = true;
        for(const auto &a : as_array(args))
        {
          exprt e = convert_expression(a);
          if(e.is_nil())
          {
            // An operand failed to convert: return a sound NONDET value,
            // not nil -- an engaged optional holding nil is treated as
            // "handled" by the caller and would DROP the enclosing
            // statement (the vacuity anti-pattern; see
            // scripts/lint_python_frontend.py).
            return side_effect_expr_nondett{
              python_value_type(), get_location(expr)};
          }
          // Evaluate-once: elems are duplicated across the pairwise-comparison
          // fold (and the 2-arg fallback below reuses them), so a side-effecting
          // call operand must run exactly once (`min(o.bump(), 5)`).
          e = materialize_call_operand(e);
          if(!is_numeric(e.type()))
            all_num = false;
          elems.push_back(std::move(e));
        }
        // PLR §6.10.1: min()/max() order their arguments pairwise, so
        // mixing a number and a string is unorderable -> TypeError.
        {
          int cats = 0;
          for(const auto &e : elems)
          {
            if(is_numeric(e.type()))
              cats |= 1;
            else if(is_python_string_type(e.type()))
              cats |= 2;
          }
          if(cats == 3)
          {
            emit_conditional_exception(true_exprt{}, "TypeError");
            return side_effect_expr_nondett{
              python_int_type(), get_location(expr)};
          }
        }
        // Ints only, or floats only: one type, compared directly.
        const bool all_int = all_num && std::all_of(
                                          elems.begin(),
                                          elems.end(),
                                          [](const exprt &e) {
                                            return e.type().id() != ID_floatbv;
                                          });
        const bool all_float = std::all_of(
          elems.begin(),
          elems.end(),
          [](const exprt &e) { return e.type().id() == ID_floatbv; });
        if(all_int || all_float)
        {
          for(std::size_t i = 1; i < elems.size(); i++)
            if(elems[i].type() != elems[0].type())
              elems[i] = safe_typecast(elems[i], elems[0].type());
          exprt result = elems[0];
          for(std::size_t i = 1; i < elems.size(); i++)
            result = if_exprt{
              binary_relation_exprt{elems[i], op, result}, elems[i], result};
          return result;
        }
        // PLR builtins min/max: the first smallest (largest) argument
        // itself, by the ordering of PLR 6.10.1 (python_order_compare: an
        // int and a float exactly, strs lexicographically, runtime-typed
        // values by their types). Converting ints to double lost their
        // value above 2**53 and their type (max(1, 0.5) is the int 1), and
        // a relation on two tagged values or strs is not converted by the
        // back end (any result was possible).
        {
          const std::string ord = func_name == "min" ? "Lt" : "Gt";
          bool same_type = true;
          for(const auto &e : elems)
            same_type = same_type && e.type() == elems[0].type();
          std::vector<exprt> vs = elems;
          if(!same_type)
            for(auto &e : vs)
              if(!is_python_value_type(e.type()))
                e = wrap_value(e);
          exprt result = vs[0];
          bool ok = true;
          for(std::size_t i = 1; ok && i < vs.size(); i++)
          {
            // The accumulated result is read by each later comparison:
            // a temporary, so the comparisons do not grow with the count.
            static unsigned mm_ctr = 0;
            const std::string nm = "__minmax_acc_" + std::to_string(mm_ctr++);
            const irep_idt id{qualify_name(nm)};
            symbolt ts{id, result.type(), "python"};
            ts.base_name = nm;
            ts.is_lvalue = true;
            ts.is_state_var = true;
            ts.is_static_lifetime = current_function.empty();
            symbol_table.add(ts);
            const symbol_exprt acc = symbol_table.lookup_ref(id).symbol_expr();
            pending_checks.push_back(code_frontend_assignt{acc, result});
            auto better =
              python_order_compare(ord, vs[i], acc, get_location(expr));
            if(!better.has_value())
            {
              ok = false;
              break;
            }
            result = if_exprt{*better, vs[i], acc};
          }
          if(ok)
            return result;
        }

        // Two-arg legacy fallback (preserved for non-numeric mixes that
        // previously worked, e.g. comparing python_value tagged unions). REUSE
        // the already-converted (and materialised) elems -- re-converting would
        // evaluate a side-effecting call operand a SECOND time.
        if(elems.size() == 2)
        {
          exprt a = elems[0];
          exprt b = elems[1];
          if(a.type() != b.type())
          {
            if(a.type().id() == ID_floatbv)
              b = safe_typecast(b, a.type());
            else if(b.type().id() == ID_floatbv)
              a = safe_typecast(a, b.type());
            else
              b = safe_typecast(b, a.type());
          }
          return if_exprt{binary_relation_exprt{a, op, b}, a, b};
        }
      }
    }
    // Unmatched / keyworded shapes: a NONDET result, never nil -- a nil
    // expr propagates into the enclosing statement and the statement is
    // silently DROPPED (an `assert max(...) == 3` vanished entirely: an
    // under-approximation false-proof channel, found when the key= gate
    // exposed this tail).
    return side_effect_expr_nondett{python_value_type(), get_location(expr)};
  }

  return std::nullopt;
}

static std::size_t native_parse_max_digits(int base)
{
  std::size_t k = 0;
  for(mp_integer v = (mp_integer{1} << 63) - 1; v > 0; v /= base)
    ++k;
  return k;
}

exprt python_convertert::emit_int_parse(
  const exprt &str,
  int base,
  bool base_nonconst,
  const source_locationt &loc)
{
  emit_may_raise("ValueError");
  // PLR 4.1 / builtins int(x, base): the base must reach the
  // solver. The intrinsic used to be applied to the string alone,
  // so int(s, 16) parsed s as decimal (int('10', 16) == 10 was
  // proved). Pass the radix as the intrinsic's second argument,
  // always (10 by default), so every application of the shared
  // function symbol has the same arity. A base the solver cannot
  // take (0 = auto-detect, or non-constant) yields an
  // unconstrained int: sound, imprecise.
  if(base_nonconst || base < 2 || base > 36)
  {
    log_overapprox(
      "int() of a symbolic string in base 0 or a non-constant base: "
      "returning nondet");
    return side_effect_expr_nondett{python_int_type(), loc};
  }
  if(str.type().id() == ID_string)
    return emit_native_int_parse(str, base, loc);
  // Parse into 128 bits. The solver's parse axioms exclude every input
  // whose value overflows the result type, so parsing straight into the
  // 64-bit model dropped those inputs (a vacuous proof of e.g.
  // `s[0] != 'f'` after `int(s, 16)` of 16 digits). The wide result is
  // converted to the int model like other symbolic arithmetic: exact under
  // --python-unbounded-ints, wrapping in the default 64-bit model. Only
  // numerals beyond 128 bits stay excluded.
  const signedbv_typet wide{128};
  const irep_idt fid{ID_cprover_string_parse_int_func};
  if(symbol_table.lookup(fid) == nullptr)
  {
    symbolt fs{
      fid,
      mathematical_function_typet({str.type(), wide, wide}, wide),
      "python"};
    fs.base_name = id2string(fid);
    symbol_table.add(fs);
  }
  // The value is used only for the strings is_valid_long accepts (below),
  // of at most a sign and the digits of the largest 64-bit value: the parse
  // need not constrain longer strings (and the solver's axioms for each
  // longer one are wasted).
  function_application_exprt app{
    symbol_table.lookup_ref(fid).symbol_expr(),
    {str,
     from_integer(base, wide),
     from_integer(native_parse_max_digits(base) + 1, wide)}};
  app.type() = wide;
  static unsigned parse_ctr = 0;
  const std::string rn = "__str_parse_" + std::to_string(parse_ctr++);
  const irep_idt rid{"python::" + rn};
  if(symbol_table.lookup(rid) == nullptr)
  {
    symbolt rs{rid, wide, "python"};
    rs.base_name = rn;
    rs.is_lvalue = true;
    rs.is_state_var = true;
    symbol_table.add(rs);
  }
  const symbol_exprt res = symbol_table.lookup_ref(rid).symbol_expr();
  pending_checks.push_back(code_frontend_assignt{res, std::move(app)});
  // The parse axioms give a value for any string; it is the Python value
  // only for an optional sign followed by digits of the base (the solver's
  // is-valid-number test). Every other accepted spelling (whitespace, '_'
  // separators, a 0x/0o/0b prefix) gets an unconstrained value: before, it
  // got the wrong one (`int(s, 16) != 31` was proved for s == "0x1f").
  // Whether str is an optional sign and digits of the base, at most as long
  // as the longest 64-bit numeral (the format only; longer numerals, with
  // leading zeros, get an unconstrained value). The value is exact for
  // those: within the 128-bit parse.
  const irep_idt vid{ID_cprover_string_is_valid_long_func};
  if(symbol_table.lookup(vid) == nullptr)
  {
    symbolt vs{
      vid,
      mathematical_function_typet(
        {str.type(), signedbv_typet{64}, signedbv_typet{64}}, bool_typet{}),
      "python"};
    vs.base_name = id2string(vid);
    symbol_table.add(vs);
  }
  function_application_exprt valid_app{
    symbol_table.lookup_ref(vid).symbol_expr(),
    {str,
     from_integer(base, signedbv_typet{64}),
     from_integer(native_parse_max_digits(base) + 1, signedbv_typet{64})}};
  valid_app.type() = bool_typet{};
  const std::string vn = "__str_parse_valid_" + std::to_string(parse_ctr);
  const irep_idt vrid{"python::" + vn};
  const std::string an = "__str_parse_any_" + std::to_string(parse_ctr);
  const irep_idt arid{"python::" + an};
  for(const auto &[id, nm, ty] :
      {std::tuple<irep_idt, std::string, typet>{vrid, vn, bool_typet{}},
       std::tuple<irep_idt, std::string, typet>{arid, an, wide}})
    if(symbol_table.lookup(id) == nullptr)
    {
      symbolt rs{id, ty, "python"};
      rs.base_name = nm;
      rs.is_lvalue = true;
      rs.is_state_var = true;
      symbol_table.add(rs);
    }
  const symbol_exprt valid = symbol_table.lookup_ref(vrid).symbol_expr();
  const symbol_exprt any = symbol_table.lookup_ref(arid).symbol_expr();
  pending_checks.push_back(code_frontend_assignt{valid, std::move(valid_app)});
  pending_checks.push_back(
    code_frontend_assignt{any, side_effect_expr_nondett{wide, loc}});
  const typet &it = python_int_type();
  // The value is exact for a numeral the int model holds: within 64 bits
  // in the default model (the minimum included), any such numeral with
  // unbounded ints. Any other value is unconstrained there, like the
  // overflows of other symbolic arithmetic.
  exprt exact = valid;
  if(it.id() == ID_signedbv)
    exact = and_exprt{
      valid,
      binary_relation_exprt{
        res, ID_ge, from_integer(to_signedbv_type(it).smallest(), wide)},
      binary_relation_exprt{
        res, ID_le, from_integer(to_signedbv_type(it).largest(), wide)}};
  return typecast_exprt{if_exprt{exact, res, any}, it};
}

std::pair<exprt, exprt> python_convertert::native_digit_string(
  const exprt &str,
  int base,
  int letter_case)
{
  // Whether `str` is 1..K digits of `base` (letters of the given case:
  // 0 both, 1 lower, 2 upper), and its value as a 128-bit bit-vector (no
  // overflow for K digits). A character's digit value is selected by
  // comparing its code with the digit codes, so no Int-to-bit-vector
  // conversion is needed (solvers handle int2bv of string-derived Ints
  // poorly). K is the number of digits of the largest 64-bit value.
  const integer_typet Z;
  const exprt len = native_string_app(
    ID_cprover_string_length_func, {string_typet{}}, {str}, Z);
  auto code_at = [&](const exprt &i) -> exprt
  {
    const exprt ch = native_string_app(
      ID_cprover_string_char_at_func,
      {string_typet{}, Z},
      {str, i},
      string_typet{});
    return native_string_app(
      ID_cprover_string_to_code_func, {string_typet{}}, {ch}, Z);
  };
  auto zi = [&](long long v) { return from_integer(v, Z); };
  auto fresh = [&](const std::string &stem, const typet &t) -> symbol_exprt
  {
    static unsigned ctr = 0;
    const std::string nm = "__nparse_" + stem + "_" + std::to_string(ctr++);
    const irep_idt id{"python::" + nm};
    symbolt ss{id, t, "python"};
    ss.base_name = nm;
    ss.is_lvalue = true;
    ss.is_state_var = true;
    symbol_table.add(ss);
    return symbol_table.lookup_ref(id).symbol_expr();
  };
  const std::size_t K = native_parse_max_digits(base);
  // With unbounded ints the value is an SMT Int; it is accumulated as one,
  // as a 128-bit bit-vector it was converted twice (bv2int).
  const typet W = python_int_type().id() == ID_integer
                    ? typet{integer_typet{}}
                    : typet{signedbv_typet{128}};
  auto zw = [&](long long v) { return from_integer(v, W); };
  std::vector<std::pair<long long, long long>> digit_codes;
  for(int d = 0; d < base; ++d)
  {
    if(d < 10)
      digit_codes.emplace_back('0' + d, d);
    else
    {
      if(letter_case != 2)
        digit_codes.emplace_back('a' + d - 10, d);
      if(letter_case != 1)
        digit_codes.emplace_back('A' + d - 10, d);
    }
  }
  const symbol_exprt n = fresh("len", Z);
  pending_checks.push_back(code_frontend_assignt{n, len});
  exprt acc = zw(0);
  exprt ok = true_exprt{};
  exprt result = zw(0);
  exprt valid = false_exprt{};
  for(std::size_t i = 0; i < K; ++i)
  {
    const symbol_exprt ci = fresh("c", Z);
    pending_checks.push_back(code_frontend_assignt{
      ci,
      if_exprt{
        binary_relation_exprt{zi(static_cast<long long>(i)), ID_lt, n},
        code_at(zi(static_cast<long long>(i))),
        zi(-1)}});
    exprt dv = zw(0);
    exprt is_digit = false_exprt{};
    for(const auto &[code, d] : digit_codes)
    {
      const equal_exprt eq{ci, zi(code)};
      dv = if_exprt{eq, zw(d), dv};
      is_digit = or_exprt{is_digit, eq};
    }
    const symbol_exprt oi = fresh("ok", bool_typet{});
    pending_checks.push_back(
      code_frontend_assignt{oi, and_exprt{ok, is_digit}});
    const symbol_exprt ai = fresh("acc", W);
    pending_checks.push_back(
      code_frontend_assignt{ai, plus_exprt{mult_exprt{acc, zw(base)}, dv}});
    acc = ai;
    ok = oi;
    const exprt here = equal_exprt{n, zi(static_cast<long long>(i + 1))};
    result = if_exprt{here, ai, result};
    valid = or_exprt{valid, and_exprt{here, oi}};
  }
  const symbol_exprt val = fresh("val", W);
  pending_checks.push_back(code_frontend_assignt{val, result});
  const symbol_exprt vld = fresh("valid", bool_typet{});
  pending_checks.push_back(code_frontend_assignt{vld, valid});
  return {vld, val};
}

exprt python_convertert::emit_native_int_parse(
  const exprt &str,
  int base,
  const source_locationt &loc)
{
  // Native SMT strings: the refined-string parse intrinsics have no SMT
  // encoding (they were unconstrained: int("0", 16) gave -1). For an
  // optional sign and 1..K digits of the base the value is exact
  // (native_digit_string); any other string (other accepted spellings,
  // longer numerals, invalid input) gets an unconstrained value.
  const typet &it = python_int_type();
  const integer_typet Z;
  const string_typet S;
  const exprt len =
    native_string_app(ID_cprover_string_length_func, {S}, {str}, Z);
  const exprt first = native_string_app(
    ID_cprover_string_substring_func,
    {S, Z, Z},
    {str, from_integer(0, Z), from_integer(1, Z)},
    S);
  const exprt minus = equal_exprt{first, constant_exprt{"-", S}};
  const exprt sign =
    or_exprt{minus, equal_exprt{first, constant_exprt{"+", S}}};
  const exprt digits = if_exprt{
    sign,
    native_string_app(
      ID_cprover_string_substring_func,
      {S, Z, Z},
      {str, from_integer(1, Z), minus_exprt{len, from_integer(1, Z)}},
      S),
    str};
  const auto [valid, magnitude] = native_digit_string(digits, base, 0);
  const exprt val = if_exprt{minus, unary_minus_exprt{magnitude}, magnitude};
  // Unbounded ints: every K-digit value is exact; the 64-bit model: those
  // within it (the minimum included); values beyond it are unconstrained,
  // like the overflows of other symbolic arithmetic.
  const exprt fits =
    it.id() == ID_signedbv
      ? exprt{and_exprt{
          valid,
          if_exprt{
            minus,
            binary_relation_exprt{
              magnitude,
              ID_le,
              from_integer(-to_signedbv_type(it).smallest(), magnitude.type())},
            binary_relation_exprt{
              magnitude,
              ID_le,
              from_integer(to_signedbv_type(it).largest(), magnitude.type())}}}}
      : valid;
  return if_exprt{
    fits, typecast_exprt{val, it}, side_effect_expr_nondett{it, loc}};
}

exprt python_convertert::string_of_float(
  const exprt &arg,
  const source_locationt &loc)
{
  // cprover_string_of_double_func gives the solver the result's content.
  // No SMT primitive under the native back end: some SMT String.
  if(use_smt_string_native)
  {
    // No SMT primitive for str(float); sound nondet SMT String.
    return bounded_nondet_string(loc);
  }
  exprt result = known_ascii(emit_string_function(
    ID_cprover_string_of_double_func,
    {arg},
    symbol_table,
    pending_checks,
    loop_depth > 0,
    current_function));
  auto ensure_fn2 = [&](const irep_idt &fid)
  {
    if(symbol_table.lookup(fid) == nullptr)
    {
      array_typet inf_array_type{
        unsignedbv_typet{8}, infinity_exprt(signedbv_typet{64})};
      std::vector<typet> at;
      if(fid == ID_cprover_associate_array_to_pointer_func)
      {
        at.push_back(inf_array_type);
        at.push_back(pointer_typet(unsignedbv_typet{8}, 64));
      }
      else
      {
        at.push_back(inf_array_type);
        at.push_back(signedbv_typet{64});
      }
      symbolt fs{
        fid,
        mathematical_function_typet(std::move(at), signedbv_typet{32}),
        "python"};
      fs.base_name = id2string(fid);
      symbol_table.add(fs);
    }
  };
  ensure_fn2(ID_cprover_associate_array_to_pointer_func);
  ensure_fn2(ID_cprover_associate_length_to_array_func);
  return result;
}

exprt python_convertert::bitmap_set_elements(const exprt &v)
{
  const typet lt = python_list_type(python_int_type());
  const auto &data_t = to_array_type(to_struct_type(lt).components()[1].type());
  static unsigned bsl_ctr = 0;
  const std::string tn = "__set_elements_" + std::to_string(bsl_ctr++);
  const irep_idt tid{qualify_name(tn)};
  symbolt ts{tid, lt, "python"};
  ts.base_name = tn;
  ts.is_lvalue = true;
  ts.is_state_var = true;
  ts.is_static_lifetime = current_function.empty();
  symbol_table.add(ts);
  const symbol_exprt l = symbol_table.lookup_ref(tid).symbol_expr();
  const signedbv_typet i64{64};
  const member_exprt len{l, "length", i64};
  const member_exprt data{l, "data", data_t};
  const exprt s = evaluate_once(v);
  const member_exprt bm{s, "bitmap", unsignedbv_typet{64}};
  const member_exprt off{s, "offset", i64};
  pending_checks.push_back(code_frontend_assignt{len, from_integer(0, i64)});
  for(int k = 0; k < 64; ++k)
  {
    const exprt bit = notequal_exprt{
      bitand_exprt{
        lshr_exprt{bm, from_integer(k, unsignedbv_typet{64})},
        from_integer(1, unsignedbv_typet{64})},
      from_integer(0, unsignedbv_typet{64})};
    code_blockt add;
    // (more elements than the list holds: the model bound)
    source_locationt aloc = current_statement_location;
    aloc.set_property_class("python-model-bound");
    aloc.set_comment("container capacity exceeded (verifier model bound)");
    const exprt fits = binary_relation_exprt{
      len, ID_lt, from_integer(PYTHON_MAX_LIST_LENGTH, i64)};
    code_assertt a{fits};
    a.add_source_location() = aloc;
    add.add(std::move(a));
    add.add(code_assumet{fits});
    add.add(code_frontend_assignt{
      index_exprt{data, len},
      typecast_exprt::conditional_cast(
        plus_exprt{from_integer(k, i64), off}, python_int_type())});
    add.add(code_frontend_assignt{len, plus_exprt{len, from_integer(1, i64)}});
    pending_checks.push_back(code_ifthenelset{bit, std::move(add)});
  }
  return exprt{l};
}

std::optional<exprt>
python_convertert::iterable_view(const exprt &v, const std::string &func_name)
{
  // The handlers that read a tuple themselves keep it (list, tuple,
  // reversed, min, max, dict, iter).
  static const std::set<std::string> tuple_readers = {
    "sum", "sorted", "any", "all", "set", "frozenset", "enumerate", "zip"};
  if(
    is_python_tuple_type(v.type()) && v.type().id() == ID_struct &&
    tuple_readers.count(func_name) != 0)
  {
    exprt l = tuple_as_list(v);
    if(l.is_nil())
      return std::nullopt;
    return l;
  }
  // PLR 3.2: iterating a dict gives its keys, a str its characters (for
  // the handlers that read lists: their min, max, sum, ... was some value)
  static const std::set<std::string> list_readers = {
    "sum",
    "sorted",
    "any",
    "all",
    "min",
    "max",
    "enumerate",
    "zip",
    "list",
    "tuple",
    "reversed"};
  if(is_python_dict_type(v.type()) && list_readers.count(func_name) != 0)
    return dict_keys_list(v, source_locationt{});
  // a set of small ints: its elements in increasing order (CPython's order
  // for them; `reversed` of a set is a TypeError, its own handler)
  if(
    is_python_set_type(v.type()) && list_readers.count(func_name) != 0 &&
    func_name != "reversed")
    return bitmap_set_elements(v);
  if(is_python_string_type(v.type()) && list_readers.count(func_name) != 0)
  {
    std::optional<std::string> sv = extract_string_value(v);
    if(!sv.has_value() && v.id() == ID_symbol)
    {
      const auto it = string_constants.find(to_symbol_expr(v).get_identifier());
      if(it != string_constants.end())
        sv = it->second;
    }
    if(sv.has_value() && sv->size() <= PYTHON_MAX_LIST_LENGTH)
    {
      std::vector<exprt> chars;
      for(const char ch : *sv)
        chars.push_back(python_string_literal(std::string(1, ch)));
      const typet elem =
        chars.empty() ? typet{python_string_type()} : chars.front().type();
      struct_typet list_type = python_list_type(elem);
      const auto &data_type = to_array_type(list_type.components()[1].type());
      const std::size_t n = chars.size();
      while(chars.size() < PYTHON_MAX_LIST_LENGTH)
        chars.push_back(safe_zero(data_type.element_type()));
      return struct_exprt{
        {from_integer(static_cast<long long>(n), signedbv_typet{64}),
         build_list_data(std::move(chars), data_type)},
        list_type};
    }
  }
  // A tagged value: a list or a tuple (box_tuple) is read through the list
  // slot; a number (or None, under --python-check-iter-none) raises
  // TypeError; any other iterable (a str, dict, set, instance) gives some
  // list.
  static const std::set<std::string> tagged_readers = {
    "sum",
    "sorted",
    "any",
    "all",
    "set",
    "frozenset",
    "enumerate",
    "zip",
    "list",
    "tuple",
    "reversed",
    "min",
    "max"};
  if(!is_python_value_type(v.type()) || tagged_readers.count(func_name) == 0)
    return std::nullopt;
  exprt not_iterable = or_exprt{
    or_exprt{
      python_value_is(v, python_type_tagt::INT),
      python_value_is(v, python_type_tagt::FLOAT)},
    or_exprt{
      python_value_is(v, python_type_tagt::BOOL),
      python_value_is(v, python_type_tagt::COMPLEX)}};
  // (PLR 3.2: None is not iterable, a TypeError whatever the options)
  not_iterable =
    or_exprt{not_iterable, python_value_is(v, python_type_tagt::NONE)};
  emit_conditional_exception(not_iterable, "TypeError");
  // A tagged str, dict or set: its characters, keys or elements are not
  // read here (some list of unconstrained values was both imprecise and
  // costly, unconstrained strs for the string solver): not encoded
  {
    source_locationt nloc = current_statement_location;
    nloc.set_property_class("python-not-encoded");
    nloc.set_comment("a builtin iterating a runtime-typed str, dict or set");
    const exprt other = not_exprt{disjunction(
      {python_value_is(v, python_type_tagt::STR),
       python_value_is(v, python_type_tagt::DICT),
       python_value_is(v, python_type_tagt::SET)})};
    code_assertt na{other};
    na.add_source_location() = nloc;
    pending_checks.push_back(std::move(na));
    // (the path is cut: the view below would be some list)
    pending_checks.push_back(code_assumet{other});
  }
  const typet lt = python_list_type(python_value_type());
  static unsigned view_ctr = 0;
  const std::string tn = "__iterable_view_" + std::to_string(view_ctr++);
  const irep_idt tid{qualify_name(tn)};
  if(symbol_table.lookup(tid) == nullptr)
  {
    symbolt ts{tid, lt, "python"};
    ts.base_name = tn;
    ts.is_lvalue = true;
    ts.is_state_var = true;
    ts.is_static_lifetime = current_function.empty();
    symbol_table.add(ts);
  }
  const symbol_exprt tmp = symbol_table.lookup_ref(tid).symbol_expr();
  code_ifthenelset pick{
    python_value_is_sequence(v),
    code_frontend_assignt{tmp, python_value_list(v)},
    code_frontend_assignt{
      tmp, side_effect_expr_nondett{lt, source_locationt{}}}};
  pending_checks.push_back(std::move(pick));
  const member_exprt len{tmp, "length", signedbv_typet{64}};
  pending_checks.push_back(code_assumet{and_exprt{
    binary_relation_exprt{len, ID_ge, from_integer(0, signedbv_typet{64})},
    binary_relation_exprt{
      len, ID_le, from_integer(PYTHON_MAX_LIST_LENGTH, signedbv_typet{64})}}});
  return exprt{tmp};
}

exprt python_convertert::tuple_as_list(const exprt &v)
{
  // PLR 3.2: the list of the tuple's elements, of their common type or
  // tagged; nil for a tuple longer than the list model holds.
  const auto &comps = to_struct_type(v.type()).components();
  if(comps.size() > PYTHON_MAX_LIST_LENGTH)
    return nil_exprt{};
  exprt::operandst elems;
  for(const auto &c : comps)
    elems.push_back(member_exprt{v, c.get_name(), c.type()});
  typet elem_type = elems.empty() ? python_int_type() : elems.front().type();
  for(const auto &e : elems)
    if(e.type() != elem_type)
    {
      elem_type = python_value_type();
      break;
    }
  struct_typet list_type = python_list_type(elem_type);
  const auto &data_type = to_array_type(list_type.components()[1].type());
  for(auto &e : elems)
    if(e.type() != data_type.element_type())
      e = coerce_element(e, data_type.element_type());
  const std::size_t n = elems.size();
  while(elems.size() < PYTHON_MAX_LIST_LENGTH)
    elems.push_back(safe_zero(data_type.element_type()));
  return struct_exprt{
    {from_integer(static_cast<long long>(n), signedbv_typet{64}),
     build_list_data(std::move(elems), data_type)},
    list_type};
}

namespace
{
/// The runtime types of values the model distinguishes (PLR 3.2). BYTES is
/// bytes or bytearray (one representation); a frozenset is not represented.
enum class value_kindt
{
  NONE,
  BOOL,
  INT,
  FLOAT,
  COMPLEX,
  STR,
  BYTES,
  LIST,
  TUPLE,
  DICT,
  SET,
  FROZENSET,
  FUNC,
  INSTANCE
};

/// isinstance(v, C) for a value of built-in kind \p k (not an instance) and
/// a built-in class, abstract base class (collections.abc, numbers) or
/// typing alias C, by its canonical name: nullopt when the model cannot
/// tell (bytes or bytearray) or C is none of those.
std::optional<bool> builtin_isinstance(value_kindt k, const std::string &c)
{
  using K = value_kindt;
  if(c == "object")
    return true;
  // bytes and bytearray share the representation
  if(
    k == K::BYTES && (c == "bytes" || c == "bytearray" || c == "Hashable" ||
                      c == "MutableSequence"))
    return std::nullopt;
  static const std::map<std::string, std::set<K>> classes = {
    {"NoneType", {K::NONE}},
    {"bool", {K::BOOL}},
    {"int", {K::BOOL, K::INT}},
    {"float", {K::FLOAT}},
    {"complex", {K::COMPLEX}},
    {"str", {K::STR}},
    {"Text", {K::STR}},
    {"list", {K::LIST}},
    {"List", {K::LIST}},
    {"tuple", {K::TUPLE}},
    {"Tuple", {K::TUPLE}},
    {"dict", {K::DICT}},
    {"Dict", {K::DICT}},
    {"set", {K::SET}},
    {"frozenset", {K::FROZENSET}},
    {"FrozenSet", {K::FROZENSET}},
    {"bytes", {}},
    {"bytearray", {}},
    {"Iterable",
     {K::STR, K::BYTES, K::LIST, K::TUPLE, K::DICT, K::SET, K::FROZENSET}},
    {"Sized",
     {K::STR, K::BYTES, K::LIST, K::TUPLE, K::DICT, K::SET, K::FROZENSET}},
    {"Container",
     {K::STR, K::BYTES, K::LIST, K::TUPLE, K::DICT, K::SET, K::FROZENSET}},
    {"Collection",
     {K::STR, K::BYTES, K::LIST, K::TUPLE, K::DICT, K::SET, K::FROZENSET}},
    {"Reversible", {K::STR, K::BYTES, K::LIST, K::TUPLE, K::DICT}},
    {"Sequence", {K::STR, K::BYTES, K::LIST, K::TUPLE}},
    {"MutableSequence", {K::LIST}},
    {"ByteString", {K::BYTES}},
    {"Mapping", {K::DICT}},
    {"MutableMapping", {K::DICT}},
    {"Set", {K::SET, K::FROZENSET}},
    {"AbstractSet", {K::SET, K::FROZENSET}},
    {"MutableSet", {K::SET}},
    {"Hashable",
     {K::NONE,
      K::BOOL,
      K::INT,
      K::FLOAT,
      K::COMPLEX,
      K::STR,
      K::TUPLE,
      K::FROZENSET,
      K::FUNC}},
    {"Callable", {K::FUNC}},
    {"Iterator", {}},
    {"Generator", {}},
    {"Number", {K::BOOL, K::INT, K::FLOAT, K::COMPLEX}},
    {"Complex", {K::BOOL, K::INT, K::FLOAT, K::COMPLEX}},
    {"Real", {K::BOOL, K::INT, K::FLOAT}},
    {"Rational", {K::BOOL, K::INT}},
    {"Integral", {K::BOOL, K::INT}}};
  const auto it = classes.find(c);
  if(it == classes.end())
    return std::nullopt;
  return it->second.count(k) > 0;
}

/// Is the abstract base class \p sub a subclass of \p sup (collections.abc,
/// numbers)? Each is its own subclass.
bool abc_subclass(const std::string &sub, const std::string &sup)
{
  if(sub == sup)
    return true;
  static const std::map<std::string, std::set<std::string>> supers = {
    {"Collection", {"Sized", "Iterable", "Container"}},
    {"Reversible", {"Iterable"}},
    {"Iterator", {"Iterable"}},
    {"Generator", {"Iterator", "Iterable"}},
    {"Sequence",
     {"Reversible", "Collection", "Sized", "Iterable", "Container"}},
    {"MutableSequence",
     {"Sequence",
      "Reversible",
      "Collection",
      "Sized",
      "Iterable",
      "Container"}},
    {"ByteString",
     {"Sequence",
      "Reversible",
      "Collection",
      "Sized",
      "Iterable",
      "Container"}},
    {"Mapping", {"Collection", "Sized", "Iterable", "Container"}},
    {"MutableMapping",
     {"Mapping", "Collection", "Sized", "Iterable", "Container"}},
    {"Set", {"Collection", "Sized", "Iterable", "Container"}},
    {"AbstractSet", {"Collection", "Sized", "Iterable", "Container"}},
    {"MutableSet", {"Set", "Collection", "Sized", "Iterable", "Container"}},
    {"Complex", {"Number"}},
    {"Real", {"Complex", "Number"}},
    {"Rational", {"Real", "Complex", "Number"}},
    {"Integral", {"Rational", "Real", "Complex", "Number"}}};
  const auto it = supers.find(sub);
  return it != supers.end() && it->second.count(sup) > 0;
}

/// Is \p c an abstract base class or a typing alias (not a concrete
/// built-in class)? An instance of a user class may be one by its methods.
bool is_abstract_class_name(const std::string &c)
{
  static const std::set<std::string> concrete = {
    "object",
    "NoneType",
    "bool",
    "int",
    "float",
    "complex",
    "str",
    "bytes",
    "bytearray",
    "list",
    "tuple",
    "dict",
    "set",
    "frozenset"};
  return concrete.count(c) == 0;
}
} // namespace

exprt python_convertert::isinstance_of(
  const exprt &obj,
  const jsont &cls_node,
  const jsont &first_arg,
  const source_locationt &loc)
{
  const auto unknown = [&]() -> exprt
  { return side_effect_expr_nondett{bool_typet{}, loc}; };
  const auto disjoin = [](exprt a, exprt b) -> exprt
  {
    if(a.is_false() || b.is_true())
      return b;
    if(b.is_false() || a.is_true())
      return a;
    return or_exprt{std::move(a), std::move(b)};
  };
  // PLR 6.10.2 / library "Built-in Functions": a tuple of classes (or a
  // union `A | B`, PEP 604) is any of them.
  if(is_node_type(cls_node, "Tuple"))
  {
    exprt any = false_exprt{};
    for(const auto &e : as_array(json_member(cls_node, "elts")))
      any = disjoin(any, isinstance_of(obj, e, first_arg, loc));
    return any;
  }
  if(
    is_node_type(cls_node, "BinOp") &&
    is_node_type(json_member(cls_node, "op"), "BitOr"))
    return disjoin(
      isinstance_of(obj, json_member(cls_node, "left"), first_arg, loc),
      isinstance_of(obj, json_member(cls_node, "right"), first_arg, loc));
  if(obj.is_nil())
    return unknown();

  // The class: a user's or library class (`class_name`), or a built-in
  // class, abstract base class or typing alias by its canonical name
  // (`builtin_name`).
  std::string class_name, builtin_name;
  if(is_node_type(cls_node, "Name"))
  {
    const std::string n = json_string(json_member(cls_node, "id"));
    const bool model_class = model_class_names.count(n) > 0;
    if(class_types.count(n) > 0 && !(model_class && abc_imports.count(n)))
      class_name = n;
    else if(abc_imports.count(n) > 0)
      builtin_name = abc_imports.at(n);
    else if(name_holds_type_binding.count(irep_idt{qualify_name(n)}) > 0)
      return unknown(); // `T = list`: which class, the model does not say
    else if(!is_abstract_class_name(n) || n == "type")
      builtin_name = n;
    else
      return unknown();
  }
  else if(is_node_type(cls_node, "Attribute"))
  {
    // `mod.C`, `typing.Sequence`, `collections.abc.Sequence`, `numbers.Real`
    const std::string attr = json_string(json_member(cls_node, "attr"));
    const jsont &base = json_member(cls_node, "value");
    std::string base_path;
    if(is_node_type(base, "Name"))
      base_path = json_string(json_member(base, "id"));
    else if(
      is_node_type(base, "Attribute") &&
      is_node_type(json_member(base, "value"), "Name"))
      base_path = json_string(json_member(json_member(base, "value"), "id")) +
                  "." + json_string(json_member(base, "attr"));
    if(
      base_path == "typing" || base_path == "collections.abc" ||
      base_path == "numbers")
      builtin_name = attr;
    else if(imported_modules.count(base_path) > 0 && class_types.count(attr))
      class_name = attr;
    else
      return unknown();
  }
  else if(
    is_node_type(cls_node, "Call") &&
    is_node_type(json_member(cls_node, "func"), "Name") &&
    json_string(json_member(json_member(cls_node, "func"), "id")) == "type")
  {
    const jsont &targs = json_member(cls_node, "args");
    if(
      targs.is_array() && as_array(targs).size() == 1 &&
      is_node_type(*as_array(targs).begin(), "Constant") &&
      json_member(*as_array(targs).begin(), "value").is_null())
      builtin_name = "NoneType";
    else
      return unknown();
  }
  else
    return unknown();
  if(
    builtin_name == "Any" || builtin_name == "Optional" ||
    builtin_name == "Union")
  {
    // isinstance(v, typing.Any) raises TypeError
    pending_checks.push_back(raise_if(true_exprt{}, "TypeError"));
    return false_exprt{};
  }

  // isinstance(<a class>, C): the first argument is a class object, an
  // instance of type (and of object); of no other class the model has.
  if(is_node_type(first_arg, "Name"))
  {
    const std::string nm = json_string(json_member(first_arg, "id"));
    static const std::set<std::string> type_names = {
      "int",
      "float",
      "bool",
      "str",
      "list",
      "tuple",
      "dict",
      "set",
      "frozenset",
      "bytes",
      "bytearray",
      "object",
      "type",
      "complex",
      "Exception",
      "BaseException"};
    const bool is_class_object =
      (type_names.count(nm) > 0 || class_types.count(nm) > 0 ||
       name_holds_type_binding.count(irep_idt{qualify_name(nm)}) > 0) &&
      !is_python_value_type(obj.type());
    if(is_class_object)
    {
      if(
        builtin_name == "type" || builtin_name == "object" ||
        builtin_name == "Type" || builtin_name == "Hashable" ||
        builtin_name == "Callable")
        return true_exprt{};
      return false_exprt{};
    }
  }
  if(builtin_name == "type" || builtin_name == "Type")
    return unknown();

  // The classes C names among the model's classes: C and its subclasses.
  // For a built-in C, the classes deriving from it (class Counter(dict)).
  const std::string base_of_interest =
    class_name.empty() ? builtin_name : class_name;
  std::set<std::string> matching;
  for(const auto &[cand, cand_bases] : class_bases)
  {
    std::vector<std::string> queue{cand};
    std::set<std::string> seen;
    while(!queue.empty())
    {
      const std::string c = queue.back();
      queue.pop_back();
      if(!seen.insert(c).second)
        continue;
      // a base named by an ABC import is that ABC
      const auto ai = abc_imports.find(c);
      if(
        c == base_of_interest ||
        (class_name.empty() && ai != abc_imports.end() &&
         abc_subclass(ai->second, base_of_interest)))
      {
        matching.insert(cand);
        break;
      }
      auto bi = class_bases.find(c);
      if(bi != class_bases.end())
        for(const auto &b : bi->second)
          queue.push_back(b);
    }
  }
  if(!class_name.empty())
    matching.insert(class_name);

  // Is an instance of class \p cls one of the abstract base class
  // `builtin_name`? By a built-in base (class Counter(dict) is a Mapping),
  // by the methods its class defines for the ABCs with a subclass hook
  // (Iterable: __iter__, ...), else only by deriving from it (in
  // `matching`) or by ABC.register, which the model does not follow.
  auto instance_of_abc = [&](const std::string &cls) -> exprt
  {
    static const std::map<std::string, value_kindt> builtin_kinds = {
      {"bool", value_kindt::BOOL},
      {"int", value_kindt::INT},
      {"float", value_kindt::FLOAT},
      {"complex", value_kindt::COMPLEX},
      {"str", value_kindt::STR},
      {"bytes", value_kindt::BYTES},
      {"list", value_kindt::LIST},
      {"tuple", value_kindt::TUPLE},
      {"dict", value_kindt::DICT},
      {"set", value_kindt::SET}};
    std::vector<std::string> mro{cls};
    {
      auto mi = class_mro.find(cls);
      if(mi != class_mro.end() && !mi->second.empty())
        mro = mi->second;
    }
    for(const auto &c : mro)
    {
      auto bk = builtin_kinds.find(c);
      if(bk != builtin_kinds.end())
        if(auto b = builtin_isinstance(bk->second, builtin_name); b && *b)
          return true_exprt{};
    }
    static const std::map<std::string, std::vector<std::string>> hooks = {
      {"Iterable", {"__iter__"}},
      {"Sized", {"__len__"}},
      {"Container", {"__contains__"}},
      {"Callable", {"__call__"}},
      {"Collection", {"__len__", "__iter__", "__contains__"}},
      {"Reversible", {"__reversed__", "__iter__"}},
      {"Iterator", {"__iter__", "__next__"}}};
    auto h = hooks.find(builtin_name);
    if(h == hooks.end())
      return program_registers_abcs ? unknown() : false_exprt{};
    // The methods of the class's MRO (user and model classes; a built-in
    // base's methods are covered above).
    bool all = true;
    for(const auto &m : h->second)
    {
      bool found = false;
      for(const auto &c : mro)
        if(symbol_table.lookup(irep_idt{"python::" + c + "::" + m}) != nullptr)
          found = true;
      all = all && found;
    }
    if(all)
      return true_exprt{};
    return program_registers_abcs ? unknown() : false_exprt{};
  };
  // An instance of class \p cls (statically known)
  auto instance_of = [&](const std::string &cls) -> exprt
  {
    if(builtin_name == "object" || matching.count(cls) > 0)
      return true_exprt{};
    if(builtin_name == "Hashable")
      return unknown(); // __hash__ may be None (an __eq__ without __hash__)
    if(!builtin_name.empty() && is_abstract_class_name(builtin_name))
      return instance_of_abc(cls);
    return false_exprt{};
  };
  // A value of built-in kind \p k
  auto of_kind = [&](value_kindt k) -> exprt
  {
    if(!class_name.empty())
      return false_exprt{}; // a user's class: no built-in value is one
    if(auto b = builtin_isinstance(k, builtin_name))
      return *b ? static_cast<exprt>(true_exprt{})
                : static_cast<exprt>(false_exprt{});
    return unknown();
  };

  // A runtime-typed value: by its tag.
  if(is_python_value_type(obj.type()))
  {
    using T = python_type_tagt;
    using K = value_kindt;
    static const std::vector<std::pair<T, K>> kinds = {
      {T::NONE, K::NONE},
      {T::BOOL, K::BOOL},
      {T::INT, K::INT},
      {T::FLOAT, K::FLOAT},
      {T::COMPLEX, K::COMPLEX},
      {T::STR, K::STR},
      {T::LIST, K::LIST},
      {T::TUPLE, K::TUPLE},
      {T::DICT, K::DICT},
      {T::SET, K::SET},
      {T::CLOSURE, K::FUNC}};
    exprt result = false_exprt{};
    for(const auto &[tag, kind] : kinds)
    {
      exprt m = of_kind(kind);
      if(m.is_false())
        continue;
      exprt is = python_value_is(obj, tag);
      result = disjoin(result, m.is_true() ? is : and_exprt{is, m});
    }
    // A class instance: its __class_tag (at offset 0 of every class struct).
    exprt cls_test;
    if(builtin_name == "object")
      cls_test = true_exprt{};
    else
    {
      exprt class_ptr = python_value_class_ptr(obj);
      pointer_typet i32_ptr{signedbv_typet{32}, 64};
      dereference_exprt class_tag{
        typecast_exprt{class_ptr, i32_ptr}, signedbv_typet{32}};
      cls_test = false_exprt{};
      for(const auto &m : matching)
      {
        auto ti = class_tag_ids.find(m);
        if(ti != class_tag_ids.end())
          cls_test = disjoin(
            cls_test,
            equal_exprt{
              class_tag, from_integer(ti->second, signedbv_typet{32})});
      }
      if(
        !builtin_name.empty() && is_abstract_class_name(builtin_name) &&
        builtin_name != "type")
      {
        // each class with a tag: its instances by instance_of
        for(const auto &[cname, tid] : class_tag_ids)
        {
          if(matching.count(cname) > 0)
            continue;
          exprt m = instance_of(cname);
          if(m.is_false())
            continue;
          exprt eq =
            equal_exprt{class_tag, from_integer(tid, signedbv_typet{32})};
          cls_test = disjoin(cls_test, m.is_true() ? eq : and_exprt{eq, m});
        }
      }
    }
    if(!cls_test.is_false())
      result = disjoin(
        result,
        cls_test.is_true() ? static_cast<exprt>(python_value_is(obj, T::CLASS))
                           : static_cast<exprt>(and_exprt{
                               python_value_is(obj, T::CLASS), cls_test}));
    return result;
  }

  // A statically typed value.
  typet t = obj.type();
  if(t.id() == ID_struct_tag)
  {
    const symbolt *ts =
      symbol_table.lookup(to_struct_tag_type(t).get_identifier());
    if(ts != nullptr)
      t = ts->type;
  }
  if(t.id() == ID_struct)
  {
    const std::string tag = id2string(to_struct_type(t).get_tag());
    if(tag.rfind("python_class_", 0) == 0)
      return instance_of(tag.substr(13));
  }
  if(t.id() == ID_signedbv || t.id() == ID_integer)
    return of_kind(value_kindt::INT);
  if(t.id() == ID_bool)
    return of_kind(value_kindt::BOOL);
  if(t.id() == ID_floatbv)
    return of_kind(value_kindt::FLOAT);
  if(t.id() == ID_code)
    return of_kind(value_kindt::FUNC);
  if(is_python_string_type(obj.type()))
  {
    // A typed str slot may hold None as its {0, NULL} marker
    // (coerce_to_typed_slot): isinstance agrees with `is None`.
    const exprt is_none = equal_exprt{
      member_exprt{obj, "data", pointer_typet{unsignedbv_typet{8}, 64}},
      null_pointer_exprt{pointer_typet{unsignedbv_typet{8}, 64}}};
    exprt as_str = of_kind(value_kindt::STR);
    exprt as_none = of_kind(value_kindt::NONE);
    if(as_str == as_none)
      return as_str;
    return if_exprt{is_none, as_none, as_str};
  }
  if(is_python_list_type(obj.type()))
  {
    const typet &et =
      to_array_type(to_struct_type(t).get_component("data").type())
        .element_type();
    const bool bytes =
      et.id() == ID_unsignedbv && to_unsignedbv_type(et).get_width() == 8;
    // (a set of elements that are not small ints is held in a list)
    const std::string ck = container_kind_through_pointer(obj);
    if(ck == "tuple")
      return of_kind(value_kindt::TUPLE);
    if(ck == "set" || ck == "frozenset")
      return of_kind(ck == "set" ? value_kindt::SET : value_kindt::FROZENSET);
    return of_kind(bytes ? value_kindt::BYTES : value_kindt::LIST);
  }
  if(is_python_tuple_type(obj.type()))
    return of_kind(value_kindt::TUPLE);
  if(is_python_dict_type(obj.type()))
    return of_kind(value_kindt::DICT);
  if(is_python_set_type(obj.type()))
    return of_kind(
      container_kind_through_pointer(obj) == "frozenset"
        ? value_kindt::FROZENSET
        : value_kindt::SET);
  if(t.id() == ID_struct && to_struct_type(t).get_tag() == "python_complex")
    return of_kind(value_kindt::COMPLEX);
  return unknown();
}

exprt python_convertert::dict_keys_list(
  const exprt &arg,
  const source_locationt &loc)
{
  // PLR 3.2 (mappings): iterating a dict yields its keys, in insertion
  // order.
  const auto &dict_st = to_struct_type(arg.type());
  const auto &keys_t = to_array_type(dict_st.components()[1].type());
  const typet elem_t = python_dict_logical_key_type(keys_t.element_type());
  member_exprt dlen{arg, "length", signedbv_typet{64}};
  member_exprt dkeys{arg, "keys", keys_t};
  struct_typet list_type = python_list_type(elem_t);
  const typet stored_t =
    to_array_type(list_type.components()[1].type()).element_type();
  const array_typet data_t = to_array_type(list_type.components()[1].type());
  exprt::operandst elems;
  const std::size_t cap = PYTHON_MAX_LIST_LENGTH;
  if(!python_smt_containers_flag())
    emit_scan_bound_guard(dlen, loc);
  for(std::size_t i = 0; i < cap; i++)
  {
    exprt idx = from_integer(i, signedbv_typet{64});
    exprt in_range = binary_relation_exprt{idx, ID_lt, dlen};
    exprt key = python_dict_unbox_key(index_exprt{dkeys, idx});
    if(key.type() != stored_t)
      key = coerce_element(key, stored_t);
    elems.push_back(if_exprt{in_range, key, safe_zero(stored_t)});
  }
  return struct_exprt{
    {dlen, build_list_data(std::move(elems), data_t)}, list_type};
}
