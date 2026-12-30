/// Python to GOTO converter — IfExp (PLR §6.13),
/// Subscript (PLR §6.2.4), Tuple/List display
/// (PLR §6.2.5), Attribute (PLR §6.2.3), Dict display
/// (PLR §6.2.7) implementation.
///
/// Extracted from python_converter.cpp to reduce the main file size.
/// All logic and class-member state remains unchanged — this file is
/// a pure source-split.

#include <util/arith_tools.h>
#include <util/bitvector_types.h>
#include <util/c_types.h>
#include <util/expr_util.h>
#include <util/floatbv_expr.h>
#include <util/ieee_float.h>
#include <util/json.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/std_types.h>
#include <util/symbol.h>
#include <util/unicode.h>

#include "python_converter.h"
#include "python_converter_helpers.h"
#include "python_types.h"
#include "python_value_type.h"

#include <cmath>

// True if `e` is safe to substitute at a program point later than where it was
// tracked: it must be invariant. A value that embeds a MUTABLE program variable
// (a reassignable lvalue — a local, a per-execution boxed-leaf materialisation
// pointer, etc.) is unsafe, because re-evaluating it at the later read observes
// the variable's CURRENT value, not its value when the dict was built (the
// dict-literal const-fold aliasing class: `n=1; d={"k":n}; n=2; d["k"]` and the
// boxed-leaf cases). Read-only constants and string-literal globals are safe.
bool python_convertert::value_is_const_foldable(const exprt &e) const
{
  if(e.id() == ID_symbol)
  {
    const symbolt *s = symbol_table.lookup(to_symbol_expr(e).get_identifier());
    if(s == nullptr)
      return false; // unknown symbol — be conservative
    // A reassignable program variable is unsafe; a read-only (const) symbol or
    // a string-literal/static-const global is safe.
    if(s->is_lvalue && !s->type.get_bool(ID_C_constant))
      return false;
  }
  for(const auto &op : e.operands())
    if(!value_is_const_foldable(op))
      return false;
  return true;
}

// Guard pending checks appended since `from` by `guard`.
void python_convertert::guard_pending_checks(
  std::size_t from,
  const exprt &guard)
{
  if(pending_checks.size() <= from)
    return;
  code_blockt block;
  for(std::size_t i = from; i < pending_checks.size(); ++i)
    block.add(std::move(pending_checks[i]));
  pending_checks.erase(pending_checks.begin() + from, pending_checks.end());
  pending_checks.push_back(code_ifthenelset{guard, std::move(block)});
}

// Emit a guarded Python exception into pending_checks.
void python_convertert::emit_conditional_exception(
  const exprt &cond,
  const char *exc_type)
{
  codet code = raise_if(cond, exc_type);
  if(code.get_statement() != ID_skip)
    pending_checks.push_back(std::move(code));
}

void python_convertert::check_method_arity(
  const std::map<std::string, std::pair<std::size_t, std::size_t>> &arity,
  const std::string &method,
  const jsont &expr,
  const jsont &args)
{
  const auto a = arity.find(method);
  if(a == arity.end() || !args.is_array())
    return;
  for(const auto &x : as_array(args))
    if(is_node_type(x, "Starred"))
      return;
  const jsont &kws = json_member(expr, "keywords");
  const bool keywords = kws.is_array() && !as_array(kws).empty();
  const std::size_t n = as_array(args).size();
  if(n > a->second.second || (!keywords && n < a->second.first))
    emit_conditional_exception(true_exprt{}, "TypeError");
}

codet python_convertert::raise_if(const exprt &cond, const char *exc_type)
{
  const symbolt *exc_sym = symbol_table.lookup("python::__exception_active");
  if(exc_sym == nullptr)
    return code_skipt{};
  code_blockt body;
  body.add(code_frontend_assignt{exc_sym->symbol_expr(), true_exprt{}});
  const symbolt *exc_type_sym = symbol_table.lookup("python::__exception_type");
  if(exc_type_sym != nullptr)
    body.add(code_frontend_assignt{
      exc_type_sym->symbol_expr(),
      from_integer(exception_type_hash(exc_type), exc_type_sym->type)});
  // PLR 7.8: a built-in exception raised by an operation has no __cause__.
  if(const symbolt *cause = symbol_table.lookup("python::__exception_cause"))
    body.add(code_frontend_assignt{
      cause->symbol_expr(), from_integer(0, cause->type)});
  // PLR §8.3: the FIRST exception raised on a path wins. If an exception is
  // already active (e.g. from evaluating a sub-expression -- `xs.index(xs[4])`
  // where `xs[4]` raised IndexError), a later conditional exception (index()'s
  // not-found ValueError) must NOT overwrite it, or a `try/except ValueError`
  // would wrongly catch the IndexError (a false proof). Guard the raise with
  // `not __exception_active` so only the first exception sets active + type.
  return code_ifthenelset{
    and_exprt{cond, not_exprt{exc_sym->symbol_expr()}}, std::move(body)};
}

// Validate a dunder's return-type contract (PLR §3.3). See the header.
bool python_convertert::dunder_return_type_violation(
  const symbolt *dunder_sym,
  const char *kind)
{
  if(dunder_sym == nullptr || dunder_sym->type.id() != ID_code)
    return false;
  const typet &ret = to_code_type(dunder_sym->type).return_type();
  // Any / unannotated-inferred-as-Any: cannot prove a violation.
  if(is_python_value_type(ret))
    return false;
  const irep_idt id = ret.id();
  bool ok = false;
  if(std::string{kind} == "int")
    ok = id == ID_signedbv || id == ID_unsignedbv || id == ID_c_bool ||
         id == ID_bool;
  else if(std::string{kind} == "str")
    ok = is_python_string_type(ret);
  if(!ok)
  {
    emit_conditional_exception(true_exprt{}, "TypeError");
    return true;
  }
  return false;
}

// Opt-in (--python-raising-ops-check) modeling of an operation that
// CAN raise `exc_type` at runtime but whose success the frontend
// cannot prove (int()/float() of a non-constant string, os.* file
// ops, re with a non-str pattern, ...). Emits a nondet-guarded
// exception so the uncaught-exception / except path is explored.
// No-op unless the flag is set — the default models the op as
// silently succeeding (precision-favoring), so the ESBMC sweep is
// unaffected by default.
void python_convertert::emit_may_raise(const char *exc_type)
{
  if(!python_raising_ops_check)
    return;
  emit_conditional_exception(
    side_effect_expr_nondett{bool_typet{}, source_locationt{}}, exc_type);
}

// Shared call-site signature validation (PLR §8.7).

// PLR §8.7: the number of positional slots a `*`-unpacked call argument fills,
// when statically known — a list/tuple *literal* with no nested spread. Returns
// std::nullopt for anything whose length can't be proven (a Name, a call
// result, a nested spread), so the caller conservatively skips the arity check
// (no false positive).
std::optional<std::size_t>
python_convertert::static_unpack_length(const jsont &starred_value) const
{
  if(
    is_node_type(starred_value, "List") || is_node_type(starred_value, "Tuple"))
  {
    const jsont &elts = json_member(starred_value, "elts");
    if(elts.is_array())
    {
      for(const auto &e : as_array(elts))
        if(is_node_type(e, "Starred"))
          return std::nullopt; // nested spread — length not statically known
      return as_array(elts).size();
    }
  }
  return std::nullopt;
}

void python_convertert::validate_call_signature(
  const irep_idt &func_key,
  const jsont &expr,
  const jsont &args,
  std::size_t implicit_self)
{
  if(!function_signature_checkable.count(func_key))
    return;
  // Too many positional arguments (no *args, no *-unpacking we
  // cannot count statically).
  if(!function_vararg_index.count(func_key))
  {
    bool starred = false;
    std::size_t n_pos = implicit_self;
    if(args.is_array())
      for(const auto &a : as_array(args))
      {
        if(is_node_type(a, "Starred"))
        {
          // Fold a statically-known *-unpack length (list/tuple literal) into
          // the positional count; bail only when the length is unknown.
          auto len = static_unpack_length(json_member(a, "value"));
          if(len.has_value())
            n_pos += *len;
          else
          {
            starred = true;
            break;
          }
        }
        else
          ++n_pos;
      }
    if(!starred)
    {
      auto mp = function_max_positional.find(func_key);
      if(mp != function_max_positional.end() && n_pos > mp->second)
      {
        emit_conditional_exception(true_exprt{}, "TypeError");
        return;
      }
    }
  }
  // Unexpected keyword argument (no **kwargs). Match supplied
  // keyword names against the callee's parameter base names.
  if(!function_has_kwargs.count(func_key))
  {
    const symbolt *fs = symbol_table.lookup(func_key);
    if(fs == nullptr || fs->type.id() != ID_code)
      return;
    const auto &params = to_code_type(fs->type).parameters();
    const jsont &kws = json_member(expr, "keywords");
    if(kws.is_array())
      for(const auto &kw : as_array(kws))
      {
        const jsont &an = json_member(kw, "arg");
        if(an.is_null())
          continue; // **spread — cannot enumerate
        std::string kn = json_string(an);
        // PLR §8.7: a positional-only parameter (declared before `/`) passed
        // by keyword is a TypeError -- it cannot bind by name, and (this block
        // only runs when the callee has no **kwargs) there is nothing to
        // absorb it. e.g. `def f(x, /, y): ...; f(x=1, y=2)`.
        auto po = function_posonly_params.find(func_key);
        if(po != function_posonly_params.end() && po->second.count(kn) > 0)
        {
          emit_conditional_exception(true_exprt{}, "TypeError");
          return;
        }
        bool matched = false;
        for(const auto &p : params)
          if(id2string(p.get_base_name()) == kn)
          {
            matched = true;
            break;
          }
        if(!matched)
        {
          emit_conditional_exception(true_exprt{}, "TypeError");
          return;
        }
      }
  }

  // PLR §8.7: missing required positional argument, and "multiple
  // values for argument" (a param bound both by position and by
  // keyword). Bail on *args-spread / **kwargs-spread that cannot be
  // counted statically. (A vararg callee binds its named positional
  // parameters the same way: the extra positionals go to *args.)
  {
    auto rp = function_required_positional.find(func_key);
    const symbolt *fs = symbol_table.lookup(func_key);
    if(
      rp != function_required_positional.end() && fs != nullptr &&
      fs->type.id() == ID_code)
    {
      const auto &params = to_code_type(fs->type).parameters();
      const std::size_t max_pos = function_max_positional[func_key];
      std::size_t n_pos = implicit_self;
      bool starred = false;
      if(args.is_array())
        for(const auto &a : as_array(args))
        {
          if(is_node_type(a, "Starred"))
          {
            auto len = static_unpack_length(json_member(a, "value"));
            if(len.has_value())
              n_pos += *len;
            else
            {
              starred = true;
              break;
            }
          }
          else
            ++n_pos;
        }
      std::set<std::string> kw_names;
      bool kw_spread = false;
      const jsont &kws = json_member(expr, "keywords");
      if(kws.is_array())
        for(const auto &kw : as_array(kws))
        {
          const jsont &an = json_member(kw, "arg");
          if(an.is_null())
          {
            // (`**{"a": 1}`, a display of str constants: its keys)
            const jsont &dv = json_member(kw, "value");
            bool known = is_node_type(dv, "Dict");
            if(known)
              for(const auto &k : as_array(json_member(dv, "keys")))
                known = known && is_node_type(k, "Constant") &&
                        json_member(k, "value").is_string();
            if(!known)
            {
              kw_spread = true;
              break;
            }
            for(const auto &k : as_array(json_member(dv, "keys")))
            {
              const std::string kn = json_member(k, "value").value;
              // (a positional-only parameter cannot be bound by name)
              auto po = function_posonly_params.find(func_key);
              if(
                po != function_posonly_params.end() &&
                po->second.count(kn) > 0 &&
                !function_has_kwargs.count(func_key))
              {
                emit_conditional_exception(true_exprt{}, "TypeError");
                return;
              }
              kw_names.insert(kn);
            }
            continue;
          }
          kw_names.insert(json_string(an));
        }
      if(!starred && !kw_spread)
      {
        auto pname = [&](std::size_t i) -> std::string
        {
          return i < params.size() ? id2string(params[i].get_base_name())
                                   : std::string{};
        };
        // Multiple values: a param bound by position is also named by
        // a keyword.
        for(std::size_t i = 0; i < n_pos && i < max_pos; ++i)
          if(kw_names.count(pname(i)))
          {
            emit_conditional_exception(true_exprt{}, "TypeError");
            return;
          }
        // Missing required: a required positional-or-keyword param is
        // bound neither by position nor by keyword.
        for(std::size_t i = 0; i < rp->second && i < max_pos; ++i)
          if(i >= n_pos && kw_names.count(pname(i)) == 0)
          {
            emit_conditional_exception(true_exprt{}, "TypeError");
            return;
          }
        // Missing required keyword-only argument (no default, not
        // supplied by keyword).
        auto rk = function_required_kwonly.find(func_key);
        if(rk != function_required_kwonly.end())
          for(const std::string &kn : rk->second)
            if(kw_names.count(kn) == 0)
            {
              emit_conditional_exception(true_exprt{}, "TypeError");
              return;
            }
      }
    }
  }
}

// PLR §6.13: Conditional expressions
// "x if C else y — first C is evaluated; if true, x is evaluated; else y."
exprt python_convertert::convert_if_exp(const jsont &expr)
{
  exprt test = convert_expression(json_member(expr, "test"));
  if(test.is_nil())
    return nil_exprt{};
  if(test.type() != bool_typet{})
    test = safe_typecast(test, bool_typet{});
  // The test is evaluated once, before the branch: the branch may change
  // what it reads (`s.pop() if s else "-"` emptied s, so the value read
  // "-").
  if(!test.is_constant() && test.id() != ID_symbol)
  {
    static unsigned if_exp_ctr = 0;
    const std::string name = "__if_test_" + std::to_string(if_exp_ctr++);
    const irep_idt id{qualify_name(name)};
    if(symbol_table.lookup(id) == nullptr)
    {
      symbolt t{id, bool_typet{}, "python"};
      t.base_name = name;
      t.is_lvalue = true;
      t.is_state_var = true;
      t.is_static_lifetime = current_function.empty();
      symbol_table.add(t);
    }
    const symbol_exprt t = symbol_table.lookup_ref(id).symbol_expr();
    pending_checks.push_back(code_frontend_assignt{t, test});
    test = t;
  }

  // PLR §6.13: only the selected branch is evaluated, so a
  // may-raise sub-expression in a branch must fire its check
  // only when that branch is taken. Guard each branch's pending
  // checks by the same condition the value is selected on.
  std::size_t before_body = pending_checks.size();
  exprt body = convert_expression(json_member(expr, "body"));
  guard_pending_checks(before_body, test);
  std::size_t before_orelse = pending_checks.size();
  exprt orelse = convert_expression(json_member(expr, "orelse"));
  guard_pending_checks(before_orelse, not_exprt{test});

  if(body.is_nil() || orelse.is_nil())
    return nil_exprt{};

  // PLR §6.13: if branch types differ, the conditional's type
  // is the union of both: each branch is wrapped in the tagged union
  // (python_value). This includes numeric mismatches (int vs float,
  // bool vs int): PLR 3.2 int, float and bool are distinct types, and
  // converting one branch to the other's type truncated a float
  // (`1 if c else 2.5` was 2) or lost a bool. Two integer
  // representations (signedbv vs integer) of the same int are
  // converted.
  if(body.type() != orelse.type())
  {
    auto category = [](const typet &t) -> int
    {
      // Numeric category (int / float / bool) — typecast-OK.
      if(
        t.id() == ID_signedbv || t.id() == ID_floatbv || t.id() == ID_bool ||
        t.id() == ID_unsignedbv || t.id() == ID_integer)
        return 0;
      if(is_python_string_type(t))
        return 1;
      if(is_python_list_type(t))
        return 2;
      if(is_python_dict_type(t))
        return 3;
      if(is_python_value_type(t))
        return 4;
      if(is_python_tuple_type(t))
        return 5;
      if(is_python_set_type(t))
        return 6;
      // Class-instance struct (and any other named struct, e.g. complex):
      // a distinct non-numeric category so a class-vs-None (or class-vs-other)
      // conditional wraps into the tagged union and preserves None, rather
      // than safe_typecast'ing None to the class type and erasing it (PLR
      // §3.2 / §6.13 -- a false-proof vector via dead None-guard code).
      if(t.id() == ID_struct || t.id() == ID_struct_tag)
        return 7;
      return -1;
    };
    int bcat = category(body.type());
    int ocat = category(orelse.type());
    // Wrap when both sides are categorisable AND they're in
    // different categories AND at least one is non-numeric
    // (a str/list/dict/python_value). Pure numeric mismatches
    // continue to typecast.
    auto numeric_kind = [](const typet &t) -> int
    {
      if(t.id() == ID_floatbv)
        return 1;
      if(t.id() == ID_bool)
        return 2;
      return 0; // signedbv, unsignedbv, integer: int
    };
    bool different_categories =
      bcat >= 0 && ocat >= 0 && bcat != ocat && (bcat != 0 || ocat != 0);
    if(
      bcat == 0 && ocat == 0 &&
      numeric_kind(body.type()) != numeric_kind(orelse.type()))
      different_categories = true;
    if(different_categories)
    {
      body = wrap_value(body);
      orelse = wrap_value(orelse);
    }
    else
      orelse = safe_typecast(orelse, body.type());
  }

  // PLR §6.13: if safe_typecast could not unify the branches
  // (e.g. list vs int), a raw if_exprt would violate CBMC's
  // goto_symex_state invariant that both branches share a
  // single type. Return a nondet of body.type() so the symex
  // graph stays well-typed; the caller's reasoning continues
  // with an over-approximation (sound — both branches are
  // possible at runtime in Python).
  if(body.type() != orelse.type())
  {
    log_overapprox("IfExp branches have incompatible types — returning nondet");
    return side_effect_expr_nondett{body.type(), get_location(expr)};
  }

  return if_exprt{test, body, orelse};
}

// PLR §6.3.2: Subscriptions
// "The primary must evaluate to an object that supports subscription."
exprt python_convertert::convert_subscript(const jsont &expr)
{
  // PLR: e.args[i], the constructor's i-th argument.
  if(auto args = exception_args_node(json_member(expr, "value")))
    return convert_subscript_of(expr, *args);

  // SPIKE structure-of-arrays: `a['f']` where `a` is a bound SoA ROW
  // (an INDEX into per-field parallel arrays -- see soa_row_bindings)
  // resolves to `f_data[a]`: a pure array select, no box, no deref,
  // and NO KeyError obligation -- the field is DECLARED on the
  // TypedDict, so every row has it (PEP 589 / stdtypes mapping lookup: only ABSENT keys
  // raise; an SoA list only exists for all-required TypedDicts).
  // An unknown field name falls through to the generic path (which
  // will loudly reject the row's index type -- the escape gate).
  // NESTED row binding (recursive SoA): `n['g']` where n is bound
  // to an inner row of a flattened List[InnerTD] field resolves to
  // owner.<f>_<g>_data[outer][n] -- a pure double select.
  {
    const jsont &val_n = json_member(expr, "value");
    const jsont &sl_n = json_member(expr, "slice");
    if(
      is_node_type(val_n, "Name") && !soa_nested_row_bindings.empty() &&
      is_node_type(sl_n, "Constant") && json_member(sl_n, "value").is_string())
    {
      const irep_idt vid{qualify_name(json_string(json_member(val_n, "id")))};
      auto nb = soa_nested_row_bindings.find(vid);
      if(nb != soa_nested_row_bindings.end())
      {
        const std::string g = json_member(sl_n, "value").value;
        const auto &ost = to_struct_type(nb->second.owner.type());
        const std::string comp = nb->second.field + "_" + g + "_data";
        if(ost.has_component(comp))
        {
          const symbolt *vs = symbol_table.lookup(vid);
          if(vs != nullptr)
          {
            exprt mat = member_exprt{
              nb->second.owner, comp, ost.get_component(comp).type()};
            exprt inner = index_exprt{std::move(mat), nb->second.outer_row};
            exprt sel = index_exprt{std::move(inner), vs->symbol_expr()};
            if(is_python_string_handle_type(sel.type()))
              return string_handle_to_string(sel);
            return sel;
          }
        }
      }
    }
  }
  {
    const jsont &val_n = json_member(expr, "value");
    if(is_node_type(val_n, "Name") && !soa_row_bindings.empty())
    {
      const irep_idt vid{qualify_name(json_string(json_member(val_n, "id")))};
      auto rb = soa_row_bindings.find(vid);
      if(rb != soa_row_bindings.end())
      {
        const jsont &sl = json_member(expr, "slice");
        if(is_node_type(sl, "Constant"))
        {
          const jsont &sv = json_member(sl, "value");
          if(sv.is_string())
          {
            exprt fd = soa_field_data(rb->second, sv.value);
            if(fd.is_not_nil())
            {
              const symbolt *vs = symbol_table.lookup(vid);
              if(vs != nullptr)
              {
                // PEP 589 optional field: emit the presence-guarded
                // KeyError obligation. Inside a comprehension the
                // pending check makes the body IMPURE, so the
                // closed-form gate rejects and the loud fallback
                // applies -- sound; the exact treatment (checks at
                // the representative) is recorded follow-up.
                const auto &ost = to_struct_type(rb->second.type());
                const std::string pcomp2 = sv.value + "_present";
                if(ost.has_component(pcomp2))
                {
                  member_exprt parr2{
                    rb->second, pcomp2, ost.get_component(pcomp2).type()};
                  emit_conditional_exception(
                    not_exprt{index_exprt{parr2, vs->symbol_expr()}},
                    "KeyError");
                }
                exprt sel = index_exprt{fd, vs->symbol_expr()};
                // Handle-typed slots read back as strings.
                if(is_python_string_handle_type(sel.type()))
                  return string_handle_to_string(sel);
                return sel;
              }
            }
          }
        }
      }
    }
  }
  // Nested list-field ELEMENT read: xs[i]['f'][j] (and the
  // row-view form r['f'][j]) over a per-field MATRIX resolves to
  // f_data[<row>][j], with the row IndexError from the inner
  // read's emission and the ELEMENT IndexError against the
  // per-row length f_len[<row>] (PLR 6.3.2; negative j counts
  // from the inner end).
  if(python_smt_containers_flag())
  {
    const jsont &inner_n = json_member(expr, "value");
    if(is_node_type(inner_n, "Subscript"))
    {
      const jsont &isl = json_member(inner_n, "slice");
      if(is_node_type(isl, "Constant") && json_member(isl, "value").is_string())
      {
        const std::string fld = json_member(isl, "value").value;
        const jsont &ibase = json_member(inner_n, "value");
        exprt soa_v = nil_exprt{};
        exprt row = nil_exprt{};
        const typet len_t = signedbv_typet{64};
        if(is_node_type(ibase, "Name"))
        {
          const irep_idt vid{
            qualify_name(json_string(json_member(ibase, "id")))};
          auto rb = soa_row_bindings.find(vid);
          const symbolt *vs = symbol_table.lookup(vid);
          if(rb != soa_row_bindings.end() && vs != nullptr)
          {
            soa_v = rb->second;
            row = vs->symbol_expr();
          }
          else if(vs != nullptr && is_soa_list_type(vs->type))
          {
            // xs['f'][j] is not a row shape; fall through.
          }
        }
        else if(
          is_node_type(ibase, "Subscript") &&
          is_node_type(json_member(ibase, "value"), "Name"))
        {
          const irep_idt bid{qualify_name(
            json_string(json_member(json_member(ibase, "value"), "id")))};
          const symbolt *bs = symbol_table.lookup(bid);
          if(bs != nullptr && is_soa_list_type(bs->type))
          {
            exprt ridx = convert_expression(json_member(ibase, "slice"));
            if(!ridx.is_nil())
            {
              if(ridx.type() != len_t)
                ridx = safe_typecast(std::move(ridx), len_t);
              member_exprt blen{bs->symbol_expr(), "length", len_t};
              if_exprt nridx{
                binary_relation_exprt{ridx, ID_lt, from_integer(0, len_t)},
                plus_exprt{ridx, blen},
                ridx};
              emit_conditional_exception(
                not_exprt{and_exprt{
                  binary_relation_exprt{from_integer(0, len_t), ID_le, nridx},
                  binary_relation_exprt{nridx, ID_lt, blen}}},
                "IndexError");
              soa_v = bs->symbol_expr();
              row = std::move(nridx);
            }
          }
        }
        if(soa_v.is_not_nil() && row.is_not_nil())
        {
          const auto &sst = to_struct_type(soa_v.type());
          const std::string dcomp = fld + "_data";
          const std::string lcomp = fld + "_len";
          if(
            sst.has_component(dcomp) && sst.has_component(lcomp) &&
            to_array_type(sst.get_component(dcomp).type())
                .element_type()
                .id() == ID_array)
          {
            exprt j = convert_expression(json_member(expr, "slice"));
            if(!j.is_nil())
            {
              if(j.type() != len_t)
                j = safe_typecast(std::move(j), len_t);
              exprt ilen = index_exprt{
                member_exprt{soa_v, lcomp, sst.get_component(lcomp).type()},
                row};
              if_exprt nj{
                binary_relation_exprt{j, ID_lt, from_integer(0, len_t)},
                plus_exprt{j, ilen},
                j};
              emit_conditional_exception(
                not_exprt{and_exprt{
                  binary_relation_exprt{from_integer(0, len_t), ID_le, nj},
                  binary_relation_exprt{nj, ID_lt, ilen}}},
                "IndexError");
              exprt inner_arr = index_exprt{
                member_exprt{soa_v, dcomp, sst.get_component(dcomp).type()},
                row};
              exprt sel = index_exprt{std::move(inner_arr), std::move(nj)};
              if(is_python_string_handle_type(sel.type()))
                return string_handle_to_string(sel);
              return sel;
            }
          }
        }
      }
    }
  }
  // SPIKE structure-of-arrays row views. The SAFE consumers of a
  // row xs[i] are (a) the chained field read xs[i]['f'] -- resolved
  // here to f_data[i] directly, (b) the Name binding r = xs[i]
  // (intercepted at the assign converters). Any OTHER use of xs[i]
  // would leak the row's INDEX as a value (the demonstrated pun
  // false-proof class), so it rejects fail-closed below after the
  // value converts to an SoA type.
  {
    const jsont &val_n = json_member(expr, "value");
    const jsont &sl_n = json_member(expr, "slice");
    if(
      python_smt_containers_flag() && is_node_type(val_n, "Subscript") &&
      is_node_type(sl_n, "Constant") &&
      json_member(sl_n, "value").is_string() &&
      is_node_type(json_member(val_n, "value"), "Name"))
    {
      const irep_idt base_id{qualify_name(
        json_string(json_member(json_member(val_n, "value"), "id")))};
      const symbolt *base_sym = symbol_table.lookup(base_id);
      if(base_sym != nullptr && is_soa_list_type(base_sym->type))
      {
        const std::string fld = json_member(sl_n, "value").value;
        exprt fd = soa_field_data(base_sym->symbol_expr(), fld);
        // A MATRIX field (nested list) reached as a bare VALUE:
        // its safe consumers (len, [j]) are intercepted ABOVE, so
        // reaching here would leak an infinite inner array into
        // value contexts (boxing puns, value-set aborts). Reject
        // fail-closed.
        if(
          fd.is_not_nil() &&
          to_array_type(fd.type()).element_type().id() == ID_array)
        {
          source_locationt aloc = get_location(expr);
          aloc.set_property_class("python-model-limitation");
          aloc.set_comment(
            "nested list field '" + fld +
            "' used outside len()/[index]: not encoded, rejected "
            "(fail-closed)");
          code_assertt guard{false_exprt{}};
          guard.add_source_location() = aloc;
          pending_checks.push_back(std::move(guard));
          return side_effect_expr_nondett{
            python_value_type(), get_location(expr)};
        }
        if(fd.is_not_nil())
        {
          exprt idx = convert_expression(json_member(val_n, "slice"));
          if(!idx.is_nil())
          {
            if(idx.type() != signedbv_typet{64})
              idx = safe_typecast(idx, signedbv_typet{64});
            // PLR 6.3.2 (Subscriptions): out-of-range -> IndexError.
            member_exprt blen{
              base_sym->symbol_expr(), "length", signedbv_typet{64}};
            emit_conditional_exception(
              not_exprt{and_exprt{
                binary_relation_exprt{
                  from_integer(0, signedbv_typet{64}), ID_le, idx},
                binary_relation_exprt{idx, ID_lt, blen}}},
              "IndexError");
            // PEP 589: an OPTIONAL field may be absent from this
            // row -- KeyError obligation guarded by the presence
            // array (perf-study t5, SoA edition).
            {
              const auto &bst = to_struct_type(base_sym->type);
              const std::string pcomp = fld + "_present";
              if(bst.has_component(pcomp))
              {
                member_exprt parr{
                  base_sym->symbol_expr(),
                  pcomp,
                  bst.get_component(pcomp).type()};
                emit_conditional_exception(
                  not_exprt{index_exprt{parr, idx}}, "KeyError");
              }
            }
            exprt sel = index_exprt{fd, idx};
            if(is_python_string_handle_type(sel.type()))
              return string_handle_to_string(sel);
            return sel;
          }
        }
      }
    }
  }
  exprt value = convert_expression(json_member(expr, "value"));
  // PLR 6.3.2: the value, then the index, once each. The lowerings below
  // read the index in each case they try (a runtime-typed value: one per
  // kind), so an index with an effect is evaluated here, into a temporary
  // they read; the bounds of a slice and the elements of a tuple index
  // likewise.
  std::vector<const jsont *> parts;
  if(!value.is_nil())
  {
    const jsont &sl = json_member(expr, "slice");
    if(is_node_type(sl, "Slice"))
    {
      for(const char *k : {"lower", "upper", "step"})
        if(json_member(sl, k).is_object())
          parts.push_back(&json_member(sl, k));
    }
    else if(is_node_type(sl, "Tuple"))
    {
      for(const auto &e : as_array(json_member(sl, "elts")))
        if(!is_node_type(e, "Slice") && !is_node_type(e, "Starred"))
          parts.push_back(&e);
    }
    else
      parts.push_back(&sl);
  }
  const preevaluated_operandst pre{*this, parts, "__subscript_index_"};
  return convert_subscript_of(expr, std::move(value));
}

exprt python_convertert::convert_subscript_of(const jsont &expr, exprt value)
{
  if(value.is_nil())
    return nil_exprt{};
  value = view_by_type_analysis(json_member(expr, "value"), std::move(value));

  // A record (the type analysis's, plan section 16.3): `d["k"]` of one of
  // its keys is that field (the analysis admits no other subscript).
  if(is_python_record_type(value.type()))
  {
    const jsont &sl = json_member(expr, "slice");
    const struct_typet &rt = to_struct_type(value.type());
    if(is_node_type(sl, "Constant") && json_member(sl, "value").is_string())
      for(const auto &c : rt.components())
        if(id2string(c.get_pretty_name()) == json_member(sl, "value").value)
          return member_exprt{value, c.get_name(), c.type()};
    emit_eq_semantics_guard(get_location(expr), "record subscript");
    return side_effect_expr_nondett{python_value_type(), get_location(expr)};
  }

  // SPIKE structure-of-arrays: a BARE xs[i] row read outside the
  // safe consumers (the chained field read arm above; the
  // r = xs[i] binding at the assign converters) has no value
  // representation -- reject loudly rather than pun the index (the
  // demonstrated false-proof class).
  if(is_soa_list_type(value.type()))
  {
    emit_eq_semantics_guard(get_location(expr), "SoA row used as a value");
    return side_effect_expr_nondett{python_value_type(), get_location(expr)};
  }

  // PLR §6.10: 'TypeError: 'NoneType' object is not
  // subscriptable'. Subscripting None raises TypeError. Set
  // __exception_active=True with TypeError tag and emit a
  // nondet python_value result. Mirrors len(None), iter-None,
  // None.attr, None() shapes.
  if(is_python_none(value, symbol_table))
  {
    pending_checks.push_back(raise_if(true_exprt{}, "TypeError"));
    return side_effect_expr_nondett{python_value_type(), get_location(expr)};
  }
  // PLR 3.2: a set is not subscriptable (`s[0]` read the bitmap as a list)
  if(builtin_operand_kind(value) == builtin_kindt::SET)
  {
    pending_checks.push_back(raise_if(true_exprt{}, "TypeError"));
    return side_effect_expr_nondett{python_value_type(), get_location(expr)};
  }

  // PLR §3.3.1: custom __getitem__ dunder on class
  // instances. 'obj[key]' dispatches to
  // obj.__getitem__(key). An instance held by reference dispatches on the
  // object it points to.
  if(is_instance_pointer(value.type()))
    value = dereference_exprt{value};
  {
    std::string tag;
    if(value.type().id() == ID_struct)
      tag = id2string(to_struct_type(value.type()).get_tag());
    else if(value.type().id() == ID_struct_tag)
      tag = id2string(to_struct_tag_type(value.type()).get_identifier());
    if(tag.substr(0, 13) == "python_class_")
    {
      std::string bare = tag.substr(13);
      // Typed STRING-variant convention: a model class may define
      // __getitem_str__ for statically-string keys (one untyped
      // __getitem__ would box other key types through the Any
      // channel, which tuples do not round-trip -- the Counter
      // dual-storage model).
      const std::vector<std::string> gi_prefixes =
        keyed_dunder_candidates(tag, "__getitem__", json_member(expr, "slice"));
      for(const std::string &prefix : gi_prefixes)
      {
        const symbolt *gs = symbol_table.lookup(irep_idt{prefix});
        if(gs != nullptr)
        {
          exprt slice = convert_expression(json_member(expr, "slice"));
          if(slice.is_nil())
            return nil_exprt{};
          typet return_type = python_int_type();
          if(gs->type.id() == ID_code)
            return_type = to_code_type(gs->type).return_type();
          // Coerce the key to the __getitem__ parameter type (e.g. wrap a
          // string/int into python_value for an Any-typed key); otherwise a
          // native smt_string argument mismatches the declared parameter.
          exprt key_arg = slice;
          if(gs->type.id() == ID_code)
          {
            const auto &gparams = to_code_type(gs->type).parameters();
            if(gparams.size() >= 2)
              key_arg = coerce_call_argument(
                slice, gparams[1].type(), gparams[1].get_identifier());
          }
          return side_effect_expr_function_callt{
            gs->symbol_expr(),
            {address_of_exprt{value}, key_arg},
            return_type,
            get_location(expr)};
        }
      }
      // PLR §3.3.1: subscripting an instance requires __getitem__. If no
      // ancestor in the MRO defines it, `obj[key]` raises TypeError ('object is
      // not subscriptable') -- previously this fell through to a nondet read.
      if(!class_mro_defines(bare, "__getitem__"))
      {
        emit_conditional_exception(true_exprt{}, "TypeError");
        return side_effect_expr_nondett{
          python_value_type(), get_location(expr)};
      }
    }
  }

  // Dict subscript: d["key"] → scan keys array for match
  if(is_python_dict_type(value.type()))
  {
    exprt slice = convert_expression(json_member(expr, "slice"));
    if(!slice.is_nil())
    {
      // PLR §3.1, §3.2: per-key runtime-value override. When a
      // prior subscript-assign stored a value whose type didn't
      // match the dict's declared element type, the override
      // map holds the original RHS expression. Returning it
      // here lets `isinstance(d[k], V)` reflect the actual
      // stored value instead of the declared type.
      if(
        value.id() == ID_symbol &&
        is_node_type(json_member(expr, "slice"), "Constant"))
      {
        const jsont &slice_node = json_member(expr, "slice");
        const jsont &kv = json_member(slice_node, "value");
        std::string key_repr;
        if(kv.is_string())
          key_repr = "s:" + kv.value;
        else if(kv.is_number())
          key_repr = "n:" + kv.value;
        else if(kv.is_true())
          key_repr = "b:1";
        else if(kv.is_false())
          key_repr = "b:0";
        if(!key_repr.empty())
        {
          irep_idt did = to_symbol_expr(value).get_identifier();
          auto it = dict_runtime_value_overrides.find(did);
          if(it != dict_runtime_value_overrides.end())
          {
            auto kit = it->second.find(key_repr);
            if(kit != it->second.end())
              return kit->second;
          }
        }
      }

      // Constant-key optimization: resolve at conversion time
      auto key_str = extract_string_value(slice);
      if(key_str.has_value())
      {
        const exprt *dict_val = nullptr;
        if(value.id() == ID_struct)
          dict_val = &value;
        else if(value.id() == ID_symbol)
        {
          auto it = dict_literals.find(to_symbol_expr(value).get_identifier());
          if(it != dict_literals.end())
            dict_val = &it->second;
        }
        if(
          dict_val != nullptr && dict_val->operands().size() >= 3 &&
          dict_val->operands()[0].is_constant())
        {
          mp_integer len_val;
          if(!to_integer(to_constant_expr(dict_val->operands()[0]), len_val))
          {
            const exprt &keys_arr = dict_val->operands()[1];
            const exprt &vals_arr = dict_val->operands()[2];
            for(mp_integer i = 0; i < len_val; ++i)
            {
              auto idx = i.to_ulong();
              if(idx < keys_arr.operands().size())
              {
                auto kv = extract_string_value(keys_arr.operands()[idx]);
                if(kv.has_value() && kv.value() == key_str.value())
                {
                  const exprt &cv = vals_arr.operands()[idx];
                  // Do not const-fold a value that boxes a leaf behind a
                  // per-execution materialisation pointer — re-reading it
                  // aliases across instances. Fall through to the symbolic
                  // read of the per-instance copy instead.
                  // NB mutation staleness: `d["k"].mutator(...)` erases
                  // the tracked literal BEFORE the statement converts
                  // (invalidate_mutated_dict_literals), so this fold only
                  // sees dicts whose container values are still pristine.
                  if(value_is_const_foldable(cv))
                    return cv;
                }
              }
            }
            // ABSENT-key fold: the tracked literal has a KNOWN
            // key population; when every tracked key extracts and
            // the constant probe matches NONE, the read's outcome
            // is decided at conversion time -- the found-ternary
            // over the runtime arrays otherwise blocks it (the
            // defaultdict str-factory miss read: len('') == 0 was
            // unprovable on an EMPTY tracked dict).
            {
              bool all_extract = true;
              bool any_match = false;
              for(mp_integer i = 0; i < len_val; ++i)
              {
                auto idx = i.to_ulong();
                if(idx >= keys_arr.operands().size())
                {
                  all_extract = false;
                  break;
                }
                auto kv = extract_string_value(keys_arr.operands()[idx]);
                if(!kv.has_value())
                {
                  all_extract = false;
                  break;
                }
                if(kv.value() == key_str.value())
                  any_match = true;
              }
              // ABSENCE is only provable while the tracked key set
              // is EXACT: once the dict ESCAPES (a call receives it
              // by reference), a callee may have ADDED keys -- the
              // tracked set is an under-approximation and the
              // absent fold would raise a KeyError CPython does not
              // (caught by dict-param-by-reference). The PRESENT
              // fold above is immune: keys never vanish without an
              // invalidating del/pop, which erase the tracking.
              if(all_extract && !any_match && value.id() == ID_symbol)
                log.warning()
                  << "[dbgM] absent-arm cand "
                  << to_symbol_expr(value).get_identifier() << " escaped="
                  << escaped_mutables.count(
                       to_symbol_expr(value).get_identifier())
                  << messaget::eom;
              if(
                all_extract && !any_match && value.id() == ID_symbol &&
                escaped_mutables.count(
                  to_symbol_expr(value).get_identifier()) == 0)
              {
                auto ddi = defaultdict_factories.find(
                  to_symbol_expr(value).get_identifier());
                if(ddi != defaultdict_factories.end())
                {
                  // Library ref (collections.defaultdict):
                  // missing-key reads yield the factory zero.
                  const std::string &fac = ddi->second;
                  if(fac == "str")
                    return python_string_literal("");
                  if(fac == "int" || fac.empty())
                    return from_integer(0, python_int_type());
                  if(fac == "float")
                  {
                    ieee_floatt z{
                      ieee_float_spect{to_floatbv_type(double_type())},
                      ieee_floatt::rounding_modet::ROUND_TO_EVEN};
                    z.from_integer(0);
                    return z.to_expr();
                  }
                  // list/dict/set factories: fall through to the
                  // runtime path (container zeros need statements).
                }
                else
                {
                  // Plain dict: a PROVABLY absent key raises
                  // KeyError (stdtypes mapping lookup) --
                  // definite, not guarded.
                  emit_conditional_exception(true_exprt{}, "KeyError");
                  return side_effect_expr_nondett{
                    python_value_type(), get_location(expr)};
                }
              }
            }
          }
        }
      }
      // Constant-int-key optimization: if the slice is a
      // constant int and the dict literal has known int keys,
      // resolve at conversion time. Avoids emitting the
      // PYTHON_MAX_DICT_SIZE-wide key-match chain (which is
      // expensive for the SAT solver, especially when
      // multiple nested dict accesses chain together).
      if(slice.is_constant())
      {
        mp_integer slice_iv;
        if(!to_integer(to_constant_expr(slice), slice_iv))
        {
          const exprt *dict_val = nullptr;
          if(value.id() == ID_struct)
            dict_val = &value;
          else if(value.id() == ID_symbol)
          {
            auto it =
              dict_literals.find(to_symbol_expr(value).get_identifier());
            if(it != dict_literals.end())
              dict_val = &it->second;
          }
          auto ik_entries =
            dict_val != nullptr
              ? dict_literal_leading(*dict_val)
              : std::optional<std::vector<std::pair<exprt, exprt>>>{};
          if(ik_entries.has_value())
          {
            for(const auto &kv_pair : *ik_entries)
            {
              const exprt &k = kv_pair.first;
              if(k.is_constant())
              {
                mp_integer kv;
                if(!to_integer(to_constant_expr(k), kv) && kv == slice_iv)
                {
                  const exprt &cv = kv_pair.second;
                  if(
                    !is_python_list_type(cv.type()) &&
                    !is_python_dict_type(cv.type()) &&
                    value_is_const_foldable(cv))
                    return cv;
                }
              }
            }
          }
        }
      }

      const auto &dict_st = to_struct_type(value.type());
      const auto &keys_type = to_array_type(dict_st.components()[1].type());
      const auto &vals_type = to_array_type(dict_st.components()[2].type());
      member_exprt length{value, "length", signedbv_typet{64}};
      member_exprt keys{value, "keys", keys_type};
      member_exprt vals{value, "values", vals_type};

      // PLR §6.10.1: when the key type is python_string, struct
      // equality compares the data POINTERS, which differ between
      // a literal "0" and a runtime-constructed str(0) even when
      // the contents match. Use the string solver for content
      // equality so dict comprehensions like {str(i): v for ...}
      // can be looked up via d["0"].
      // User-__eq__ dispatch tier (the loop-based fallback the
      // quantified encodings cannot host): CLASS-typed key slots
      // whose class defines __eq__ + __hash__ scan with a
      // MATERIALISED __eq__ call per slot (statements via
      // pending_checks), honoring Python's key equality. Classes
      // without __eq__ (identity) reject fail-closed -- by-value
      // storage loses object identity. The probe is fresh iff the
      // slice AST is a constructor Call.
      {
        const std::string kcls = class_name_of_type(keys_type.element_type());
        if(!kcls.empty())
        {
          if(!class_defines_eq(kcls))
            emit_eq_semantics_guard(get_location(expr), "dict key lookup");
          else
          {
            const jsont &sl_ast = json_member(expr, "slice");
            const bool probe_fresh = is_node_type(sl_ast, "Call");
            static unsigned uel_ctr = 0;
            const std::string base = std::to_string(uel_ctr++);
            auto mk_sym = [&](const std::string &st, const typet &t)
            {
              const irep_idt id{qualify_name("__uel_" + st + "_" + base)};
              if(symbol_table.lookup(id) == nullptr)
              {
                symbolt sy{id, t, "python"};
                sy.base_name = "__uel_" + st + "_" + base;
                sy.is_lvalue = true;
                sy.is_state_var = true;
                sy.is_static_lifetime = current_function.empty();
                symbol_table.add(sy);
              }
              return symbol_table.lookup_ref(id).symbol_expr();
            };
            symbol_exprt probe = mk_sym("k", keys_type.element_type());
            exprt slice_k = slice;
            if(slice_k.type() != keys_type.element_type())
              slice_k = safe_typecast(slice_k, keys_type.element_type());
            pending_checks.push_back(code_frontend_assignt{probe, slice_k});
            symbol_exprt fnd = mk_sym("f", bool_typet{});
            symbol_exprt res = mk_sym("r", vals_type.element_type());
            symbol_exprt ridx = mk_sym("i", signedbv_typet{64});
            pending_checks.push_back(code_frontend_assignt{fnd, false_exprt{}});
            pending_checks.push_back(
              code_frontend_assignt{res, safe_zero(vals_type.element_type())});
            pending_checks.push_back(
              code_frontend_assignt{ridx, from_integer(0, signedbv_typet{64})});
            emit_scan_bound_guard(
              length,
              get_location(expr),
              static_cast<long>(PYTHON_MAX_DICT_SIZE));
            for(std::size_t i = 0;
                i < static_cast<std::size_t>(PYTHON_MAX_DICT_SIZE);
                i++)
            {
              exprt idx = from_integer(i, signedbv_typet{64});
              exprt in_range = binary_relation_exprt{idx, ID_lt, length};
              std::vector<codet> eq_stmts;
              exprt m2 = emit_user_eq_match(
                kcls,
                index_exprt{keys, idx},
                probe,
                probe_fresh,
                eq_stmts,
                get_location(expr));
              if(m2.is_nil())
                break;
              code_blockt slotb;
              for(auto &st : eq_stmts)
                slotb.add(std::move(st));
              code_blockt upd;
              upd.add(code_frontend_assignt{res, index_exprt{vals, idx}});
              upd.add(code_frontend_assignt{ridx, idx});
              upd.add(code_frontend_assignt{fnd, true_exprt{}});
              slotb.add(code_ifthenelset{
                and_exprt{not_exprt{fnd}, m2}, std::move(upd)});
              pending_checks.push_back(
                code_ifthenelset{std::move(in_range), std::move(slotb)});
            }
            // KeyError on miss (stdtypes mapping lookup) via the exception
            // machinery.
            emit_conditional_exception(not_exprt{fnd}, "KeyError");
            return std::move(res);
          }
        }
      }
      // Single choke point for key comparison: the quantified
      // witness and the bounded-scan fallback share one matcher so
      // the encodings cannot drift (see dict_key_matcher).
      auto key_match_at = dict_key_matcher(keys, slice);

      // Quantified witness lift (--python-smt-containers): the dict
      // STORAGE is unbounded (infinite keys/values arrays) but this
      // lookup was a 16-slot ite chain -- entries past the model
      // bound were unreachable (perf-study finding: storage
      // unbounded, lookup bounded). dict_lookup_witness emits the
      // first-match-or-len witness (complete at every length);
      // found is a plain comparison, safe in value positions.
      auto lifted = dict_lookup_witness(value, slice);

      // Scan: result = values[i] where keys[i] == slice
      exprt result =
        safe_zero(vals_type.element_type()); // default if not found
      exprt found = false_exprt{};
      // Matched index (lowest matching, mirroring `result`'s if-chain
      // nesting) — used to return the value as an lvalue SLOT for
      // mutable-container values (dict-value-by-reference, Option 2).
      exprt found_idx = from_integer(0, signedbv_typet{64});
      if(lifted.found.is_not_nil())
      {
        result = if_exprt{
          lifted.found,
          exprt{index_exprt{vals, lifted.index}},
          safe_zero(vals_type.element_type())};
        found = lifted.found;
        found_idx = lifted.index;
      }
      else
        for(int i = PYTHON_MAX_DICT_SIZE - 1; i >= 0; i--)
        {
          exprt idx = from_integer(i, signedbv_typet{64});
          exprt in_range = binary_relation_exprt{idx, ID_lt, length};
          exprt cond = and_exprt{in_range, key_match_at(idx)};
          result = if_exprt{cond, index_exprt{vals, idx}, result};
          // Track the matched index for ALL key kinds -- int, string, and
          // heterogeneous value-typed keys all return the value as an lvalue
          // SLOT (dict-value-by-reference, Option 2). Each kind's found_idx
          // chain reuses the exact match predicates `result` above already
          // carries (shared subterms; measured: no solver cliff -- string
          // keys 2026-07-17 am, value keys pm, the bedrock providers[k]
          // shape).
          found_idx = if_exprt{cond, idx, found_idx};
          found = or_exprt{found, cond};
        }
      // KeyError if key not found — unless the dict has a
      // guaranteed-present key matching this slice (from the
      // 'if K not in D: D[K] = ...' idiom tracked earlier), or
      // unless the dict was constructed via defaultdict / Counter
      // (in which case missing-key reads return the factory's
      // zero value instead of raising — PLR §8.5).
      bool skip_key_check = false;
      bool is_defaultdict = false;
      std::string dd_factory;
      if(value.id() == ID_symbol)
      {
        irep_idt dict_id = to_symbol_expr(value).get_identifier();
        auto gki = dict_guaranteed_keys.find(dict_id);
        if(gki != dict_guaranteed_keys.end())
        {
          // Build structural key of the slice AST for comparison.
          const jsont &slice_ast = json_member(expr, "slice");
          std::string slice_key;
          if(is_node_type(slice_ast, "Name"))
            slice_key = "Name:" + json_string(json_member(slice_ast, "id"));
          else if(is_node_type(slice_ast, "Constant"))
          {
            const jsont &cv = json_member(slice_ast, "value");
            if(cv.is_string())
              slice_key = "Const:" + cv.value;
          }
          if(!slice_key.empty() && gki->second.count(slice_key) > 0)
            skip_key_check = true;
        }
        auto ddi = defaultdict_factories.find(dict_id);
        if(ddi != defaultdict_factories.end())
        {
          is_defaultdict = true;
          dd_factory = ddi->second;
          skip_key_check = true;
        }
      }
      if(is_defaultdict)
      {
        // The earlier scan loop sets `result` to safe_zero on
        // miss. For defaultdict(int) / Counter that's already
        // 0 (the int factory's zero); for defaultdict(str) we
        // need an empty string struct, defaultdict(list) an
        // empty list, etc. Here we patch the on-miss path:
        // result = found ? scanned_result : factory_zero.
        exprt fz;
        const typet &vt = vals_type.element_type();
        if(dd_factory == "str" && is_python_string_type(vt))
        {
          // Empty string struct: { 0, NULL }
          fz = struct_exprt(
            {from_integer(0, signedbv_typet{64}),
             from_integer(0, pointer_typet(unsignedbv_typet{8}, 64))},
            vt);
        }
        else if(dd_factory == "list" && is_python_list_type(vt))
        {
          fz = safe_zero(vt);
        }
        else
        {
          // Default: 0 / safe_zero of the value type. Works for
          // defaultdict(int), Counter, defaultdict(float).
          fz = safe_zero(vt);
        }
        // result currently equals safe_zero on miss; replace
        // with the explicit factory_zero for documentation /
        // future divergence.
        result = if_exprt{found, result, fz};
      }
      if(!skip_key_check)
      {
        // PLR §6.10.1: dict subscript on missing key raises
        // KeyError. Set the __exception_active flag and the
        // exception-type so the value propagates as a Python
        // exception that try/except can catch. Don't emit a
        // separate property assertion: the downstream
        // uncaught_exception assertion (added per-statement)
        // fires for any path that reaches the end of a
        // function body / module scope with __exception_active
        // still true.
        const symbolt *exc_sym =
          symbol_table.lookup("python::__exception_active");
        const symbolt *exc_type_sym =
          symbol_table.lookup("python::__exception_type");
        if(exc_sym != nullptr)
        {
          exprt found_bool = found;
          if(found_bool.type() != bool_typet{})
            found_bool = safe_typecast(found_bool, bool_typet{});
          exprt missing = not_exprt{found_bool};
          if(exc_type_sym != nullptr)
          {
            long h = exception_type_hash("KeyError");
            // First-exception-wins (PLR §8.3): set the type to KeyError ONLY
            // when NO exception is already pending -- else a prior exception
            // (e.g. a ValueError from `t.index(k)` evaluated as the key in
            // `d[t.index(k)]`) would be OVERWRITTEN with KeyError and wrongly
            // caught by an `except KeyError` (a false proof found by the
            // mutation-oracle). Emitted BEFORE the exc_active update so it reads
            // the PRIOR active flag.
            exprt fires = and_exprt{missing, not_exprt{exc_sym->symbol_expr()}};
            pending_checks.push_back(code_frontend_assignt{
              exc_type_sym->symbol_expr(),
              if_exprt{
                fires,
                from_integer(h, exc_type_sym->type),
                exc_type_sym->symbol_expr()}});
          }
          // exc_active := exc_active || missing
          pending_checks.push_back(code_frontend_assignt{
            exc_sym->symbol_expr(), or_exprt{exc_sym->symbol_expr(), missing}});
        }
      }
      // Dict-value-by-reference (Option 2, PLR §6.4/§3.1): when the value
      // type is a mutable container (list/dict) and the dict is an lvalue,
      // return the lvalue SLOT `values[found_idx]` rather than the copied
      // if-chain `result`, so an in-place mutation through the read
      // (`a[k].append(...)`) propagates. Each dict owns its `values[]`
      // storage, so there is no cross-dict aliasing. Scalar-value dicts
      // (the common case) are unaffected — they keep the value if-chain.
      {
        const typet &vet = vals_type.element_type();
        const bool mutable_val =
          is_python_list_type(vet) || is_python_dict_type(vet);
        const bool dict_is_lvalue =
          value.id() == ID_symbol || value.id() == ID_dereference ||
          value.id() == ID_member || value.id() == ID_index;
        // ALL key kinds return the lvalue slot (int; string and
        // heterogeneous value-typed keys enabled 2026-07-17: each
        // found_idx chain reuses the match predicates the value chain
        // already carries -- measured on the sweep, no cliff). The
        // mutable_val gate also admits python_value slots: an Any-valued
        // dict stores a wrapped LIST whose in-place mutators dispatch
        // through the boxed pointer.
        // OBLIGATION-SUBTERM SHARING (2026-07-18): the matched index is
        // MATERIALISED into a temp, so the (up to 16-way, string_equal-
        // laden) selection chain occurs ONCE. Returning the raw chain
        // duplicated it at every use of the slot expression -- a chained
        // read's not-subscriptable obligation on aws_untagged repeated it
        // ~8x per ASSERT, x loop unrolling: pure string-refinement solver
        // load. index_exprt{vals, idx_sym} remains a genuine LVALUE, so
        // in-place mutation through the slot is unaffected.
        const bool pv_val = is_python_value_type(vet);
        if((mutable_val || pv_val) && dict_is_lvalue)
        {
          static unsigned dictidx_ctr = 0;
          const std::string in = "__dictidx_" + std::to_string(dictidx_ctr++);
          const irep_idt iid{qualify_name(in)};
          if(symbol_table.lookup(iid) == nullptr)
          {
            symbolt is{iid, signedbv_typet{64}, "python"};
            is.base_name = in;
            is.is_lvalue = true;
            is.is_state_var = true;
            is.is_static_lifetime = current_function.empty();
            symbol_table.add(is);
          }
          symbol_exprt idx_sym = symbol_table.lookup_ref(iid).symbol_expr();
          pending_checks.push_back(code_frontend_assignt{idx_sym, found_idx});
          return index_exprt{vals, idx_sym, vet};
        }
      }
      return result;
    }
  }

  // List/string slicing: lst[1:4] or s[::-1]
  const jsont &slice_json = json_member(expr, "slice");

  // Tuple slicing: `t[lo:hi:step]`. A tuple is a fixed struct (`_0`..`_{n-1}`);
  // for a CONSTANT slice the result is a fixed tuple of known length, so build
  // it directly (PLR §6.3.3: a tuple slice returns a tuple). Without this a
  // tuple slice fell through to the single-index path and mis-modelled the
  // result's `len`/indexing (`(1,2,3)[1:]` had the wrong length).
  if(is_node_type(slice_json, "Slice") && is_python_tuple_type(value.type()))
  {
    const auto &st = to_struct_type(value.type());
    std::vector<typet> comp_types;
    while(st.has_component("_" + std::to_string(comp_types.size())))
      comp_types.push_back(
        st.get_component("_" + std::to_string(comp_types.size())).type());
    const long n = static_cast<long>(comp_types.size());
    const jsont &lo_j = json_member(slice_json, "lower");
    const jsont &hi_j = json_member(slice_json, "upper");
    const jsont &st_j = json_member(slice_json, "step");
    auto cst = [&](const jsont &j) -> std::optional<long>
    {
      auto d = try_eval_double(convert_expression(j));
      if(d.has_value() && *d == std::floor(*d))
        return static_cast<long>(*d);
      return std::nullopt;
    };
    long step = 1;
    bool ok = true;
    if(!st_j.is_null())
    {
      auto s = cst(st_j);
      if(s.has_value())
        step = *s;
      else
        ok = false;
    }
    std::vector<long> idxs;
    if(ok && step == 1)
    {
      long lo = 0, hi = n;
      auto clamp = [&](long v) { return v < 0 ? 0L : (v > n ? n : v); };
      if(!lo_j.is_null())
      {
        auto v = cst(lo_j);
        if(v.has_value())
          lo = clamp(*v < 0 ? *v + n : *v);
        else
          ok = false;
      }
      if(!hi_j.is_null())
      {
        auto v = cst(hi_j);
        if(v.has_value())
          hi = clamp(*v < 0 ? *v + n : *v);
        else
          ok = false;
      }
      if(ok)
        for(long i = lo; i < hi; i++)
          idxs.push_back(i);
    }
    else if(ok && step == -1 && lo_j.is_null() && hi_j.is_null())
    {
      for(long i = n - 1; i >= 0; i--)
        idxs.push_back(i); // t[::-1]
    }
    else
      ok = false;
    if(ok)
    {
      exprt::operandst elems;
      std::vector<typet> types;
      for(long i : idxs)
      {
        types.push_back(comp_types[i]);
        elems.push_back(
          member_exprt{value, "_" + std::to_string(i), comp_types[i]});
      }
      return struct_exprt{std::move(elems), python_tuple_type(types)};
    }
    // symbolic bounds / unsupported step: fall through (over-approx below)
  }

  if(
    is_node_type(slice_json, "Slice") &&
    (is_python_list_type(value.type()) || is_python_string_type(value.type())))
  {
    const jsont &lower_json = json_member(slice_json, "lower");
    const jsont &upper_json = json_member(slice_json, "upper");
    const jsont &step_json = json_member(slice_json, "step");

    // Native SMT-String back-end (Plan A): value is an SMT String, not a
    // struct, so its length comes from str.len rather than a member access.
    exprt length =
      (use_smt_string_native && is_python_string_type(value.type()))
        ? emit_string_int_function(
            ID_cprover_string_length_func, value, symbol_table, pending_checks)
        : exprt(member_exprt{value, "length", signedbv_typet{64}});

    // Check for step=-1 (reverse). Use try_eval_double to fold
    // through UnaryOp(USub, Constant(1)) — the AST shape for
    // -1 in slice steps.
    bool is_reverse = false;
    bool unsupported_step = false;
    std::optional<mp_integer>
      step_val; // constant step (|step| >= 2) if foldable
    if(!step_json.is_null())
    {
      exprt step = convert_expression(step_json);
      auto step_d = try_eval_double(step);
      if(step_d.has_value() && *step_d == -1.0)
        is_reverse = true;
      // PLR §6.3.3: a slice step of 0 raises ValueError.
      else if(step_d.has_value() && *step_d == 0.0)
        emit_conditional_exception(true_exprt{}, "ValueError");
      // Any other step (|step| >= 2, or a symbolic/non-foldable step) is NOT
      // modelled by the step-1 path; a constant step over a CONSTANT list is
      // folded precisely below (precise_step_fold); otherwise it is soundly
      // over-approximated (nondet, length-bounded). The step-1 fall-through
      // would return the contiguous slice -- a WRONG value that false-proves.
      else if(!step_d.has_value() || (*step_d != 1.0))
      {
        unsupported_step = true;
        if(step_d.has_value() && *step_d == std::floor(*step_d))
          step_val = mp_integer{(long long)*step_d};
      }
    }

    // Constant-string optimization for slicing
    if(is_python_string_type(value.type()))
    {
      auto sv = extract_string_value(value);
      if(!sv.has_value() && value.id() == ID_symbol)
      {
        auto it = string_constants.find(to_symbol_expr(value).get_identifier());
        if(it != string_constants.end())
          sv = it->second;
      }
      // Whether the present bounds fold to compile-time constants. A constant
      // subject with a NON-constant bound (e.g. a slice index derived from an
      // intrinsic such as the regex match-position) must NOT take the
      // character-level constant path below: that path defaults a non-foldable
      // bound to 0/len (value_or), which would silently return the wrong
      // (whole) slice. Such a case falls through to the str.substr path, which
      // folds the bound at SMT time.
      const bool lo_const =
        lower_json.is_null() ||
        try_eval_double(convert_expression(lower_json)).has_value();
      const bool hi_const =
        upper_json.is_null() ||
        try_eval_double(convert_expression(upper_json)).has_value();
      if(sv.has_value() && (is_reverse || (lo_const && hi_const)))
      {
        // Positions are code points (PLR: a str is a sequence of them).
        const std::u32string s = utf8_to_utf32(sv.value());
        int len = static_cast<int>(s.size());
        auto literal = [&](const std::u32string &chars)
        { return python_string_literal(utf32_native_endian_to_utf8(chars)); };
        // `is_reverse` (step == -1) is only a FULL reversal when BOTH
        // bounds are omitted (`s[::-1]`). With explicit bounds, e.g.
        // `s[5:0:-1]`, CPython walks start..stop+1 downward and STOPS
        // before stop -- returning the reversal ignored the bounds
        // (ESBMC str_slice_negative_step_fail: "abcdef"[5:0:-1] is
        // "fedcb", not "fedcba"). Route bounded negative steps through
        // the general path below.
        const bool bare_reverse =
          is_reverse && lower_json.is_null() && upper_json.is_null();
        if(bare_reverse)
        {
          return literal(std::u32string(s.rbegin(), s.rend()));
        }
        else
        {
          // PLR §6.3.3: optional step (default 1). Read it first --
          // the default START/STOP depend on its sign.
          int step = 1;
          if(!step_json.is_null())
          {
            auto sv_step = try_eval_double(convert_expression(step_json));
            if(sv_step.has_value())
              step = static_cast<int>(*sv_step);
          }
          if(step == 0)
            return python_string_literal("");
          // PLR §6.3.3 default bounds are step-sign-dependent: forward
          // start=0/stop=len; backward start=len-1/stop=-1 (before the
          // first element).
          int lo =
            lower_json.is_null()
              ? (step > 0 ? 0 : len - 1)
              : static_cast<int>(
                  try_eval_double(convert_expression(lower_json)).value_or(0));
          int hi =
            upper_json.is_null()
              ? (step > 0 ? len : -1)
              : static_cast<int>(try_eval_double(convert_expression(upper_json))
                                   .value_or(len));
          if(lo < 0 && !(upper_json.is_null() && step < 0 && false))
            lo += len;
          // stop wraps too, but the omitted backward default (-1) is a
          // SENTINEL "before index 0", not len-1 -- keep it as -1.
          const bool hi_is_backward_default = upper_json.is_null() && step < 0;
          if(hi < 0 && !hi_is_backward_default)
            hi += len;
          if(step > 0)
          {
            if(lo < 0)
              lo = 0;
            if(hi > len)
              hi = len;
            if(lo >= hi)
              return python_string_literal("");
            std::u32string r;
            for(int i = lo; i < hi; i += step)
              r += s[i];
            return literal(r);
          }
          // step < 0: walk downward, STOP before `hi` (exclusive).
          if(lo > len - 1)
            lo = len - 1;
          std::u32string r;
          for(int i = lo; i > hi && i >= 0; i += step)
            r += s[i];
          return literal(r);
        }
      }
      // Non-constant string: emit cprover_string_substring(s, lo, hi)
      // for forward slicing so byte-level constraints from
      // `assume(s == "abc")` propagate to the slice (P1.D).
      // Reverse slicing (step=-1) and arbitrary steps fall back to
      // a nondet result — covering them would need additional axioms
      // not provided by the current refined-string solver.
      if(is_reverse)
        return side_effect_expr_nondett{
          python_string_type(), source_locationt{}};
      if(!step_json.is_null())
      {
        exprt step = convert_expression(step_json);
        auto step_d = try_eval_double(step);
        if(!step_d.has_value() || *step_d != 1.0)
          return side_effect_expr_nondett{
            python_string_type(), source_locationt{}};
      }
      // Python clamps both bounds into [0, len(s)] and yields "" when the
      // stop is not after the start (python_string_slice).
      std::optional<exprt> lo, hi;
      if(!lower_json.is_null())
        lo = convert_expression(lower_json);
      if(!upper_json.is_null())
        hi = convert_expression(upper_json);
      // A refined string's positions count bytes. When it may hold
      // characters beyond ASCII, the bounds (code points) map to byte
      // offsets through the code-point view (the identity for ASCII), so
      // one substring serves both; beyond ASCII and 32 bytes the slice is
      // some string.
      if(value.type().id() != ID_string && (lo.has_value() || hi.has_value()))
      {
        const exprt ascii = refined_is_ascii(value);
        if(!ascii.is_true())
        {
          const exprt by_cp =
            refined_cp_slice(value, lo, hi, get_location(expr));
          const signedbv_typet i64{64};
          const exprt exact = or_exprt{
            ascii,
            binary_relation_exprt{
              member_exprt{string_struct_view(value), "length", i64},
              ID_le,
              from_integer(32, i64)}};
          const exprt any = bounded_nondet_string(get_location(expr));
          if(any.type() != by_cp.type())
            return any;
          return if_exprt{exact, by_cp, any};
        }
      }
      return python_string_slice(value, lo, hi);
    }

    const auto &st = to_struct_type(value.type());
    const auto &data_type = to_array_type(st.components()[1].type());
    typet elem_type = data_type.element_type();
    member_exprt src_data{value, "data", data_type};

    exprt lower, upper;
    if(is_reverse)
    {
      lower = from_integer(0, signedbv_typet{64});
      upper = length;
    }
    else
    {
      lower = lower_json.is_null() ? from_integer(0, signedbv_typet{64})
                                   : convert_expression(lower_json);
      upper = upper_json.is_null() ? length : convert_expression(upper_json);
      // PLR §6.3.3: negative bounds wrap relative to length;
      // bounds beyond length clamp to length; bounds below 0
      // (after wrap) clamp to 0. Normalize both bounds via
      // if_exprt so the runtime form picks the right slot.
      auto normalize = [&](exprt bound) -> exprt
      {
        if(bound.type() != signedbv_typet{64})
          bound = safe_typecast(bound, signedbv_typet{64});
        // wrapped = bound < 0 ? bound + length : bound
        exprt wrapped = if_exprt{
          binary_relation_exprt{
            bound, ID_lt, from_integer(0, signedbv_typet{64})},
          plus_exprt{bound, length},
          bound};
        // clamped_low = max(0, wrapped)
        exprt clamped_low = if_exprt{
          binary_relation_exprt{
            wrapped, ID_lt, from_integer(0, signedbv_typet{64})},
          from_integer(0, signedbv_typet{64}),
          wrapped};
        // clamped_high = min(length, clamped_low)
        return if_exprt{
          binary_relation_exprt{clamped_low, ID_gt, length},
          length,
          clamped_low};
      };
      lower = normalize(std::move(lower));
      upper = normalize(std::move(upper));
    }

    // PLR §6.3.3: a step slice we do not model precisely (|step| >= 2, or a
    // symbolic step) -- return a SOUND over-approximation: a fresh value whose
    // length is nondet but bounded by the source length (a step slice has at
    // most len(source) elements), with nondet data. Avoids emitting the wrong
    // step-1 (contiguous) slice, which false-proves (found by the negated
    // value-oracle fuzzer mode). Precise constant-step slicing is a follow-up.
    if(unsupported_step)
    {
      // Precise fold for a CONSTANT step k over a CONSTANT list, with bounds
      // that are default (None) or literal constants. Enumerate Python's slice
      // indices exactly (PySlice_GetIndicesEx). Non-constant lists/bounds fall
      // through to the sound over-approximation below.
      if(step_val.has_value() && is_python_list_type(value.type()))
      {
        bool bounds_ok = true;
        // Evaluate a bound ONLY when it is a literal (Constant / UnaryOp) so
        // re-converting it here emits no side effects; None => default.
        auto eval_b = [&](const jsont &j) -> std::optional<long long>
        {
          if(j.is_null())
            return std::nullopt;
          if(!is_node_type(j, "Constant") && !is_node_type(j, "UnaryOp"))
          {
            bounds_ok = false;
            return std::nullopt;
          }
          auto d = try_eval_double(convert_expression(j));
          if(!d.has_value() || *d != std::floor(*d))
          {
            bounds_ok = false;
            return std::nullopt;
          }
          return (long long)*d;
        };
        std::optional<long long> lo_opt = eval_b(lower_json);
        std::optional<long long> hi_opt = eval_b(upper_json);
        const exprt *lst = nullptr;
        if(value.id() == ID_struct)
          lst = &value;
        else if(value.id() == ID_symbol)
        {
          auto it = list_literals.find(to_symbol_expr(value).get_identifier());
          if(it != list_literals.end() && it->second.id() == ID_struct)
            lst = &it->second;
        }
        if(
          bounds_ok && lst != nullptr && lst->operands().size() >= 2 &&
          lst->operands()[0].is_constant() &&
          lst->operands()[1].id() == ID_array)
        {
          mp_integer n;
          const long long k = step_val->to_long();
          if(
            !to_integer(to_constant_expr(lst->operands()[0]), n) && n >= 0 &&
            k != 0)
          {
            const long long nn = n.to_long();
            // Python slice.indices(nn): bounds differ by step sign, then clamp.
            const long long lo_b = (k > 0) ? 0 : -1;
            const long long hi_b = (k > 0) ? nn : nn - 1;
            auto clamp = [&](long long v)
            {
              if(v < 0)
                v += nn;
              return v < lo_b ? lo_b : (v > hi_b ? hi_b : v);
            };
            long long start =
              lo_opt.has_value() ? clamp(*lo_opt) : ((k < 0) ? hi_b : lo_b);
            long long stop =
              hi_opt.has_value() ? clamp(*hi_opt) : ((k < 0) ? lo_b : hi_b);
            std::vector<long long> idxs;
            if(k > 0)
              for(long long i = start; i < stop; i += k)
                idxs.push_back(i);
            else
              for(long long i = start; i > stop; i += k)
                idxs.push_back(i);
            const exprt &data = lst->operands()[1];
            const auto &dt =
              to_array_type(to_struct_type(lst->type()).components()[1].type());
            auto dsize = list_literal_data_size(data);
            bool all_ok = dsize.has_value();
            exprt::operandst res;
            for(std::size_t j = 0; all_ok && j < idxs.size(); ++j)
            {
              if(idxs[j] < static_cast<long long>(*dsize))
              {
                auto el =
                  list_literal_element(data, static_cast<std::size_t>(idxs[j]));
                if(el.has_value())
                  res.push_back(std::move(*el));
                else
                  all_ok = false;
              }
              else
                all_ok = false;
            }
            if(all_ok)
            {
              return struct_exprt{
                {from_integer((long long)idxs.size(), signedbv_typet{64}),
                 build_list_data(std::move(res), dt)},
                lst->type()};
            }
          }
        }
      }
      static unsigned stepslice_ctr = 0;
      const irep_idt tid{
        qualify_name("__stepslice_" + std::to_string(stepslice_ctr++))};
      if(symbol_table.lookup(tid) == nullptr)
      {
        symbolt ts{tid, value.type(), "python"};
        ts.base_name = id2string(tid);
        ts.is_lvalue = true;
        ts.is_state_var = true;
        ts.is_static_lifetime = current_function.empty();
        symbol_table.add(ts);
      }
      symbol_exprt tmp = symbol_table.lookup_ref(tid).symbol_expr();
      pending_checks.push_back(code_frontend_assignt{
        tmp, side_effect_expr_nondett{value.type(), get_location(expr)}});
      member_exprt tlen{tmp, "length", signedbv_typet{64}};
      code_assumet a{and_exprt{
        binary_relation_exprt{tlen, ID_ge, from_integer(0, signedbv_typet{64})},
        binary_relation_exprt{tlen, ID_le, length}}};
      a.add_source_location() = get_location(expr);
      pending_checks.push_back(std::move(a));
      return std::move(tmp);
    }

    // PLR §6.3.3: an empty slice (start >= stop, e.g. `xs[2:1]`) has length 0,
    // NOT a negative `upper - lower`. Clamp to max(0, upper - lower); otherwise
    // a negative length makes the empty slice look non-empty -> `xs[2:1] != []`
    // false-proves and `len(xs[2:1]) == 0` false-alarms (found by the negated
    // value-oracle / mutation-oracle fuzzer mode).
    exprt new_length = is_reverse ? exprt{length} : [&]() -> exprt
    {
      exprt raw = minus_exprt{upper, lower};
      return if_exprt{
        binary_relation_exprt{raw, ID_lt, from_integer(0, raw.type())},
        from_integer(0, raw.type()),
        raw};
    }();

    // Determine result type (same as source: list or string)
    std::size_t max_len = is_python_string_type(value.type())
                            ? PYTHON_MAX_STRING_LENGTH
                            : PYTHON_MAX_LIST_LENGTH;
    // The result's data array must match python_list_type's layout —
    // INFINITE under --python-smt-containers (an inline bounded
    // array type would pun against every list slot the result flows
    // into). The COPY the runtime path performs stays bounded by
    // max_len either way; under the flag that bound is enforced
    // fail-closed at the slice (see below).
    const array_typet result_data_type =
      is_python_string_type(value.type())
        ? array_typet{elem_type, from_integer(max_len, signedbv_typet{64})}
        : to_array_type(python_list_type(elem_type).components()[1].type());

    // Constant-fold the slice when the source resolves to a CONSTANT list and
    // the bounds are default/literal -> emit a CONSTANT struct so a following
    // operation (a chained slice `xs[a:b][::-k]`, sorted, ==) can fold too.
    // Uses raw literal bounds + Python's slice.indices with step +-1 (reliable,
    // avoids folding the normalized if_exprt bounds). List only; constant
    // strings are handled above.
    if(is_python_list_type(value.type()))
    {
      bool bounds_ok = true;
      auto eval_b = [&](const jsont &j) -> std::optional<long long>
      {
        if(j.is_null())
          return std::nullopt;
        if(!is_node_type(j, "Constant") && !is_node_type(j, "UnaryOp"))
        {
          bounds_ok = false;
          return std::nullopt;
        }
        auto d = try_eval_double(convert_expression(j));
        if(!d.has_value() || *d != std::floor(*d))
        {
          bounds_ok = false;
          return std::nullopt;
        }
        return (long long)*d;
      };
      std::optional<long long> lo_opt = eval_b(lower_json);
      std::optional<long long> hi_opt = eval_b(upper_json);
      const exprt *cl = nullptr;
      if(value.id() == ID_struct)
        cl = &value;
      else if(value.id() == ID_symbol)
      {
        auto it = list_literals.find(to_symbol_expr(value).get_identifier());
        if(it != list_literals.end() && it->second.id() == ID_struct)
          cl = &it->second;
      }
      if(
        bounds_ok && cl != nullptr && cl->operands().size() >= 2 &&
        cl->operands()[0].is_constant() && cl->operands()[1].id() == ID_array)
      {
        mp_integer src_len;
        if(!to_integer(to_constant_expr(cl->operands()[0]), src_len))
        {
          const long long nn = src_len.to_long();
          const long long k = is_reverse ? -1 : 1;
          const long long lo_b = (k > 0) ? 0 : -1;
          const long long hi_b = (k > 0) ? nn : nn - 1;
          auto clamp = [&](long long v)
          {
            if(v < 0)
              v += nn;
            return v < lo_b ? lo_b : (v > hi_b ? hi_b : v);
          };
          const long long start =
            lo_opt.has_value() ? clamp(*lo_opt) : ((k < 0) ? hi_b : lo_b);
          const long long stop =
            hi_opt.has_value() ? clamp(*hi_opt) : ((k < 0) ? lo_b : hi_b);
          std::vector<long long> idxs;
          if(k > 0)
            for(long long i = start; i < stop; i += k)
              idxs.push_back(i);
          else
            for(long long i = start; i > stop; i += k)
              idxs.push_back(i);
          const exprt &cdata = cl->operands()[1];
          auto csize = list_literal_data_size(cdata);
          bool call_ok = csize.has_value();
          exprt::operandst el;
          for(std::size_t i = 0; call_ok && i < idxs.size(); i++)
          {
            if(idxs[i] >= 0 && idxs[i] < static_cast<long long>(*csize))
            {
              auto elem =
                list_literal_element(cdata, static_cast<std::size_t>(idxs[i]));
              if(elem.has_value())
                el.push_back(std::move(*elem));
              else
                call_ok = false;
            }
            else
              el.push_back(safe_zero(elem_type));
          }
          if(call_ok)
          {
            return struct_exprt{
              {from_integer((long long)idxs.size(), signedbv_typet{64}),
               build_list_data(std::move(el), result_data_type)},
              st};
          }
        }
      }
    }

    exprt::operandst result_elems;
    for(std::size_t i = 0; i < max_len; i++)
    {
      exprt idx = from_integer(i, signedbv_typet{64});
      exprt src_elem;
      if(is_reverse)
      {
        // result[i] = src[length - 1 - i]
        src_elem = index_exprt{
          src_data,
          minus_exprt{
            minus_exprt{length, from_integer(1, signedbv_typet{64})}, idx}};
      }
      else
      {
        src_elem = index_exprt{src_data, plus_exprt{lower, idx}};
      }
      // PLR §6.10.1: positions beyond new_length must be zero so
      // struct-equality with a list literal (whose trailing slots
      // are zeros) works. Without this, `[1,2,3,4,5][1:4] == [2,3,4]`
      // fails because the slice reads xs[4]=5 into result.data[3]
      // while the literal has 0 there.
      exprt in_slice = binary_relation_exprt{idx, ID_lt, new_length};
      result_elems.push_back(
        if_exprt{in_slice, src_elem, safe_zero(elem_type)});
    }

    // The runtime slice is a bounded COPY (max_len generated reads).
    // Under --python-smt-containers the list itself is unbounded, so
    // a longer slice must fail CLOSED (python-model-bound at this
    // slice) rather than silently truncate. Bounded model: max_len
    // equals the array capacity, so the guard is subsumed by the
    // existing capacity model.
    if(python_smt_containers_flag())
    {
      emit_count_capacity_guard(
        pending_checks,
        new_length,
        static_cast<long>(max_len),
        get_location(expr));
    }
    exprt result_data =
      build_list_data(std::move(result_elems), result_data_type);
    return struct_exprt{{new_length, result_data}, st};
  }

  exprt slice = convert_expression(json_member(expr, "slice"));

  if(value.is_nil() || slice.is_nil())
    return nil_exprt{};

  // PLR §6.3.2: a sequence (str, list, tuple) is indexed by an int; a
  // tagged index is its int (or bool) value, TypeError for any other type.
  if(
    is_python_value_type(slice.type()) &&
    (is_python_string_type(value.type()) || is_python_list_type(value.type()) ||
     is_python_tuple_type(value.type())))
    slice = tagged_int_value(slice);

  // String indexing: s[i] → s.data[i] as a single-char string struct
  if(is_python_string_type(value.type()))
  {
    // slice should be an integer index. If it isn't, the user
    // wrote something like `s["x"]` (a runtime TypeError in
    // Python) or our type tracking lost precision elsewhere.
    // Either way we should not produce a malformed if_exprt
    // here: nondet a sound python_string and emit a TypeError
    // property if the slice's static type is concretely not
    // an integer.
    bool slice_is_int =
      slice.type().id() == ID_signedbv || slice.type().id() == ID_unsignedbv ||
      slice.type().id() == ID_integer || slice.type().id() == ID_bool;
    if(!slice_is_int)
    {
      log_overapprox(
        "string subscript with non-integer index — emitting type-error "
        "property and returning nondet python_string");
      // (PLR 8.4: a TypeError the program may catch; uncaught, the
      // property)
      if(exception_is_caught("TypeError"))
        emit_conditional_exception(true_exprt{}, "TypeError");
      else
      {
        source_locationt tloc = get_location(expr);
        tloc.set_property_class("type-error");
        tloc.set_comment("string indices must be integers");
        code_assertt te{false_exprt{}};
        te.add_source_location() = tloc;
        pending_checks.push_back(std::move(te));
      }
      return side_effect_expr_nondett{python_string_type(), get_location(expr)};
    }
    // PLR §6.10.1: string subscript out-of-range raises IndexError. Set the
    // __exception_active flag and the exception type so try/except
    // IndexError catches the path; the downstream uncaught_exception
    // assertion catches the uncaught case.
    auto emit_index_error =
      [&](const exprt &adjusted_idx, const exprt &length, const typet &type)
    {
      const symbolt *exc_sym =
        symbol_table.lookup("python::__exception_active");
      if(exc_sym == nullptr)
        return;
      exprt in_range = and_exprt{
        binary_relation_exprt{adjusted_idx, ID_ge, safe_zero(type)},
        binary_relation_exprt{adjusted_idx, ID_lt, length}};
      exprt out_of_range = not_exprt{in_range};
      // The first exception raised wins.
      emit_conditional_exception(out_of_range, "IndexError");
    };
    if(use_smt_string_native)
    {
      // Native SMT-String back-end (Plan A): s[i] = str.substr(s, adj, 1),
      // where adj handles a negative index via str.len. Computed before any
      // struct member access (value is an SMT String, not a struct).
      exprt len_e = emit_string_int_function(
        ID_cprover_string_length_func, value, symbol_table, pending_checks);
      exprt idx64 = slice;
      if(idx64.type() != signedbv_typet{64})
        idx64 = safe_typecast(idx64, signedbv_typet{64});
      exprt adj = if_exprt{
        binary_relation_exprt{
          idx64, ID_lt, from_integer(0, signedbv_typet{64})},
        plus_exprt{len_e, idx64},
        idx64};
      emit_index_error(adj, len_e, adj.type());
      return string_substr(value, adj, from_integer(1, signedbv_typet{64}));
    }
    // A refined string's length counts bytes; beyond ASCII the index counts
    // characters (below).
    const exprt ascii = refined_is_ascii(value);
    std::vector<exprt> char_starts;
    exprt length = python_lift_to_index_domain(
      member_exprt{value, "length", signedbv_typet{64}}, slice.type());
    {
      auto known = extract_string_value(value);
      if(!known.has_value() && value.id() == ID_symbol)
      {
        auto it = string_constants.find(to_symbol_expr(value).get_identifier());
        if(it != string_constants.end())
          known = it->second;
      }
      if(known.has_value())
      {
        long long cp = 0;
        for(char c : *known)
        {
          const unsigned char uc = static_cast<unsigned char>(c);
          if(uc < 0x80 || uc >= 0xC0)
            ++cp;
        }
        length = from_integer(cp, length.type());
      }
      else
        length = typecast_exprt::conditional_cast(
          refined_code_point_count(value, get_location(expr), &char_starts),
          length.type());
    }
    // PLR §6.3.3: negative indices count from the end
    exprt adjusted_idx = if_exprt{
      binary_relation_exprt{slice, ID_lt, from_integer(0, slice.type())},
      plus_exprt{length, slice},
      slice};
    // Path-sensitive elision: if we're inside an `if s:` body
    // (string_min_lengths records `s` has at least 1 char) and
    // the index is a non-negative constant smaller than that
    // bound, the IndexError check is trivially safe.
    bool elide_str_idx_check = false;
    if(
      slice.is_constant() && value.id() == ID_symbol &&
      string_min_lengths.count(to_symbol_expr(value).get_identifier()) > 0)
    {
      mp_integer idx_val;
      if(!to_integer(to_constant_expr(slice), idx_val) && idx_val >= 0)
      {
        const mp_integer &min_len =
          string_min_lengths.at(to_symbol_expr(value).get_identifier());
        if(idx_val < min_len)
          elide_str_idx_check = true;
      }
    }
    if(!elide_str_idx_check)
      emit_index_error(adjusted_idx, length, slice.type());
    // Constant-string optimization for indexing
    {
      auto sv = extract_string_value(value);
      if(!sv.has_value() && value.id() == ID_symbol)
      {
        auto it = string_constants.find(to_symbol_expr(value).get_identifier());
        if(it != string_constants.end())
          sv = it->second;
      }
      if(sv.has_value())
      {
        auto nv = try_eval_double(adjusted_idx);
        if(nv.has_value())
        {
          int i = static_cast<int>(nv.value());
          // PLR §6.10.1: string indexing is by code point.
          // Walk the UTF-8 bytes counting code points; once
          // we hit code point i, return all its bytes.
          const std::string &s = sv.value();
          int cp_idx = 0;
          std::size_t byte_start = 0;
          while(byte_start < s.size())
          {
            unsigned char first = static_cast<unsigned char>(s[byte_start]);
            if(first < 0x80 || first >= 0xC0)
            {
              // Leading byte for code point cp_idx.
              if(cp_idx == i)
              {
                // Determine how many continuation bytes
                // follow (1-3 for 2-, 3-, 4-byte sequences).
                std::size_t cp_len = 1;
                while(byte_start + cp_len < s.size())
                {
                  unsigned char nb =
                    static_cast<unsigned char>(s[byte_start + cp_len]);
                  if(nb >= 0x80 && nb < 0xC0)
                    ++cp_len;
                  else
                    break;
                }
                return python_string_literal(s.substr(byte_start, cp_len));
              }
              ++cp_idx;
            }
            ++byte_start;
          }
        }
      }
    }
    // Non-constant indexing.
    //
    // We have two strategies:
    //
    // (a) Direct byte read via pointer arithmetic — read
    //     `*(value.data + i)` into a fresh local 1-byte array.
    //     Exact when value's content is a known byte array
    //     (constant string literal or string_constants-tracked
    //     symbol), since the .data pointer points to actual
    //     bytes the back-end can read.
    //
    // (b) Refined-string substring intrinsic — emit
    //     `cprover_string_substring(value, i, i+1)`. The solver
    //     registers the result as a substring of `value` via
    //     the universal axiom
    //       forall k < |res|. res[k] == value[start+k]
    //     so byte-level constraints from `assume(value == "abc")`
    //     propagate to value[i]. Required when value's content
    //     is symbolic (no known byte array) but the solver has
    //     constraints linking it to a known string.
    //
    // The two strategies serve different patterns:
    // - (a) handles `s = "Livros"; for i in range(len(s)): s[i].isalpha()`.
    //   Byte-level reads of the result struct hit memory that
    //   the back-end actually has bytes for.
    // - (b) handles `s = nondet_str(3); assume(s == "abc"); s[0] == "a"`.
    //   The result needs to satisfy solver-level constraints
    //   from the equality assumption.
    //
    // We pick (a) when value has a known byte array reachable
    // (constant struct content, or tracked via string_constants),
    // (b) otherwise.
    bool value_has_known_bytes = false;
    std::size_t known_bytes = 0;
    {
      auto sv = extract_string_value(value);
      if(!sv.has_value() && value.id() == ID_symbol)
      {
        auto it = string_constants.find(to_symbol_expr(value).get_identifier());
        if(it != string_constants.end())
          sv = it->second;
      }
      if(sv.has_value())
      {
        value_has_known_bytes = true;
        known_bytes = sv->size();
      }
    }
    // Beyond ASCII the byte at the index is not the character.
    if(!ascii.is_true())
    {
      const exprt any_char = bounded_nondet_string(get_location(expr));
      if(ascii.is_false() && char_starts.size() != 32)
        return any_char;
      value_has_known_bytes = false;
      const exprt byte_char = [&]() -> exprt
      {
        exprt src_struct =
          (value.id() == ID_struct && value.operands().size() == 2)
            ? value
            : exprt(struct_exprt{
                {member_exprt{value, "length", signedbv_typet{64}},
                 member_exprt{
                   value, "data", pointer_typet(unsignedbv_typet{8}, 64)}},
                value.type()});
        exprt start64 = adjusted_idx;
        if(start64.type() != signedbv_typet{64})
          start64 = safe_typecast(start64, signedbv_typet{64});
        return emit_string_function(
          ID_cprover_string_substring_func,
          {src_struct,
           start64,
           plus_exprt{start64, from_integer(1, signedbv_typet{64})}},
          symbol_table,
          pending_checks,
          loop_depth > 0,
          current_function);
      }();
      // Up to 32 bytes the character is exact: its first byte is the start
      // (refined_code_point_count's flags) with as many starts before it as
      // the index, and it spans one refined_utf8_step. Beyond 32 bytes the
      // character is nondet.
      exprt exact_char = any_char;
      if(char_starts.size() == 32)
      {
        const signedbv_typet i64{64};
        const exprt src_struct = string_struct_view(value);
        const exprt idx64 = typecast_exprt::conditional_cast(adjusted_idx, i64);
        static unsigned ctr = 0;
        auto fresh = [&](const std::string &stem, const typet &t)
        {
          const std::string nm = "__cp_" + stem + "_" + std::to_string(ctr++);
          const irep_idt id{qualify_name(nm)};
          symbolt sy{id, t, "python"};
          sy.base_name = nm;
          sy.is_lvalue = true;
          sy.is_state_var = true;
          symbol_table.add(sy);
          return symbol_table.lookup_ref(id).symbol_expr();
        };
        // A character has 1 to 4 bytes, so for a constant index k >= 0 it
        // starts at one of the bytes k to 4k (byte 0 for k = 0): only those
        // starts and the counts before them are needed.
        std::size_t lo_j = 0, hi_j = 32;
        bool first = false;
        if(slice.is_constant())
        {
          const auto k = numeric_cast<mp_integer>(to_constant_expr(slice));
          if(k.has_value() && *k >= 0 && *k < 32)
          {
            lo_j = numeric_cast_v<std::size_t>(*k);
            hi_j = 4 * lo_j + 1 < 32 ? 4 * lo_j + 1 : 32;
            first = lo_j == 0;
          }
        }
        // before_j: the number of starts before byte j
        std::vector<exprt> before;
        exprt count = from_integer(0, i64);
        for(std::size_t jj = 0; jj < hi_j && !first; ++jj)
        {
          const symbol_exprt bj = fresh("before", i64);
          pending_checks.push_back(code_frontend_assignt{bj, count});
          before.push_back(bj);
          count = plus_exprt{
            bj,
            if_exprt{
              char_starts[jj], from_integer(1, i64), from_integer(0, i64)}};
        }
        exprt pos = from_integer(0, i64);
        for(std::size_t jj = hi_j; !first && jj-- > lo_j;)
          pos = if_exprt{
            and_exprt{char_starts[jj], equal_exprt{before[jj], idx64}},
            from_integer(jj, i64),
            pos};
        const symbol_exprt start = fresh("off", i64);
        pending_checks.push_back(code_frontend_assignt{start, pos});
        const symbol_exprt width = refined_utf8_step(src_struct, start);
        const exprt chr = emit_string_function(
          ID_cprover_string_substring_func,
          {src_struct, start, plus_exprt{start, width}},
          symbol_table,
          pending_checks,
          loop_depth > 0,
          current_function);
        if(chr.type() == any_char.type())
          exact_char = if_exprt{
            binary_relation_exprt{
              member_exprt{src_struct, "length", i64},
              ID_le,
              from_integer(32, i64)},
            chr,
            any_char};
      }
      if(byte_char.type() == exact_char.type())
        return if_exprt{ascii, byte_char, exact_char};
      return exact_char;
    }
    if(value_has_known_bytes)
    {
      // Strategy (a): fresh-local 1-byte array backing.
      // We can't return a view {1, value.data + i} directly
      // because callers may return s[i] across stack frames
      // (e.g. `def last(a): return a[-1]`), where the source is
      // local to the callee — pointing into it would dangle.
      // The fresh-local backing means the returned char's bytes
      // are captured at the subscript point.
      member_exprt data_ptr(
        value, "data", pointer_typet(unsignedbv_typet{8}, 64));
      // An index out of range raises IndexError (above); reading out of
      // the bytes on that path would leave the string solver a byte it
      // cannot model, so read byte 0 instead.
      exprt read_idx = adjusted_idx;
      if(known_bytes > 0)
      {
        const exprt zero = from_integer(0, adjusted_idx.type());
        read_idx = if_exprt{
          and_exprt{
            binary_relation_exprt{adjusted_idx, ID_ge, zero},
            binary_relation_exprt{
              adjusted_idx,
              ID_lt,
              from_integer(known_bytes, adjusted_idx.type())}},
          adjusted_idx,
          zero};
      }
      dereference_exprt ch(plus_exprt(data_ptr, read_idx));
      exprt::operandst chars;
      chars.push_back(ch);
      array_typet at(unsignedbv_typet{8}, from_integer(1, signedbv_typet{64}));
      array_exprt arr(std::move(chars), at);
      exprt ptr = address_of_exprt(index_exprt(
        arr, from_integer(0, signedbv_typet{64}), unsignedbv_typet{8}));
      exprt len = from_integer(1, signedbv_typet{64});
      return struct_exprt({len, ptr}, python_string_type());
    }
    {
      // Strategy (b): substring intrinsic.
      exprt src_struct =
        (value.id() == ID_struct && value.operands().size() == 2)
          ? value
          : exprt(struct_exprt{
              {member_exprt{value, "length", signedbv_typet{64}},
               member_exprt{
                 value, "data", pointer_typet(unsignedbv_typet{8}, 64)}},
              value.type()});
      exprt start64 = adjusted_idx;
      if(start64.type() != signedbv_typet{64})
        start64 = safe_typecast(start64, signedbv_typet{64});
      exprt end64 = plus_exprt{start64, from_integer(1, signedbv_typet{64})};
      return emit_string_function(
        ID_cprover_string_substring_func,
        {src_struct, start64, end64},
        symbol_table,
        pending_checks,
        loop_depth > 0,
        current_function);
    }
    typet str_type = python_string_type();
    const auto &data_type = array_typet(
      unsignedbv_typet{8},
      from_integer(PYTHON_MAX_STRING_LENGTH, signedbv_typet{64}));

    member_exprt data{value, "data", data_type};
    index_exprt char_val{data, adjusted_idx};

    // Build a single-character string struct
    exprt::operandst chars;
    chars.push_back(char_val);
    while(chars.size() < PYTHON_MAX_STRING_LENGTH)
      chars.push_back(from_integer(0, unsignedbv_typet{8}));

    array_exprt data_expr{std::move(chars), data_type};
    // i64: structural metadata (see python_list_type's invariant note).
    exprt length_expr = from_integer(1, signedbv_typet{64});

    struct_exprt result{{length_expr, data_expr}, str_type};
    return std::move(result);
  }

  // Array/list indexing
  if(is_python_list_type(value.type()))
  {
    // PLR §6.3.2: a tagged index is an int or a bool at run time; any
    // other type raises TypeError (tagged_int_value). Reading __int_val
    // whatever the tag indexed by 0 for True and missed the TypeError of
    // a float index (false proofs).
    if(is_python_value_type(slice.type()))
      slice = tagged_int_value(slice);
    // PLR §6.3.2: Non-integer index → TypeError
    if(
      slice.type().id() != ID_signedbv && slice.type().id() != ID_unsignedbv &&
      slice.type().id() != ID_integer && slice.type().id() != ID_bool)
    {
      pending_checks.push_back(raise_if(true_exprt{}, "TypeError"));
      return from_integer(0, python_int_type());
    }
    exprt length = python_lift_to_index_domain(
      member_exprt{value, "length", signedbv_typet{64}}, slice.type());

    // PLR §6.3.2: Subscriptions — negative indices count from the end.
    // Handle negative indices: lst[-1] → lst[len-1]
    exprt effective_idx = slice;
    if(slice.is_constant())
    {
      mp_integer idx_val;
      if(!to_integer(to_constant_expr(slice), idx_val) && idx_val < 0)
        effective_idx = plus_exprt{length, slice};
    }
    else
    {
      // Runtime: if idx < 0 then idx + length else idx
      effective_idx = if_exprt{
        binary_relation_exprt{slice, ID_lt, safe_zero(slice.type())},
        plus_exprt{length, slice},
        slice};
    }

    // Path-sensitive list-length idiom: when we're inside a
    // short-circuiting 'and' whose first operand asserts
    // len(L) >= N (or one of the equivalent forms recognised
    // in convert_bool_op), and the subscript index is a
    // non-negative constant < N, the IndexError check is
    // trivially safe and we elide it. Without this, the check
    // would fire unconditionally at conversion time, before
    // the and-test's path constraint reaches the solver.
    bool elide_idx_check = false;
    if(
      slice.is_constant() && value.id() == ID_symbol &&
      list_min_lengths.count(to_symbol_expr(value).get_identifier()) > 0)
    {
      mp_integer idx_val;
      if(!to_integer(to_constant_expr(slice), idx_val) && idx_val >= 0)
      {
        const mp_integer &min_len =
          list_min_lengths.at(to_symbol_expr(value).get_identifier());
        if(idx_val < min_len)
          elide_idx_check = true;
      }
    }

    if(!elide_idx_check)
    {
      // PLR §6.10.1: list subscript out-of-range raises
      // IndexError. Set the __exception_active flag and
      // exception type so try/except IndexError catches it.
      const symbolt *exc_sym =
        symbol_table.lookup("python::__exception_active");
      if(exc_sym != nullptr)
      {
        exprt in_range = and_exprt{
          binary_relation_exprt{
            effective_idx, ID_ge, safe_zero(effective_idx.type())},
          binary_relation_exprt{effective_idx, ID_lt, length}};
        exprt out_of_range = not_exprt{in_range};
        // The first exception raised wins.
        emit_conditional_exception(out_of_range, "IndexError");
      }
    }

    const auto &st = to_struct_type(value.type());
    const auto &data_type = to_array_type(st.components()[1].type());
    member_exprt data{value, "data", data_type};
    // Access-level capacity catch-all: the (normalized) index must lie within
    // the modelled data array, whatever path produced this list. Without it,
    // an over-capacity list (e.g. from `+=`/`*=`/`list(iterable)`) reads
    // unmodelled nondet data silently. data_type.size() is the *actual* array
    // size, so a grown literal array is allowed.
    if(data_type.size().is_constant())
    {
      mp_integer cap;
      if(!to_integer(to_constant_expr(data_type.size()), cap))
        emit_index_capacity_guard(
          pending_checks,
          effective_idx,
          length,
          cap.to_long(),
          get_location(expr));
    }
    return index_exprt{data, effective_idx};
  }

  // Tuple indexing with constant index
  if(is_python_tuple_type(value.type()))
  {
    // Try to fold the index, including unary-minus over a constant.
    auto fv = try_eval_double(slice);
    if(fv.has_value() && *fv == std::floor(*fv))
    {
      mp_integer idx{(long long)*fv};
      const auto &st = to_struct_type(value.type());
      // Compute tuple length from struct components (named _0, _1...).
      std::size_t tup_len = 0;
      for(const auto &c : st.components())
      {
        std::string n = id2string(c.get_name());
        if(n.size() > 1 && n[0] == '_' && std::isdigit((unsigned char)n[1]))
          tup_len++;
      }
      if(idx < 0)
        idx += mp_integer{(long long)tup_len};
      // PLR §6.3.2: a constant tuple index outside [0, len) is a definite
      // IndexError ('tuple index out of range') -- e.g. `(1, 2)[9]`. (list/str
      // OOB are bounds-checked elsewhere; the fixed-tuple struct had no such
      // check, so an OOB constant index fell through to a nondet read.)
      if(idx < 0 || idx >= mp_integer{(long long)tup_len})
      {
        emit_conditional_exception(true_exprt{}, "IndexError");
        return side_effect_expr_nondett{
          python_value_type(), get_location(expr)};
      }
      std::string field = "_" + integer2string(idx);
      if(st.has_component(field))
        return member_exprt{value, field, st.get_component(field).type()};
    }
    if(slice.is_constant())
    {
      mp_integer idx;
      if(!to_integer(to_constant_expr(slice), idx))
      {
        const auto &st = to_struct_type(value.type());
        std::string field = "_" + integer2string(idx);
        if(st.has_component(field))
          return member_exprt{value, field, st.get_component(field).type()};
      }
    }
    // PLR 6.3.2: a tuple index is an int (a bool is one: `(-1, 1)[b]`); a
    // runtime-typed index by its tag, a TypeError for another type. Read
    // once (PLR 6.3.4), as an int of 64 bits.
    {
      exprt ix = slice;
      if(is_python_value_type(ix.type()))
      {
        ix = evaluate_once(ix);
        emit_conditional_exception(
          not_exprt{or_exprt{
            python_value_is(ix, python_type_tagt::INT),
            python_value_is(ix, python_type_tagt::BOOL)}},
          "TypeError");
        ix = if_exprt{
          python_value_is(ix, python_type_tagt::BOOL),
          typecast_exprt{python_value_bool(ix), signedbv_typet{64}},
          typecast_exprt::conditional_cast(
            python_value_int(ix), signedbv_typet{64})};
      }
      else if(ix.type().id() == ID_bool || ix.type().id() == ID_c_bool)
        ix = typecast_exprt{ix, signedbv_typet{64}};
      else if(ix.type().id() == ID_signedbv || ix.type().id() == ID_integer)
        ix = typecast_exprt::conditional_cast(ix, signedbv_typet{64});
      else
      {
        emit_conditional_exception(true_exprt{}, "TypeError");
        return side_effect_expr_nondett{
          python_value_type(), get_location(expr)};
      }
      if(has_subexpr(ix, ID_side_effect))
        ix = evaluate_once(ix);
      slice = ix;
    }
    // PLR §6.3.2: a NON-constant tuple index still has a statically KNOWN tuple
    // arity, so emit the same symbolic IndexError bounds check lists use --
    // `t[i]` with i outside [-len, len) raises IndexError. Previously this
    // branch returned nondet with NO bounds check, so a computed OOB index
    // (e.g. `t[sum(xs)]`) false-proved SUCCESSFUL. Found by the property-based
    // random fuzzer (21 of 25 false proofs).
    {
      const auto &st = to_struct_type(value.type());
      std::size_t tup_len = 0;
      for(const auto &c : st.components())
      {
        std::string n = id2string(c.get_name());
        if(n.size() > 1 && n[0] == '_' && std::isdigit((unsigned char)n[1]))
          tup_len++;
      }
      const symbolt *exc_sym =
        symbol_table.lookup("python::__exception_active");
      if(exc_sym != nullptr)
      {
        // Normalise negatives (idx + len) then require 0 <= eff < len.
        exprt len_e = from_integer(tup_len, slice.type());
        exprt eff = if_exprt{
          binary_relation_exprt{slice, ID_lt, safe_zero(slice.type())},
          plus_exprt{len_e, slice},
          slice};
        exprt in_range = and_exprt{
          binary_relation_exprt{eff, ID_ge, safe_zero(eff.type())},
          binary_relation_exprt{eff, ID_lt, from_integer(tup_len, eff.type())}};
        exprt out_of_range = not_exprt{in_range};
        // The first exception raised wins.
        emit_conditional_exception(out_of_range, "IndexError");
      }
    }
    // The element the index selects (the out-of-range path raised above):
    // of the items' type when they have one, else tagged.
    {
      const exprt tup =
        has_subexpr(value, ID_side_effect) ? evaluate_once(value) : value;
      const auto &st = to_struct_type(tup.type());
      std::vector<exprt> items;
      for(std::size_t k = 0;; ++k)
      {
        const std::string field = "_" + std::to_string(k);
        if(!st.has_component(field))
          break;
        items.push_back(
          member_exprt{tup, field, st.get_component(field).type()});
      }
      if(!items.empty())
      {
        bool same = true;
        for(const auto &i : items)
          same = same && i.type() == items.front().type();
        if(!same)
          for(auto &i : items)
            if(!is_python_value_type(i.type()))
              i = wrap_value(i);
        const exprt len = from_integer(items.size(), signedbv_typet{64});
        const exprt eff = if_exprt{
          binary_relation_exprt{slice, ID_lt, from_integer(0, slice.type())},
          plus_exprt{slice, len},
          slice};
        exprt r = items.back();
        for(std::size_t k = items.size() - 1; k-- > 0;)
          r = if_exprt{
            equal_exprt{eff, from_integer(k, signedbv_typet{64})}, items[k], r};
        return r;
      }
    }
    return side_effect_expr_nondett{python_value_type(), get_location(expr)};
  }

  // Tagged union subscript: dispatch on the subscript type. An integer
  // index targets the LIST tag; a string key targets the DICT tag. (Blindly
  // taking the list path for a string key indexed a list array with a string,
  // forcing an unsound smt_string->int cast on the index.)
  // A runtime-typed receiver that may hold a str (PLR 6.3.2: s[i], s[a:b]):
  // apply the str subscript to its string field under the STR tag, and
  // the container/object handling below otherwise. Without this, indexing
  // or slicing a str that reached here as a python_value (an element of an
  // untyped container, an unannotated parameter) read the list slot or
  // returned an unconstrained value. The str conversion's own checks
  // (IndexError, ...) are guarded by the tag.
  if(
    is_python_value_type(value.type()) && pv_subscript_receiver != value &&
    has_subexpr(value, ID_side_effect))
  {
    // Both arms below read the receiver: evaluate it once (a call in it,
    // e.g. a __getitem__ on an untyped object, ran twice).
    static unsigned rcv_ctr = 0;
    const std::string rn = "__pv_rcv_" + std::to_string(rcv_ctr++);
    const irep_idt rid{qualify_name(rn)};
    if(symbol_table.lookup(rid) == nullptr)
    {
      symbolt rs{rid, value.type(), "python"};
      rs.base_name = rn;
      rs.is_lvalue = true;
      rs.is_state_var = true;
      rs.is_static_lifetime = current_function.empty();
      symbol_table.add(rs);
    }
    const symbol_exprt rv = symbol_table.lookup_ref(rid).symbol_expr();
    pending_checks.push_back(code_frontend_assignt{rv, value});
    value = rv;
  }
  if(is_python_value_type(value.type()) && pv_subscript_receiver != value)
  {
    const exprt is_str = python_value_is(value, python_type_tagt::STR);
    const exprt saved_receiver = pv_subscript_receiver;
    const std::size_t pc0 = pending_checks.size();
    pv_subscript_receiver = value;
    // On paths where the value is not a str its string field is
    // unconstrained; the string solver would still reason about it (an
    // unconstrained length made its lemmas unflattenable). Use the empty
    // string there: the arm's result is not selected on those paths.
    const exprt str_view = if_exprt{
      is_str,
      python_value_str(value),
      safe_zero(python_value_str(value).type())};
    exprt str_res = convert_subscript_of(expr, str_view);
    std::vector<codet> str_checks(
      pending_checks.begin() + pc0, pending_checks.end());
    pending_checks.erase(pending_checks.begin() + pc0, pending_checks.end());
    exprt other_res = convert_subscript_of(expr, value);
    pv_subscript_receiver = saved_receiver;
    // The index expression is converted once per arm; a call in it would
    // be duplicated (and a call inside a conditional arm is not lowered),
    // so keep the previous single-arm handling then.
    auto has_call = [](const exprt &e)
    {
      return has_subexpr(
        e,
        [](const exprt &n)
        {
          return n.id() == ID_side_effect &&
                 n.get(ID_statement) == ID_function_call;
        });
    };
    if(
      str_res.is_nil() || other_res.is_nil() || has_call(str_res) ||
      has_call(other_res))
      return other_res;
    if(!str_checks.empty())
    {
      // Declarations stay outside the guard: a DECL inside the guarded
      // block would be scoped to it, and the result read after the block
      // would be dead.
      code_blockt guarded;
      for(auto &c : str_checks)
      {
        if(c.get_statement() == ID_decl)
          pending_checks.push_back(std::move(c));
        else
          guarded.add(std::move(c));
      }
      pending_checks.push_back(code_ifthenelset{is_str, std::move(guarded)});
    }
    if(!is_python_value_type(str_res.type()))
      str_res = wrap_value(str_res);
    if(!is_python_value_type(other_res.type()))
      other_res = wrap_value(other_res);
    return if_exprt{is_str, std::move(str_res), std::move(other_res)};
  }

  if(is_python_value_type(value.type()))
  {
    // PLR §6.3.2: subscripting a value whose runtime tag is NOT a
    // subscriptable type (int/float/bool/complex/set/closure) raises
    // TypeError ("'X' object is not subscriptable"). The list-slot read
    // below assumed the LIST tag unconditionally, so e.g.
    // `def first(xs): return xs[0]` called as `first(5)` silently read
    // garbage instead of raising. Emit a tag obligation: the tag must be a
    // container (STR/LIST/DICT) or a CLASS instance whose class actually
    // defines __getitem__ -- dispatched on per-instance class identity
    // (__class_tag through __class_ptr; see plan §1 per-instance
    // provenance). A blanket CLASS disjunct was a FALSE PROOF: an instance
    // of a class WITHOUT __getitem__ satisfied the obligation and silently
    // took the garbage list-slot read, where CPython raises TypeError.
    // NONE is already handled (TypeError) at the top of this function.
    std::vector<std::string> subscript_owners;
    for(const auto &p : class_types)
      if(
        symbol_table.lookup(irep_idt{"python::" + p.first + "::__getitem__"}) !=
        nullptr)
        subscript_owners.push_back(p.first);
    exprt subscriptable = or_exprt{
      or_exprt{
        python_value_is(value, python_type_tagt::STR),
        python_value_is(value, python_type_tagt::LIST)},
      or_exprt{
        or_exprt{
          python_value_is(value, python_type_tagt::DICT),
          python_value_is_class_of(value, subscript_owners)},
        // PLR §6.10: a boxed tuple IS subscriptable (a plain/forward-ref-
        // annotated tuple param, or a variadic `tuple[int,...]`, flows here as
        // a TUPLE-tagged python_value). Omitting it raised a spurious
        // "not subscriptable" TypeError -- a false alarm.
        python_value_is(value, python_type_tagt::TUPLE)}};
    // PLR §8.4: this TypeError is CATCHABLE. When an enclosing handler catches
    // TypeError (incl. `except Exception`), raise it through the exception
    // machinery so the program's own handling runs (a hard ASSERT here
    // false-alarmed on the real-world corpus's `try: ... except Exception`
    // shape). With no enclosing handler it remains a definite property.
    if(exception_is_caught("TypeError"))
      emit_conditional_exception(not_exprt{subscriptable}, "TypeError");
    else
      add_check(
        subscriptable,
        "python-type-error",
        "object is not subscriptable (TypeError)",
        get_location(expr));
    // pv-CLASS __getitem__ dispatch (PLR §3.3.1): a class instance boxed in a
    // python_value dispatches __getitem__ on subscript (the boto3 stub
    // response-object shape; chained `r["A"]["B"]`, and `r["A"][0]` with an
    // int key). Single user-class owner only; the KEY binds by shape (no
    // annotation obligation -- it is not an annotated call argument). Used as
    // the fallback arm of BOTH the int-key LIST read and the string-key path,
    // guarded by the CLASS tag; anything else stays the sound nondet.
    auto class_getitem_or_nondet = [&]() -> exprt
    {
      exprt fallback =
        side_effect_expr_nondett{python_value_type(), get_location(expr)};
      std::vector<std::string> gi_owners;
      for(const auto &p : class_types)
        if(
          symbol_table.lookup(
            irep_idt{"python::" + p.first + "::__getitem__"}) != nullptr)
          gi_owners.push_back(p.first);
      if(gi_owners.size() != 1)
        return fallback;
      const symbolt &gs = symbol_table.lookup_ref(
        irep_idt{"python::" + gi_owners[0] + "::__getitem__"});
      if(gs.type.id() != ID_code)
        return fallback;
      const code_typet &gt = to_code_type(gs.type);
      const typet &cls_t = class_types.at(gi_owners[0]);
      exprt self_ptr =
        typecast_exprt{python_value_class_ptr(value), pointer_typet{cls_t, 64}};
      exprt key_arg = slice;
      if(gt.parameters().size() >= 2)
      {
        const typet &kt = gt.parameters()[1].type();
        if(is_python_value_type(kt) && !is_python_value_type(slice.type()))
          key_arg = wrap_value(slice);
        else if(kt != slice.type())
          key_arg = safe_typecast(slice, kt);
      }
      side_effect_expr_function_callt gi_call{
        gs.symbol_expr(),
        {self_ptr, key_arg},
        gt.return_type(),
        get_location(expr)};
      // Materialise the call into a temp FIRST: a side_effect function call
      // nested inside an if_exprt arm is never lowered by goto-convert (the
      // mundane bug behind several reverted dispatch attempts) -- the ternary
      // must select between SYMBOLS.
      static unsigned gi_tmp_ctr = 0;
      const std::string gtn = "__getitem_disp_" + std::to_string(gi_tmp_ctr++);
      const irep_idt gtid{qualify_name(gtn)};
      if(symbol_table.lookup(gtid) == nullptr)
      {
        symbolt ts{gtid, gt.return_type(), "python"};
        ts.base_name = gtn;
        ts.is_lvalue = true;
        ts.is_state_var = true;
        ts.is_static_lifetime = current_function.empty();
        symbol_table.add(ts);
      }
      symbol_exprt gtsym = symbol_table.lookup_ref(gtid).symbol_expr();
      // Call it only when the value is an instance of the class: on other
      // runtime types the call would run the method on a reinterpreted
      // object (its effects and exceptions leaked into every path).
      pending_checks.push_back(code_ifthenelset{
        python_value_is_class_of(value, gi_owners),
        code_frontend_assignt{gtsym, gi_call}});
      // Box the result by ITS type (a list return is a LIST, an int an
      // INT, ...): boxing every return as CLASS made `t[k][0]` on a
      // returned list a TypeError.
      exprt res = is_python_value_type(gt.return_type()) ? exprt{gtsym}
                                                         : wrap_value(gtsym);
      return if_exprt{
        python_value_is_class_of(value, gi_owners),
        std::move(res),
        std::move(fallback)};
    };
    const bool int_slice =
      slice.type().id() == ID_signedbv || slice.type().id() == ID_unsignedbv ||
      slice.type().id() == ID_integer || slice.type() == python_int_type();
    // PLR 6.3.2: by the runtime type of the value and of the key: a str key
    // of a sequence raises TypeError; an int (or slice) key of a dict is
    // looked up in a dict whose key layout is not known here (it may
    // raise KeyError; it gave some value); an int index of a str beyond
    // its length raises IndexError
    {
      const bool str_key = is_python_string_type(slice.type()) ||
                           extract_string_value(slice).has_value();
      const bool slice_key = is_node_type(json_member(expr, "slice"), "Slice");
      if(str_key)
        emit_conditional_exception(
          or_exprt{
            python_value_is_sequence(value),
            python_value_is(value, python_type_tagt::STR)},
          "TypeError");
      if(int_slice && !slice_key)
        emit_conditional_exception(
          and_exprt{
            python_value_is(value, python_type_tagt::DICT),
            side_effect_expr_nondett{bool_typet{}, get_location(expr)}},
          "KeyError");
      // (PLR 3.2: a slice is no key of a dict the model holds, 3.12 hashes
      // slices)
      if(slice_key)
        emit_conditional_exception(
          python_value_is(value, python_type_tagt::DICT), "KeyError");
      // (a slice never raises IndexError)
      if(int_slice && !slice_key)
      {
        const signedbv_typet i64{64};
        exprt slen = native_or_member_string_length(python_value_str(value));
        if(slen.type() != i64)
          slen = typecast_exprt{slen, i64};
        const exprt idx =
          slice.type() == i64 ? slice : typecast_exprt{slice, i64};
        emit_conditional_exception(
          and_exprt{
            python_value_is(value, python_type_tagt::STR),
            or_exprt{
              binary_relation_exprt{idx, ID_ge, slen},
              binary_relation_exprt{
                plus_exprt{idx, slen}, ID_lt, from_integer(0, i64)}}},
          "IndexError");
      }
    }
    if(int_slice)
    {
      exprt list_val = python_value_list(value);
      if(is_python_list_type(list_val.type()))
      {
        const auto &list_st = to_struct_type(list_val.type());
        const auto &data_type = to_array_type(list_st.components()[1].type());
        member_exprt data{list_val, "data", data_type};
        // A list or a tuple (box_tuple) is read through the list slot; any
        // other tag gives some element (or a class's __getitem__).
        // PLR 6.3.2: a negative index counts from the end; an index out
        // of range raises IndexError.
        const signedbv_typet i64{64};
        const exprt idx =
          slice.type() == i64 ? slice : safe_typecast(slice, i64);
        const member_exprt len{list_val, "length", i64};
        const exprt norm = if_exprt{
          binary_relation_exprt{idx, ID_lt, from_integer(0, i64)},
          plus_exprt{idx, len},
          idx};
        const exprt is_list = python_value_is_sequence(value);
        emit_conditional_exception(
          and_exprt{
            is_list,
            or_exprt{
              binary_relation_exprt{norm, ID_lt, from_integer(0, i64)},
              binary_relation_exprt{norm, ID_ge, len}}},
          "IndexError");
        return if_exprt{
          is_list, index_exprt{data, norm}, class_getitem_or_nondet()};
      }
    }
    // PLR §6.3.2: string key on a python_value with the DICT tag — read
    // the value slot precisely. The boxed dict travels as __class_ptr →
    // dict[str, python_value] (the same layout the In/NotIn membership
    // dispatch assumes). Previously this fell through to the sound
    // nondet, so ANY read from a dict that crossed a call boundary
    // (`def f(params): params["Bucket"]` — the boto3 stub shape) lost
    // the value: every downstream comparison became vacuous. Scan the
    // keys under the length guard and select the matching value; a
    // missing key raises KeyError.
    {
      exprt key_item = slice;
      if(!is_python_string_type(key_item.type()))
      {
        if(is_python_value_type(key_item.type()))
          key_item = unwrap_value(key_item, python_string_type());
        else
        {
          auto sv = extract_string_value(key_item);
          if(sv.has_value())
            key_item = build_string_struct(sv.value());
        }
      }
      if(is_python_string_type(key_item.type()))
      {
        const typet dict_st_layout = canonical_str_dict_type();
        pointer_typet dict_ptr_type{dict_st_layout, 64};
        exprt class_ptr = python_value_class_ptr(value);
        dereference_exprt dict_val{typecast_exprt{class_ptr, dict_ptr_type}};
        member_exprt dict_len{dict_val, "length", signedbv_typet{64}};
        const auto &dict_comps = to_struct_type(dict_st_layout).components();
        member_exprt dict_keys{dict_val, "keys", dict_comps[1].type()};
        member_exprt dict_vals{dict_val, "values", dict_comps[2].type()};
        exprt result{
          side_effect_expr_nondett{python_value_type(), get_location(expr)}};
        // Materialise the nondet fallback into a temp so it appears once.
        static unsigned dr_tmp_ctr = 0;
        const std::string drn = "__dictread_nd_" + std::to_string(dr_tmp_ctr++);
        const irep_idt drid{qualify_name(drn)};
        if(symbol_table.lookup(drid) == nullptr)
        {
          symbolt ts{drid, python_value_type(), "python"};
          ts.base_name = drn;
          ts.is_lvalue = true;
          ts.is_state_var = true;
          ts.is_static_lifetime = current_function.empty();
          symbol_table.add(ts);
        }
        symbol_exprt drsym = symbol_table.lookup_ref(drid).symbol_expr();
        pending_checks.push_back(code_frontend_assignt{drsym, result});
        exprt selected{drsym};
        exprt::operandst found_any;
        const std::size_t pc_scan = pending_checks.size();
        for(std::size_t i = 0; i < PYTHON_MAX_DICT_SIZE; i++)
        {
          exprt idx = from_integer(i, signedbv_typet{64});
          exprt in_range = binary_relation_exprt{idx, ID_lt, dict_len};
          exprt key_at = python_dict_unbox_key(index_exprt{dict_keys, idx});
          exprt key_eq = emit_string_bool_function(
            ID_cprover_string_equal_func,
            key_at,
            key_item,
            symbol_table,
            pending_checks);
          if(key_eq.type() != bool_typet{})
            key_eq = typecast_exprt{std::move(key_eq), bool_typet{}};
          found_any.push_back(and_exprt{in_range, key_eq});
          selected = if_exprt{
            and_exprt{in_range, key_eq},
            index_exprt{dict_vals, idx},
            std::move(selected)};
        }
        // Read through the dict view only on paths where the value is a
        // dict: a guarded statement, so that symbolic execution does not
        // dereference a class instance (or any other object behind the
        // shared pointer field) as a dict where the runtime type is
        // known to differ -- the reinterpretation broke the solver
        // ("array too large for flattening").
        static unsigned dsel_ctr = 0;
        const std::string dsn = "__dict_sel_" + std::to_string(dsel_ctr++);
        const irep_idt dsid{qualify_name(dsn)};
        if(symbol_table.lookup(dsid) == nullptr)
        {
          symbolt ts{dsid, python_value_type(), "python"};
          ts.base_name = dsn;
          ts.is_lvalue = true;
          ts.is_state_var = true;
          ts.is_static_lifetime = current_function.empty();
          symbol_table.add(ts);
        }
        const symbol_exprt dssym = symbol_table.lookup_ref(dsid).symbol_expr();
        // The key comparisons the scan emitted belong under the guard too.
        code_blockt dict_read;
        for(std::size_t i = pc_scan; i < pending_checks.size(); ++i)
          dict_read.add(std::move(pending_checks[i]));
        pending_checks.erase(
          pending_checks.begin() + pc_scan, pending_checks.end());
        dict_read.add(code_frontend_assignt{dssym, std::move(selected)});
        // PLR 6.3.2 / dict.__getitem__: a missing key raises KeyError.
        const std::string dfn = "__dict_found_" + std::to_string(dsel_ctr);
        const irep_idt dfid{qualify_name(dfn)};
        if(symbol_table.lookup(dfid) == nullptr)
        {
          symbolt fs{dfid, bool_typet{}, "python"};
          fs.base_name = dfn;
          fs.is_lvalue = true;
          fs.is_state_var = true;
          fs.is_static_lifetime = current_function.empty();
          symbol_table.add(fs);
        }
        const symbol_exprt found = symbol_table.lookup_ref(dfid).symbol_expr();
        dict_read.add(code_frontend_assignt{found, disjunction(found_any)});
        pending_checks.push_back(code_frontend_assignt{dssym, drsym});
        pending_checks.push_back(code_frontend_assignt{found, true_exprt{}});
        pending_checks.push_back(code_ifthenelset{
          python_value_is(value, python_type_tagt::DICT),
          std::move(dict_read)});
        emit_conditional_exception(
          and_exprt{
            python_value_is(value, python_type_tagt::DICT), not_exprt{found}},
          "KeyError");
        return if_exprt{
          python_value_is(value, python_type_tagt::DICT),
          dssym,
          class_getitem_or_nondet()};
      }
    }
    return class_getitem_or_nondet();
  }

  // PLR §6.3.2: subscripting a value of a concrete non-subscriptable scalar
  // type (int/float/bool) is a DEFINITE TypeError ("'int' object is not
  // subscriptable"). Reaching here with such a receiver (e.g. an unannotated
  // parameter inferred as int, called as `first(5); xs[0]`) previously fell
  // through to a silent nondet. The type is statically known, so assert false.
  if(
    value.type().id() == ID_signedbv || value.type().id() == ID_unsignedbv ||
    value.type().id() == ID_integer || value.type().id() == ID_floatbv ||
    value.type().id() == ID_bool || value.type() == python_int_type())
  {
    // PLR §8.4: catchable when an enclosing handler covers TypeError (see the
    // python_value case above); definite property otherwise.
    if(exception_is_caught("TypeError"))
      emit_conditional_exception(true_exprt{}, "TypeError");
    else
      add_check(
        false_exprt{},
        "python-type-error",
        "object is not subscriptable (TypeError)",
        get_location(expr));
  }

  log_overapprox("Subscript: unsupported operand type, using nondet");
  // Returning nil_exprt would propagate as a malformed argument
  // into downstream function calls (CBMC SSA's equal_exprt,
  // if_exprt invariants). Sound over-approximation: nondet of
  // python_value (the most general Python type).
  return side_effect_expr_nondett{python_value_type(), get_location(expr)};
}

// PLR §6.2.5: List, set and tuple displays
// "A tuple display yields a new tuple object."
exprt python_convertert::convert_tuple(const jsont &expr)
{
  const jsont &elts = json_member(expr, "elts");
  if(!elts.is_array())
    return nil_exprt{};

  exprt::operandst elements;
  std::vector<typet> element_types;
  for(const auto &elt : as_array(elts))
  {
    // PLR 6.16: the elements are evaluated left to right
    const std::size_t before_elt = pending_checks.size();
    exprt e = convert_expression(elt);
    {
      std::vector<exprt *> earlier;
      for(auto &x : elements)
        earlier.push_back(&x);
      keep_earlier_operands(earlier, before_elt);
    }
    if(e.is_nil())
      return nil_exprt{};
    // PLR 3.1: a tuple holds references. A list held by pointer at every
    // slot of its class is the tuple's element itself (its pointer,
    // boxed); another list or dict (a display, say) is boxed into an object
    // of its own, which every copy of the tuple refers to (held by value,
    // `x, y = t; x.append(1)` changed a copy).
    // (a tuple held as a list, *args: boxed with the TUPLE tag)
    const bool list_tuple = is_python_list_type(e.type()) &&
                            builtin_operand_kind(e) == builtin_kindt::TUPLE;
    if(
      escaped_heap_object(e) || is_python_list_type(e.type()) ||
      is_python_dict_type(e.type()))
      e = wrap_value(e);
    if(list_tuple)
    {
      static unsigned lt_ctr = 0;
      const std::string tn = "__tuple_of_list_" + std::to_string(lt_ctr++);
      const irep_idt tid{qualify_name(tn)};
      symbolt ts{tid, python_value_type(), "python"};
      ts.base_name = tn;
      ts.is_lvalue = true;
      ts.is_state_var = true;
      ts.is_static_lifetime = current_function.empty();
      symbol_table.add(ts);
      const symbol_exprt t = symbol_table.lookup_ref(tid).symbol_expr();
      pending_checks.push_back(code_frontend_assignt{t, e});
      pending_checks.push_back(code_frontend_assignt{
        python_value_tag(t),
        from_integer(
          static_cast<int>(python_type_tagt::TUPLE),
          python_value_tag(t).type())});
      e = t;
    }
    element_types.push_back(e.type());
    elements.push_back(e);
  }

  struct_typet tuple_type = python_tuple_type(element_types);
  return struct_exprt{std::move(elements), tuple_type};
}

// PLR §6.2.5: List displays
// "A list display yields a new list object, the contents being specified
// by either a list of expressions or a comprehension."
exprt python_convertert::convert_list(const jsont &expr)
{
  const jsont &elts = json_member(expr, "elts");
  if(!elts.is_array())
    return nil_exprt{};

  // Collect elements and determine element type from first element
  exprt::operandst elements;
  for(const auto &elt : as_array(elts))
  {
    // PEP 448: iterable unpacking — [*a, 3, 4]. If the
    // starred expression wraps a list literal whose length
    // is known at conversion time, splice its elements
    // directly. Otherwise over-approximate by skipping the
    // starred element (sound — the resulting list is a
    // subset of what runtime would produce).
    if(is_node_type(elt, "Starred"))
    {
      const jsont &inner = json_member(elt, "value");
      exprt inner_expr = convert_expression(inner);
      if(inner_expr.is_nil())
        return nil_exprt{};

      const exprt *lit = nullptr;
      if(inner_expr.id() == ID_struct && inner_expr.operands().size() >= 2)
        lit = &inner_expr;
      else if(inner_expr.id() == ID_symbol)
      {
        auto it =
          list_literals.find(to_symbol_expr(inner_expr).get_identifier());
        if(it != list_literals.end())
          lit = &it->second;
      }
      if(
        lit != nullptr && lit->operands().size() >= 2 &&
        lit->operands()[0].is_constant())
      {
        mp_integer len_val;
        if(!to_integer(to_constant_expr(lit->operands()[0]), len_val))
        {
          const exprt &data_arr = lit->operands()[1];
          std::size_t n = len_val.to_ulong();
          for(std::size_t i = 0; i < n && i < data_arr.operands().size(); i++)
            elements.push_back(data_arr.operands()[i]);
          continue;
        }
      }
      log_overapprox(
        "PEP 448 iterable unpacking of non-literal list — skipping");
      continue;
    }

    // PLR §3.1: if the element is a Name that resolves to an
    // escaped list/dict-typed symbol (i.e. a name that we promoted
    // to `list[python_value]` / `dict[str, python_value]` storage),
    // wrap it as `make_python_value(LIST_or_DICT, &symbol)` —
    // pointing to the original symbol's storage, NOT a struct copy.
    // This makes `outer = [inner]; outer[0][0] = 99` write through
    // to inner.data[0].
    if(is_node_type(elt, "Name"))
    {
      std::string en = json_string(json_member(elt, "id"));
      irep_idt eq{qualify_name(en)};
      if(escaped_mutables.count(eq) > 0)
      {
        const symbolt *esym = symbol_table.lookup(eq);
        if(esym != nullptr)
        {
          if(is_python_list_type(esym->type))
          {
            // (a set held as a list has no boxed form by reference: see
            // wrap_value)
            const std::string kind = known_container_kind(esym->symbol_expr());
            if(
              may_be_list_backed_set(esym->symbol_expr()) || kind == "set" ||
              kind == "frozenset")
            {
              source_locationt nloc = current_statement_location;
              nloc.set_property_class("python-not-encoded");
              nloc.set_comment(
                "a set of other elements than small ints held as a value of "
                "any type");
              code_assertt na{false_exprt{}};
              na.add_source_location() = nloc;
              pending_checks.push_back(std::move(na));
            }
            elements.push_back(make_python_value(
              python_type_tagt::LIST, address_of_exprt{esym->symbol_expr()}));
            continue;
          }
          if(is_python_dict_type(esym->type))
          {
            elements.push_back(make_python_value(
              python_type_tagt::DICT, address_of_exprt{esym->symbol_expr()}));
            continue;
          }
        }
      }
    }

    // PLR 6.16: the elements are evaluated left to right
    const std::size_t before_elt = pending_checks.size();
    exprt e = convert_expression(elt);
    {
      std::vector<exprt *> earlier;
      for(auto &x : elements)
        earlier.push_back(&x);
      keep_earlier_operands(earlier, before_elt);
    }
    if(e.is_nil())
      return nil_exprt{};
    // SPIKE (--python-ref-mutables): a mutable list element (a nested list
    // literal) is given a PER-INSTANCE heap object and stored as a reference
    // (make_python_value(LIST, heap_ptr)), so extraction/aliasing and
    // multi-instance construction are precise (no by-value copy). The heap
    // object is canonicalised to list[python_value] via rebuild_list_as_pv so
    // the deref-cast in python_value_list (which assumes list[python_value])
    // is type-correct -- otherwise a nested value read (g[0][0]) would
    // reinterpret the bytes of the natural element type. Named escaped
    // mutables are already handled above; this covers literals. Scope: lists
    // only (dicts/sets are phase 3, see the spike doc).
    if(ref_mutables && e.id() != ID_symbol && is_python_list_type(e.type()))
    {
      exprt canon = rebuild_list_as_pv(e);
      e = make_python_value(
        python_type_tagt::LIST, allocate_boxed_leaf(canon, canon.type()));
    }
    elements.push_back(e);
  }

  if(elements.empty())
  {
    // Empty list — default to int element type
    struct_typet list_type = python_list_type(python_int_type());
    // length and the array dimension are always signedbv[64] to match
    // python_list_type's invariant; using python_int_type() here would
    // diverge under --python-unbounded-ints (integer_typet) and break
    // the struct-assignment type check.
    exprt length = from_integer(0, signedbv_typet{64});
    const auto &data_type = to_array_type(list_type.components()[1].type());
    exprt::operandst zeros;
    exprt data = build_list_data(std::move(zeros), data_type);
    return struct_exprt{{length, data}, list_type};
  }

  typet elem_type = elements[0].type();
  // --python-ref-instances (instance plan Phase 4): class-instance
  // elements are BOXED (make_python_value CLASS over a per-instance
  // HEAP record -- wrap_value heap-allocates since the loop-append
  // identity fix), so extraction / iteration / subscript-attribute
  // access all alias the STORED object (PLR 3.1: containers hold
  // references; `for t in tasks: t.x = 1` mutates the elements).
  // Opt-in: boxed elements make list == compare by identity-tag
  // (the nested-container == precision cost documented in the
  // plan's perf re-spike).
  if(python_ref_instances_flag())
  {
    bool any_instance = false;
    for(const auto &e : elements)
    {
      std::string tag;
      if(e.type().id() == ID_struct)
        tag = id2string(to_struct_type(e.type()).get_tag());
      else if(e.type().id() == ID_struct_tag)
        tag = id2string(to_struct_tag_type(e.type()).get_identifier());
      if(
        tag.rfind("python_class_", 0) == 0 ||
        tag.rfind("tag-python_class_", 0) == 0)
      {
        any_instance = true;
        break;
      }
    }
    if(any_instance)
    {
      for(auto &e : elements)
        if(!is_python_value_type(e.type()))
          e = wrap_value(e);
      elem_type = python_value_type();
    }
  }

  // Check for mixed types — use tagged union for heterogeneous lists
  bool is_heterogeneous = false;
  for(const auto &e : elements)
  {
    if(e.type() != elem_type)
    {
      is_heterogeneous = true;
      elem_type = python_value_type();
      break;
    }
  }
  // The backing array has a fixed maximum size (PYTHON_MAX_LIST_LENGTH);
  // however, list literals in stdlib code can exceed it (e.g.
  // typing.py's 100+-entry '__all__'). Grow the array size to the
  // number of elements whenever that exceeds the default so the
  // resulting IR is self-consistent (operands count == array size).
  const std::size_t list_array_size =
    std::max<std::size_t>(PYTHON_MAX_LIST_LENGTH, elements.size());
  struct_typet list_type = python_list_type(elem_type);
  // The STORED element type comes from the constructed list type --
  // python_list_type enforces the representation invariant (str elements
  // become string-id HANDLES under the native backend), so the literal's
  // data array and zero padding must use it, and elements route through
  // coerce_element (the write choke point that allocates handles).
  const typet stored_elem_type =
    to_array_type(list_type.components()[1].type()).element_type();
  // Rebuild the struct's array-typed 'data' component to match the
  // actual literal size. python_list_type always returns the struct
  // with the default max length, so override the data component's
  // array type here. (--python-smt-containers: the data array is
  // INFINITE — no growth needed, any literal length fits the
  // canonical type.)
  if(!python_smt_containers_flag())
  {
    auto &comps = list_type.components();
    if(comps.size() == 2)
      comps[1].type() = array_typet{
        stored_elem_type, from_integer(list_array_size, signedbv_typet{64})};
  }
  const array_typet data_type = to_array_type(list_type.components()[1].type());

  // Build data array: elements followed by zeros
  exprt::operandst data_elems;
  for(auto &e : elements)
  {
    if(is_heterogeneous)
      e = wrap_value(e);
    else if(e.type() != stored_elem_type)
      e = coerce_element(e, stored_elem_type);
    data_elems.push_back(e);
  }
  while(!python_smt_containers_flag() && data_elems.size() < list_array_size)
    data_elems.push_back(safe_zero(stored_elem_type));

  exprt data = build_list_data(std::move(data_elems), data_type);
  exprt length =
    from_integer(static_cast<long long>(elements.size()), signedbv_typet{64});

  return struct_exprt{{length, data}, list_type};
}

// §11b: resolve and call an @property getter via the MRO so that
// inherited properties (and properties accessed through a pointer
// receiver) dispatch to the getter instead of reading a field/nondet.
exprt python_convertert::emit_property_get(
  const std::string &class_name,
  const std::string &attr,
  const exprt &self_ptr,
  const source_locationt &loc)
{
  std::vector<std::string> chain;
  auto mro_it = class_mro.find(class_name);
  if(mro_it != class_mro.end())
    chain = mro_it->second;
  if(chain.empty())
    chain.push_back(class_name);

  const symbolt *msym = nullptr;
  for(const std::string &anc : chain)
  {
    auto pit = class_property_methods.find(anc);
    if(pit == class_property_methods.end() || pit->second.count(attr) == 0)
      continue;
    const symbolt *s =
      symbol_table.lookup(irep_idt{"python::" + anc + "::" + attr});
    if(s != nullptr && s->type.id() == ID_code)
    {
      msym = s;
      break;
    }
  }
  if(msym == nullptr)
    return nil_exprt{};

  const code_typet &mty = to_code_type(msym->type);
  static unsigned prop_get_ctr = 0;
  std::string tn = "__prop_" + std::to_string(prop_get_ctr++);
  irep_idt ti{qualify_name(tn)};
  if(symbol_table.lookup(ti) == nullptr)
  {
    symbolt ts{ti, mty.return_type(), "python"};
    ts.base_name = tn;
    ts.is_lvalue = true;
    ts.is_state_var = true;
    symbol_table.add(ts);
  }
  symbol_exprt tv = symbol_table.lookup_ref(ti).symbol_expr();
  exprt self = self_ptr;
  if(!mty.parameters().empty() && self.type() != mty.parameters()[0].type())
    self = typecast_exprt{self, mty.parameters()[0].type()};
  pending_checks.push_back(code_frontend_assignt{
    tv,
    side_effect_expr_function_callt{
      msym->symbol_expr(), {self}, mty.return_type(), loc}});
  return std::move(tv);
}

// PLR §3.3.2: dispatch a @property setter on `obj.<attr> = value`.
std::optional<codet> python_convertert::emit_property_set(
  const std::string &class_name,
  const std::string &attr,
  const exprt &obj_ptr,
  const exprt &value,
  const source_locationt &loc)
{
  std::vector<std::string> chain;
  auto mro_it = class_mro.find(class_name);
  if(mro_it != class_mro.end())
    chain = mro_it->second;
  if(chain.empty())
    chain.push_back(class_name);

  std::string setter_id;
  for(const std::string &anc : chain)
  {
    auto pit = class_property_setters.find(anc);
    if(pit != class_property_setters.end())
    {
      auto ait = pit->second.find(attr);
      if(ait != pit->second.end())
      {
        setter_id = ait->second;
        break;
      }
    }
  }
  if(setter_id.empty())
  {
    // PLR §3.3.2: assigning to a READ-ONLY property (a getter with no setter
    // across the MRO) raises AttributeError ("property '...' of '...' object
    // has no setter"). Distinguish from a plain non-property attribute store,
    // which returns nullopt to take the normal (shadowing) path.
    bool is_readonly_property = false;
    for(const std::string &anc : chain)
    {
      auto pit = class_property_methods.find(anc);
      if(pit != class_property_methods.end() && pit->second.count(attr) > 0)
      {
        is_readonly_property = true;
        break;
      }
    }
    if(!is_readonly_property)
      return std::nullopt;
    code_blockt blk;
    blk.add(raise_if(true_exprt{}, "AttributeError"));
    return std::move(blk);
  }
  const symbolt *ssym = symbol_table.lookup(irep_idt{setter_id});
  if(ssym == nullptr || ssym->type.id() != ID_code)
    return std::nullopt;

  const code_typet &mty = to_code_type(ssym->type);
  exprt::operandst args;
  // self (the instance pointer), coerced to the setter's first parameter type.
  if(!mty.parameters().empty())
  {
    const typet &st = mty.parameters()[0].type();
    args.push_back(
      obj_ptr.type() == st ? obj_ptr : typecast_exprt{obj_ptr, st});
  }
  // value, coerced to the setter's declared value parameter type (an Any/
  // python_value param is boxed via wrap_value; otherwise a safe typecast).
  if(mty.parameters().size() >= 2)
  {
    const typet &vt = mty.parameters()[1].type();
    exprt v = value;
    if(v.type() != vt)
      v = is_python_value_type(vt) && !is_python_value_type(v.type())
            ? wrap_value(v)
            : safe_typecast(v, vt);
    args.push_back(v);
  }
  return code_expressiont{side_effect_expr_function_callt{
    ssym->symbol_expr(), args, mty.return_type(), loc}};
}

// §11b: dispatch a custom descriptor's __get__ on attribute read.
exprt python_convertert::emit_descriptor_get(
  const std::string &class_name,
  const std::string &attr,
  const exprt &obj_ptr,
  const source_locationt &loc)
{
  std::vector<std::string> chain;
  auto mro_it = class_mro.find(class_name);
  if(mro_it != class_mro.end())
    chain = mro_it->second;
  if(chain.empty())
    chain.push_back(class_name);

  std::string owner, desc_cls;
  for(const std::string &anc : chain)
  {
    auto dit = class_descriptor_attrs.find(anc);
    if(dit != class_descriptor_attrs.end())
    {
      auto ait = dit->second.find(attr);
      if(ait != dit->second.end())
      {
        owner = anc;
        desc_cls = ait->second;
        break;
      }
    }
  }
  if(desc_cls.empty())
    return nil_exprt{};
  const symbolt *msym =
    symbol_table.lookup(irep_idt{"python::" + desc_cls + "::__get__"});
  if(msym == nullptr || msym->type.id() != ID_code)
    return nil_exprt{};

  const code_typet &mty = to_code_type(msym->type);
  // descriptor instance = the owning class object's storage for attr.
  exprt self_desc;
  auto owner_obj = mro_owner_class_object(class_name, attr);
  auto dc_it = class_types.find(desc_cls);
  if(owner_obj && dc_it != class_types.end())
    self_desc = address_of_exprt{member_exprt{*owner_obj, attr, dc_it->second}};
  else if(!mty.parameters().empty())
    self_desc = side_effect_expr_nondett{mty.parameters()[0].type(), loc};
  else
    return nil_exprt{};

  static unsigned desc_ctr = 0;
  std::string tn = "__descget_" + std::to_string(desc_ctr++);
  irep_idt ti{qualify_name(tn)};
  if(symbol_table.lookup(ti) == nullptr)
  {
    symbolt ts{ti, mty.return_type(), "python"};
    ts.base_name = tn;
    ts.is_lvalue = true;
    ts.is_state_var = true;
    symbol_table.add(ts);
  }
  symbol_exprt tv = symbol_table.lookup_ref(ti).symbol_expr();
  // Args: (descriptor self, obj, objtype=None), padded/typecast to the
  // getter's signature.
  exprt::operandst args;
  if(!mty.parameters().empty())
    args.push_back(
      self_desc.type() == mty.parameters()[0].type()
        ? self_desc
        : typecast_exprt{self_desc, mty.parameters()[0].type()});
  if(mty.parameters().size() >= 2)
  {
    const typet &ot = mty.parameters()[1].type();
    exprt obj;
    if(is_python_value_type(ot))
    {
      // Box the instance as a CLASS python_value via the CANONICAL
      // coercion (coerce_to_typed_slot also sets `__class_tag` on the
      // caller's storage), so `obj.<field>` inside the descriptor method
      // resolves to the right class and ALIASES the real instance —
      // shared between __get__ and __set__. A hand-rolled
      // make_python_value(CLASS, &obj) omits the tag and does not alias.
      exprt inst = obj_ptr.id() == ID_address_of
                     ? to_address_of_expr(obj_ptr).object()
                     : static_cast<exprt>(dereference_exprt{obj_ptr});
      obj = coerce_to_typed_slot(inst, ot);
    }
    else if(obj_ptr.type() != ot)
      obj = typecast_exprt{obj_ptr, ot};
    else
      obj = obj_ptr;
    args.push_back(obj);
  }
  if(mty.parameters().size() >= 3)
    args.push_back(
      coerce_to_typed_slot(python_none_value(), mty.parameters()[2].type()));
  pending_checks.push_back(code_frontend_assignt{
    tv,
    side_effect_expr_function_callt{
      msym->symbol_expr(), args, mty.return_type(), loc}});
  return std::move(tv);
}

std::optional<codet> python_convertert::emit_descriptor_set(
  const std::string &class_name,
  const std::string &attr,
  const exprt &obj_ptr,
  const exprt &value,
  const source_locationt &loc)
{
  std::vector<std::string> chain;
  auto mro_it = class_mro.find(class_name);
  if(mro_it != class_mro.end())
    chain = mro_it->second;
  if(chain.empty())
    chain.push_back(class_name);

  std::string desc_cls;
  for(const std::string &anc : chain)
  {
    auto dit = class_descriptor_attrs.find(anc);
    if(dit != class_descriptor_attrs.end())
    {
      auto ait = dit->second.find(attr);
      if(ait != dit->second.end())
      {
        desc_cls = ait->second;
        break;
      }
    }
  }
  if(desc_cls.empty())
    return std::nullopt;
  // A DATA descriptor defines __set__; without it the assignment is a
  // plain (shadowing) store, not a descriptor write.
  const symbolt *ssym =
    symbol_table.lookup(irep_idt{"python::" + desc_cls + "::__set__"});
  if(ssym == nullptr || ssym->type.id() != ID_code)
    return std::nullopt;
  const code_typet &mty = to_code_type(ssym->type);
  // descriptor instance = the owning class object's storage for attr.
  auto owner_obj = mro_owner_class_object(class_name, attr);
  auto dc_it = class_types.find(desc_cls);
  if(!owner_obj || dc_it == class_types.end())
    return std::nullopt;
  exprt self_desc =
    address_of_exprt{member_exprt{*owner_obj, attr, dc_it->second}};

  // Args: (descriptor self, obj, value), coerced to __set__'s signature.
  exprt::operandst args;
  if(!mty.parameters().empty())
    args.push_back(
      self_desc.type() == mty.parameters()[0].type()
        ? self_desc
        : typecast_exprt{self_desc, mty.parameters()[0].type()});
  if(mty.parameters().size() >= 2)
  {
    const typet &ot = mty.parameters()[1].type();
    exprt obj;
    if(is_python_value_type(ot))
    {
      // Box the instance as a CLASS python_value via the CANONICAL
      // coercion (coerce_to_typed_slot also sets `__class_tag` on the
      // caller's storage), so `obj.<field>` inside the descriptor method
      // resolves to the right class and ALIASES the real instance —
      // shared between __get__ and __set__. A hand-rolled
      // make_python_value(CLASS, &obj) omits the tag and does not alias.
      exprt inst = obj_ptr.id() == ID_address_of
                     ? to_address_of_expr(obj_ptr).object()
                     : static_cast<exprt>(dereference_exprt{obj_ptr});
      obj = coerce_to_typed_slot(inst, ot);
    }
    else if(obj_ptr.type() != ot)
      obj = typecast_exprt{obj_ptr, ot};
    else
      obj = obj_ptr;
    args.push_back(obj);
  }
  if(mty.parameters().size() >= 3)
  {
    exprt v = value;
    const typet &vt = mty.parameters()[2].type();
    if(v.type() != vt)
      v = is_python_value_type(vt) && !is_python_value_type(v.type())
            ? wrap_value(v)
            : safe_typecast(v, vt);
    args.push_back(v);
  }
  return code_expressiont{side_effect_expr_function_callt{
    ssym->symbol_expr(), args, mty.return_type(), loc}};
}

// True if `cls` or any MRO ancestor defines `method` as a code symbol.
bool python_convertert::class_mro_defines(
  const std::string &cls,
  const std::string &method)
{
  std::vector<std::string> chain;
  auto it = class_mro.find(cls);
  if(it != class_mro.end())
    chain = it->second;
  if(chain.empty())
    chain.push_back(cls);
  for(const std::string &anc : chain)
  {
    const symbolt *s =
      symbol_table.lookup(irep_idt{"python::" + anc + "::" + method});
    if(s != nullptr && s->type.id() == ID_code)
      return true;
  }
  return false;
}

bool python_convertert::slots_forbidden_attr(
  const std::string &cls,
  const std::string &attr) const
{
  if(class_slots.find(cls) == class_slots.end())
    return false; // no __slots__ on the class => __dict__ => any attr allowed
  std::vector<std::string> chain;
  auto mit = class_mro.find(cls);
  if(mit != class_mro.end())
    chain = mit->second;
  if(chain.empty())
    chain.push_back(cls);
  std::set<std::string> allowed;
  for(const std::string &b : chain)
  {
    if(b == "object")
      continue;
    auto bs = class_slots.find(b);
    if(bs == class_slots.end())
      // A base without a known __slots__ record contributes a __dict__ (or is
      // unknown/imported): not slots-enforced -> never flag (sound, no FP).
      return false;
    for(const std::string &s : bs->second)
      allowed.insert(s);
  }
  return allowed.count(attr) == 0;
}

// PLR §3.3.2.4: whether READING `cls.attr` on a slots-enforced instance is a
// provable AttributeError. A fully slots-enforced class (every MRO base has
// __slots__) has a CLOSED attribute set: no __dict__, so an attribute that is
// not a slot, not a method, not a class-level attribute (own or inherited), and
// not an object-provided dunder cannot exist -> AttributeError. slots_forbidden_
// attr already returns false unless the class is slots-enforced AND attr is not
// a slot, so this is false-positive-free (plain classes with a __dict__, and any
// slot / method / class-attr / property, are never flagged). Properties and
// descriptors are resolved by convert_attribute BEFORE this check is reached.
symbol_exprt python_convertert::deleted_name_flag(const irep_idt &qname)
{
  const irep_idt fid{id2string(qname) + "$deleted"};
  if(symbol_table.lookup(fid) == nullptr)
  {
    symbolt fs{fid, bool_typet{}, "python"};
    fs.base_name = id2string(fid);
    fs.is_lvalue = true;
    fs.is_state_var = true;
    fs.is_static_lifetime = current_function.empty();
    symbol_table.add(fs);
  }
  return symbol_table.lookup_ref(fid).symbol_expr();
}

void python_convertert::collect_assigned_attr_names(const jsont &node)
{
  if(node.is_array())
  {
    for(const auto &e : as_array(node))
      collect_assigned_attr_names(e);
    return;
  }
  if(!node.is_object())
    return;
  if(is_node_type(node, "Attribute"))
  {
    const std::string attr = json_string(json_member(node, "attr"));
    const jsont &ctx = json_member(node, "ctx");
    if(ctx.is_object() && json_string(json_member(ctx, "_type")) == "Store")
      assigned_attr_names.insert(attr); // X.attr = ... anywhere
    if(attr == "__dict__")
      program_uses_dynamic_attr = true; // instance-__dict__ manipulation
  }
  else if(is_node_type(node, "Call"))
  {
    const jsont &f = json_member(node, "func");
    if(is_node_type(f, "Name"))
    {
      const std::string fn = json_string(json_member(f, "id"));
      if(fn == "setattr" || fn == "vars")
        program_uses_dynamic_attr = true; // string-named attr injection
      // setattr / delattr with a constant name: the statement it stands
      // for (an attribute store, a del)
      const jsont &cargs = json_member(node, "args");
      if(
        (fn == "setattr" || fn == "delattr") && cargs.is_array() &&
        as_array(cargs).size() >= 2)
      {
        auto ait = as_array(cargs).begin();
        ++ait;
        if(
          is_node_type(*ait, "Constant") &&
          json_member(*ait, "value").is_string())
        {
          const std::string a = json_string(json_member(*ait, "value"));
          if(fn == "setattr")
            assigned_attr_names.insert(a);
          else
            deleted_attr_targets.insert(a);
        }
      }
    }
  }
  else if(is_node_type(node, "Delete"))
  {
    // PLR §7.5: record `del <Name>` targets so their reads can be guarded.
    const jsont &tgts = json_member(node, "targets");
    if(tgts.is_array())
      for(const auto &t : as_array(tgts))
      {
        if(is_node_type(t, "Name"))
          deleted_name_targets.insert(json_string(json_member(t, "id")));
        // PLR §7.5/§6.10: `del <expr>.<attr>` -> the attr becomes absent on
        // that instance; record the attr name so its class struct gets a
        // `__present_<attr>` flag and reads after the del raise AttributeError.
        else if(is_node_type(t, "Attribute"))
          deleted_attr_targets.insert(json_string(json_member(t, "attr")));
      }
  }
  else if(
    is_node_type(node, "ClassDef") || is_node_type(node, "AsyncFunctionDef"))
  {
    // A decorated class (may inject attrs / replace the class) or a class with a
    // custom metaclass is not attr-set-closed.
    if(is_node_type(node, "ClassDef"))
    {
      const std::string cname = json_string(json_member(node, "name"));
      const jsont &decos = json_member(node, "decorator_list");
      bool unsafe = decos.is_array() && !as_array(decos).empty();
      const jsont &kws = json_member(node, "keywords");
      if(kws.is_array())
        for(const auto &kw : as_array(kws))
          if(json_string(json_member(kw, "arg")) == "metaclass")
            unsafe = true;
      if(unsafe)
        attr_unsafe_classes.insert(cname);
    }
  }
  const json_objectt &obj = to_json_object(node);
  for(const auto &kv : obj)
    collect_assigned_attr_names(kv.second);
}

// PLR §3.3.2.4: whether class `cls` has a provably CLOSED attribute set.
bool python_convertert::class_attr_set_closed(const std::string &cls)
{
  if(program_uses_dynamic_attr)
    return false; // setattr / __dict__ / vars anywhere -> no closed set
  if(attr_unsafe_classes.count(cls))
    return false; // decorated / metaclass class
  if(
    class_mro_defines(cls, "__getattr__") ||
    class_mro_defines(cls, "__getattribute__"))
    return false; // dynamic attribute hooks
  // Every MRO base must be a KNOWN user class (or object); an imported/unknown
  // base could inject attributes the pre-pass never saw.
  std::vector<std::string> chain;
  auto mit = class_mro.find(cls);
  if(mit != class_mro.end())
    chain = mit->second;
  if(chain.empty())
    chain.push_back(cls);
  for(const std::string &anc : chain)
  {
    if(anc == "object")
      continue;
    if(class_types.count(anc) == 0 && attr_unsafe_classes.count(anc) == 0)
    {
      // `anc` is not a known-converted user class -> unknown base. (A decorated
      // ancestor already returned false above via attr_unsafe_classes on cls's
      // own check only, so also treat an unknown ancestor conservatively.)
      if(class_mro.find(anc) == class_mro.end())
        return false;
    }
    if(attr_unsafe_classes.count(anc))
      return false; // a decorated/metaclass ancestor
    if(
      class_mro_defines(anc, "__getattr__") ||
      class_mro_defines(anc, "__getattribute__"))
      return false;
  }
  return true;
}

bool python_convertert::plain_missing_attr_read(
  const std::string &cls,
  const std::string &attr,
  const struct_typet &st)
{
  if(st.has_component(attr))
    return false; // a real instance field
  if(
    attr.size() >= 4 && attr.compare(0, 2, "__") == 0 &&
    attr.compare(attr.size() - 2, 2, "__") == 0)
    return false; // object-provided dunder always resolves
  if(!class_attr_set_closed(cls))
    return false; // attribute set is not provably closed
  if(assigned_attr_names.count(attr) > 0)
    return false; // assigned as `X.attr =` somewhere -> could exist
  if(class_mro_defines(cls, attr))
    return false; // a method (own or inherited)
  // A class-level data attribute (own or inherited via the MRO).
  std::vector<std::string> chain;
  auto mit = class_mro.find(cls);
  if(mit != class_mro.end())
    chain = mit->second;
  if(chain.empty())
    chain.push_back(cls);
  for(const std::string &anc : chain)
  {
    auto it = class_level_attrs.find(anc);
    if(it != class_level_attrs.end() && it->second.count(attr) > 0)
      return false;
  }
  return true;
}

bool python_convertert::slots_read_forbidden(
  const std::string &cls,
  const std::string &attr)
{
  if(!slots_forbidden_attr(cls, attr))
    return false; // not slots-enforced, or attr is a permitted slot
  // Object-provided dunders (__class__, __doc__, __dict__, __init__, ...) always
  // resolve on any instance -- never flag them.
  if(
    attr.size() >= 4 && attr.compare(0, 2, "__") == 0 &&
    attr.compare(attr.size() - 2, 2, "__") == 0)
    return false;
  if(class_mro_defines(cls, attr))
    return false; // a method (own or inherited via the MRO)
  // A class-level data attribute (own or inherited). Walk the MRO defensively;
  // an extra ancestor only makes the check MORE conservative (never a FP).
  std::vector<std::string> chain;
  auto mit = class_mro.find(cls);
  if(mit != class_mro.end())
    chain = mit->second;
  if(chain.empty())
    chain.push_back(cls);
  for(const std::string &anc : chain)
  {
    auto it = class_level_attrs.find(anc);
    if(it != class_level_attrs.end() && it->second.count(attr) > 0)
      return false;
  }
  return true;
}

// Whole-group helper for the dunder-protocol-missing checks (subscript /
// iteration / call / with / setitem / delitem / contains / ...). Returns true
// iff `t` is a CONCRETE user-class instance type (python_class_*) whose MRO
// defines no `dunder`. Returns false for builtins, python_value (Any), and
// non-class types, so a missing-protocol exception is emitted only when a
// violation is provable -- no false positive on Any / symbolic / builtin
// receivers, and an inherited dunder is respected via class_mro_defines.
bool python_convertert::concrete_class_lacks_dunder(
  const typet &t,
  const char *dunder)
{
  typet bt = t;
  if(bt.id() == ID_pointer)
    bt = to_pointer_type(bt).base_type();
  std::string tag;
  if(bt.id() == ID_struct)
    tag = id2string(to_struct_type(bt).get_tag());
  else if(bt.id() == ID_struct_tag)
    tag = id2string(to_struct_tag_type(bt).get_identifier());
  if(tag.compare(0, 13, "python_class_") != 0)
    return false;
  return !class_mro_defines(tag.substr(13), dunder);
}

// PLR §3.2: a dict key / set element must be hashable. The built-in mutable
// containers list/dict/set are unhashable, so using one as a key or set element
// raises TypeError ('unhashable type'). Shared predicate for the hashability
// checks at the dict-literal / dict-store / dict-comp / set sites. (A tuple is
// hashable, and a user class is hashable by default via object.__hash__, so
// neither is flagged -- only the concrete mutable builtins.)
bool python_convertert::is_unhashable_type(const typet &t)
{
  if(is_python_list_type(t) || is_python_dict_type(t) || is_python_set_type(t))
    return true;
  // a tuple with an unhashable element
  if(is_python_tuple_type(t) && t.id() == ID_struct)
  {
    for(const auto &c : to_struct_type(t).components())
      if(is_unhashable_type(c.type()))
        return true;
  }
  // PLR §3.3.1: an instance of a class whose own body defines __eq__ without
  // __hash__ (or sets `__hash__ = None`) is unhashable.
  if(!class_eq_without_hash.empty())
  {
    std::string tag;
    if(t.id() == ID_struct)
      tag = id2string(to_struct_type(t).get_tag());
    else if(t.id() == ID_struct_tag)
      tag = id2string(to_struct_tag_type(t).get_identifier());
    if(tag.rfind("python_class_", 0) == 0)
      tag = tag.substr(13);
    if(!tag.empty() && class_eq_without_hash.count(tag) > 0)
      return true;
  }
  return false;
}

exprt python_convertert::unhashable_condition(exprt &v)
{
  if(v.is_nil())
    return false_exprt{};
  if(is_unhashable_type(v.type()))
    return true_exprt{};
  auto reads_tagged = [&](const typet &t)
  {
    if(is_python_value_type(t))
      return true;
    if(!is_python_tuple_type(t) || t.id() != ID_struct)
      return false;
    for(const auto &c : to_struct_type(t).components())
      if(is_python_value_type(c.type()))
        return true;
    return false;
  };
  if(!reads_tagged(v.type()))
    return false_exprt{};
  v = evaluate_once(v);
  if(is_python_value_type(v.type()))
    return tagged_unhashable(v);
  exprt::operandst parts;
  for(const auto &c : to_struct_type(v.type()).components())
    if(is_python_value_type(c.type()))
      parts.push_back(
        tagged_unhashable(member_exprt{v, c.get_name(), c.type()}));
  return disjunction(parts);
}

exprt python_convertert::tagged_unhashable(const exprt &x)
{
  // A tagged value by its tag (and a tuple's recorded unhashability); an
  // instance of a class whose body defines __eq__ without __hash__ by its
  // class tag (PLR 3.3.1; the classes is_unhashable_type takes).
  exprt::operandst classes;
  for(const auto &name : class_eq_without_hash)
  {
    auto id = class_tag_ids.find(name);
    if(id != class_tag_ids.end())
      classes.push_back(equal_exprt{
        dereference_exprt{typecast_exprt{
          python_value_class_ptr(x), pointer_typet{signedbv_typet{32}, 64}}},
        from_integer(id->second, signedbv_typet{32})});
  }
  if(classes.empty())
    return python_value_unhashable(x);
  return or_exprt{
    python_value_unhashable(x),
    and_exprt{
      python_value_is(x, python_type_tagt::CLASS), disjunction(classes)}};
}

void python_convertert::raise_if_unhashable(exprt &v)
{
  const exprt c = unhashable_condition(v);
  if(!c.is_false())
    emit_conditional_exception(c, "TypeError");
}

std::optional<mp_integer>
python_convertert::python_numeric_key(const exprt &v) const
{
  if(!v.is_constant())
    return std::nullopt;
  const typet &t = v.type();
  if(t.id() == ID_bool)
    return v.is_true() ? mp_integer{1} : mp_integer{0};
  if(
    t.id() == ID_signedbv || t.id() == ID_unsignedbv || t.id() == ID_integer ||
    t.id() == ID_c_bool)
  {
    mp_integer iv;
    if(!to_integer(to_constant_expr(v), iv))
      return iv;
    return std::nullopt;
  }
  if(t.id() == ID_floatbv)
  {
    ieee_floatt f(
      to_constant_expr(v), ieee_floatt::rounding_modet::ROUND_TO_EVEN);
    if(f.is_NaN() || f.is_infinity())
      return std::nullopt;
    // Integral value (1.0) participates in numeric key equality with int/bool
    // (1 == 1.0, hash(1) == hash(1.0)); a non-integral float (1.5) does not.
    const mp_integer iv = f.to_integer();
    ieee_floatt round_trip(f.spec, ieee_floatt::rounding_modet::ROUND_TO_EVEN);
    round_trip.from_integer(iv);
    if(round_trip == f)
      return iv;
    return std::nullopt;
  }
  return std::nullopt;
}
// PLR §3.3.1: whether `e` is a PROVABLY non-iterable scalar -- a concrete
// numeric (int/float/bool), complex, or a constant None. Iterating or unpacking
// such a value (`for x in 5`, `a, b = None`, `[x for x in 3j]`) raises
// TypeError. Shared by the for-loop, tuple/list-unpack and comprehension sites
// (the "non-iterable operand" whole-group). PLR-correct: only PROVABLE scalars
// fire -- str/list/tuple/set/dict/range/generator are iterable, a `python_value`
// (Any) MIGHT be iterable at runtime, and a class instance is handled by the
// separate __iter__/__getitem__ protocol check (never here).
bool python_convertert::provably_non_iterable_scalar(const exprt &e) const
{
  const typet &t = e.type();
  const irep_idt tid = t.id();
  if(
    tid == ID_signedbv || tid == ID_unsignedbv || tid == ID_integer ||
    tid == ID_floatbv || tid == ID_fixedbv || tid == ID_bool ||
    tid == ID_c_bool)
    return true;
  if(tid == ID_struct && to_struct_type(t).get_tag() == "python_complex")
    return true;
  if(is_python_none_constant(e))
    return true;
  return false;
}

int python_convertert::orderable_category_of(const exprt &e)
{
  const typet &t = e.type();
  if(
    t.id() == ID_signedbv || t.id() == ID_unsignedbv || t.id() == ID_integer ||
    t.id() == ID_floatbv || t.id() == ID_bool)
    return 1; // numeric
  if(is_python_string_type(t))
    return 2; // str
  if(is_python_none_constant(e))
    return 7; // None: orderable with nothing
  // A SYMBOL provably bound to None (none_constants): the pv-NONE struct
  // lives in the ASSIGN, not the symbol, so an ordering comparison sees
  // only the symbol. PLR §6.10.1.
  if(
    e.id() == ID_symbol &&
    none_constants.count(to_symbol_expr(e).get_identifier()) > 0)
    return 7;
  if(is_python_list_type(t))
    return 3;
  if(is_python_tuple_type(t))
    return 4;
  if(is_python_set_type(t))
    return 5;
  if(is_python_dict_type(t))
    return 6;
  // A CONSTANT python_value (a make_python_value struct literal) carries a
  // statically-known __tag; recover the category from it so a boxed literal
  // element (e.g. "a" in the mixed list [1, "a"]) is seen as str. A symbolic
  // python_value is NOT a struct_exprt, so it returns 0 (never flagged).
  if(is_python_value_type(t) && e.id() == ID_struct)
  {
    static const struct_typet pv = python_value_struct_def();
    std::size_t idx = pv.components().size();
    for(std::size_t i = 0; i < pv.components().size(); ++i)
      if(pv.components()[i].get_name() == "__tag")
      {
        idx = i;
        break;
      }
    if(idx < e.operands().size() && e.operands()[idx].is_constant())
    {
      mp_integer tv;
      if(!to_integer(to_constant_expr(e.operands()[idx]), tv))
      {
        const int tg = tv.to_long();
        if(
          tg == static_cast<int>(python_type_tagt::INT) ||
          tg == static_cast<int>(python_type_tagt::FLOAT) ||
          tg == static_cast<int>(python_type_tagt::BOOL))
          return 1;
        if(tg == static_cast<int>(python_type_tagt::STR))
          return 2;
      }
    }
  }
  return 0; // unknown / not flaggable
}

int python_convertert::value_format_category(const typet &t)
{
  if(
    t.id() == ID_signedbv || t.id() == ID_unsignedbv || t.id() == ID_integer ||
    t.id() == ID_bool)
    return 1; // int
  if(t.id() == ID_floatbv)
    return 2; // float
  if(is_python_string_type(t))
    return 3; // str
  return 0;   // other / Any
}

const char *
python_convertert::format_code_violation(char code, int cat, bool percent)
{
  if(cat == 0)
    return nullptr; // unknown value type -> never flag
  switch(code)
  {
  // Integer presentation codes.
  case 'd':
  case 'i':
  case 'o':
  case 'x':
  case 'b':
  case 'n':
    if(percent)
      return cat == 3 ? "TypeError" : nullptr; // %d etc.: number ok, str fails
    return cat == 1 ? nullptr : "ValueError";  // {:d}: requires int
  // Float presentation codes.
  case 'e':
  case 'f':
  case 'g':
  case '%':
    if(percent)
      return cat == 3 ? "TypeError" : nullptr; // %f: number ok, str fails
    return cat == 3 ? "ValueError" : nullptr;  // {:f}: number ok, str fails
  // String presentation.
  case 's':
    if(percent)
      return nullptr;                         // %s accepts anything
    return cat == 3 ? nullptr : "ValueError"; // {:s}: requires str
  default:
    return nullptr; // r/a/c/none/unknown -> don't flag (conservative)
  }
}

// §11b: dispatch __getattr__ when normal attribute lookup fails.
exprt python_convertert::emit_getattr_fallback(
  const exprt &value,
  const std::string &attr,
  const source_locationt &loc)
{
  std::string cls;
  exprt self_ptr;
  if(
    value.type().id() == ID_pointer &&
    to_pointer_type(value.type()).base_type().id() == ID_struct)
  {
    cls = id2string(
      to_struct_type(to_pointer_type(value.type()).base_type()).get_tag());
    self_ptr = value;
  }
  else if(value.type().id() == ID_struct)
  {
    cls = id2string(to_struct_type(value.type()).get_tag());
    self_ptr = address_of_exprt{value};
  }
  else
    return nil_exprt{};
  if(cls.substr(0, 13) != "python_class_")
    return nil_exprt{};
  cls = cls.substr(13);

  std::vector<std::string> chain;
  auto mro_it = class_mro.find(cls);
  if(mro_it != class_mro.end())
    chain = mro_it->second;
  if(chain.empty())
    chain.push_back(cls);
  const symbolt *msym = nullptr;
  for(const std::string &anc : chain)
  {
    const symbolt *s =
      symbol_table.lookup(irep_idt{"python::" + anc + "::__getattr__"});
    if(s != nullptr && s->type.id() == ID_code)
    {
      msym = s;
      break;
    }
  }
  if(msym == nullptr)
    return nil_exprt{};

  const code_typet &mty = to_code_type(msym->type);
  static unsigned getattr_ctr = 0;
  std::string tn = "__getattr_" + std::to_string(getattr_ctr++);
  irep_idt ti{qualify_name(tn)};
  if(symbol_table.lookup(ti) == nullptr)
  {
    symbolt ts{ti, mty.return_type(), "python"};
    ts.base_name = tn;
    ts.is_lvalue = true;
    ts.is_state_var = true;
    symbol_table.add(ts);
  }
  symbol_exprt tv = symbol_table.lookup_ref(ti).symbol_expr();
  exprt self = self_ptr;
  if(!mty.parameters().empty() && self.type() != mty.parameters()[0].type())
    self = typecast_exprt{self, mty.parameters()[0].type()};
  // Box the attribute-name argument to the callee's declared parameter type
  // (typically python_value): __getattr__(self, name) expects a boxed value,
  // not a raw refined-string. Passing the unboxed string relied on symex
  // typecasting refined_string -> python_value (different layouts), which is
  // unsound if the name is used as a python_value.
  exprt name_arg = python_string_literal(attr);
  if(
    mty.parameters().size() >= 2 &&
    is_python_value_type(mty.parameters()[1].type()) &&
    !is_python_value_type(name_arg.type()))
    name_arg = wrap_value(name_arg);
  pending_checks.push_back(code_frontend_assignt{
    tv,
    side_effect_expr_function_callt{
      msym->symbol_expr(), {self, name_arg}, mty.return_type(), loc}});
  return std::move(tv);
}

// PLR §6.3.1: Attribute references
// "An attribute reference is a primary followed by a period and a name."
exprt python_convertert::class_storage_read(
  const exprt &object,
  const std::string &static_cls,
  const std::string &attr,
  const typet &t)
{
  const auto owner = mro_owner_class_object(static_cls, attr);
  if(!owner)
    return nil_exprt{};
  const member_exprt own{*owner, attr, t};
  // (a pointer-held class attribute keeps the static owner's storage: the
  // field-reference handling of convert_attribute reads a member)
  if(
    t.id() == ID_pointer || class_types.count(static_cls) == 0 ||
    !class_types.at(static_cls).has_component("__class_tag"))
    return own;
  // (bound by resolve_class_storage_reads: the subclasses of static_cls are
  // not all known yet)
  exprt ph{irep_idt{"python_class_storage_read"}, t, {object, own}};
  ph.set(irep_idt{"static_cls"}, irep_idt{static_cls});
  ph.set(irep_idt{"attr"}, irep_idt{attr});
  return ph;
}

void python_convertert::resolve_class_storage_reads()
{
  static const irep_idt ph_id{"python_class_storage_read"};
  std::function<void(exprt &)> walk = [&](exprt &e)
  {
    for(auto &op : e.operands())
      walk(op);
    if(e.id() != ph_id || e.operands().size() != 2)
      return;
    const std::string static_cls = e.get_string(irep_idt{"static_cls"});
    const std::string attr = e.get_string(irep_idt{"attr"});
    const exprt object = e.operands()[0];
    exprt result = e.operands()[1];
    const typet t = e.type();
    const auto owner = mro_owner_class_object(static_cls, attr);
    const exprt tag = member_exprt{object, "__class_tag", signedbv_typet{32}};
    for(const auto &[c, tid] : class_tag_ids)
    {
      if(c == static_cls || class_types.count(c) == 0 || !owner)
        continue;
      const auto mi = class_mro.find(c);
      if(
        mi == class_mro.end() ||
        std::find(mi->second.begin(), mi->second.end(), static_cls) ==
          mi->second.end())
        continue;
      const auto oc = mro_owner_class_object(c, attr);
      if(!oc || oc->get_identifier() == owner->get_identifier())
        continue;
      const struct_typet &cst = class_types.at(c);
      const exprt is_c =
        equal_exprt{tag, from_integer(tid, signedbv_typet{32})};
      // (an override of another type: some value of the slot's type, the
      // override's own value not representable there)
      if(!cst.has_component(attr) || cst.get_component(attr).type() != t)
        result = if_exprt{
          is_c, side_effect_expr_nondett{t, source_locationt{}}, result};
      else
        result = if_exprt{is_c, member_exprt{*oc, attr, t}, result};
    }
    e = result;
  };
  std::vector<irep_idt> bodies;
  // (every value: function bodies, and initial values that may read a
  // class attribute)
  for(const auto &sp : symbol_table.symbols)
    if(sp.second.mode == "python" && sp.second.value.is_not_nil())
      bodies.push_back(sp.first);
  for(const auto &id : bodies)
  {
    exprt body = symbol_table.lookup_ref(id).value;
    walk(body);
    symbol_table.get_writeable_ref(id).value = std::move(body);
  }
}

void python_convertert::fail_closed_function_value_stores()
{
  namespacet ns{symbol_table};
  std::function<bool(const typet &, unsigned)> holds_code =
    [&](const typet &t, unsigned depth) -> bool
  {
    if(depth > 4)
      return false;
    if(t.id() == ID_code)
      return true;
    if(t.id() == ID_array)
      return holds_code(to_array_type(t).element_type(), depth + 1);
    if(t.id() == ID_struct)
    {
      for(const auto &c : to_struct_type(t).components())
        if(holds_code(c.type(), depth + 1))
          return true;
    }
    return false;
  };
  std::function<void(codet &)> walk = [&](codet &c)
  {
    // (an assignment to a symbol of code type: symbolic execution cannot
    // perform it; arrays of functions are dispatched elsewhere)
    if(
      c.get_statement() == ID_assign && c.operands().size() == 2 &&
      c.op0().type().id() == ID_code && holds_code(c.op0().type(), 0))
    {
      source_locationt nloc = c.source_location();
      nloc.set_property_class("python-not-encoded");
      nloc.set_comment(
        "a function value stored in a variable (not represented)");
      code_assertt na{false_exprt{}};
      na.add_source_location() = nloc;
      c = std::move(na);
      return;
    }
    for(auto &op : c.operands())
      if(op.id() == ID_code)
        walk(to_code(op));
  };
  std::vector<irep_idt> bodies;
  for(const auto &sp : symbol_table.symbols)
    if(
      sp.second.mode == "python" && sp.second.type.id() == ID_code &&
      sp.second.value.id() == ID_code)
      bodies.push_back(sp.first);
  for(const auto &id : bodies)
  {
    codet body = to_code(symbol_table.lookup_ref(id).value);
    walk(body);
    symbol_table.get_writeable_ref(id).value = std::move(body);
  }
}

exprt python_convertert::convert_attribute(const jsont &expr)
{
  // PLR 7.8, 3.3: the attributes of a caught exception the model does not
  // keep (the exception being handled when it was raised, its traceback,
  // its notes): some value of an unknown type (a definite one was false
  // for `isinstance(e.__context__, KeyError)`)
  {
    static const std::set<std::string> unkept = {
      "__context__", "__traceback__", "__suppress_context__", "__notes__"};
    if(
      unkept.count(json_string(json_member(expr, "attr"))) != 0 &&
      caught_exception(json_member(expr, "value")) != nullptr)
    {
      source_locationt nloc = get_location(expr);
      nloc.set_property_class("python-not-encoded");
      nloc.set_comment(
        "an attribute of a caught exception the model does not keep");
      code_assertt na{false_exprt{}};
      na.add_source_location() = nloc;
      pending_checks.push_back(std::move(na));
      return side_effect_expr_nondett{python_value_type(), get_location(expr)};
    }
  }
  // Native backend string-id handles: a read of a HANDLE-typed field
  // denotes the string strtab(h). One choke point instead of ~20 member
  // construction sites.
  exprt r = convert_attribute_impl(expr);
  // A field holding a list or dict by pointer denotes the object (an lvalue: stores
  // through it reach the object every alias refers to).
  if(
    (r.id() == ID_member ||
     (r.id() == ID_symbol && r.get_bool("#python_field_reference"))) &&
    r.type().id() == ID_pointer &&
    (is_python_list_type(to_pointer_type(r.type()).base_type()) ||
     is_python_dict_type(to_pointer_type(r.type()).base_type())))
    return dereference_exprt{r};
  if(python_smt_string_native_flag() && is_python_string_handle_type(r.type()))
    return string_handle_to_string(r);
  // Int-id handles (--python-unbounded-ints): a handle-typed int field
  // denotes inttab(h) -- same choke point as strings.
  if(python_unbounded_ints_flag() && is_python_int_handle_type(r.type()))
    return python_int_handle_denotation(r);
  return r;
}

exprt python_convertert::convert_attribute_impl(const jsont &expr)
{
  std::string attr = json_string(json_member(expr, "attr"));
  // the name of a type object (`type(x).__name__`, `C.__name__`)
  if(attr == "__name__")
    if(type_object_id(json_member(expr, "value"), false))
      return type_object_name(
        *type_object_id(json_member(expr, "value")), false, get_location(expr));

  // PLR §8.13: enum member `.value` / `.name`.
  // `EnumClass.MEMBER.value` → the member's value (which is what the
  // member access already resolves to); `.name` → the member-name string.
  // Member access and `==` already work via the class-object machinery;
  // this only fills in the two accessors that were returning nondet.
  if(attr == "value" || attr == "name")
  {
    const jsont &inner = json_member(expr, "value");
    if(is_node_type(inner, "Attribute"))
    {
      const jsont &inner_obj = json_member(inner, "value");
      if(is_node_type(inner_obj, "Name"))
      {
        const std::string cls = json_string(json_member(inner_obj, "id"));
        const std::string mem = json_string(json_member(inner, "attr"));
        auto eit = enum_members.find(cls);
        if(eit != enum_members.end() && eit->second.count(mem) > 0)
        {
          if(attr == "name")
            return python_string_literal(mem);
          // `.value`: the member access (EnumClass.MEMBER) resolves to
          // the assigned value via the class object.
          return convert_expression(inner);
        }
      }
    }
    // enum-member VARIABLE: `s.value` where `s = SomeEnum.MEMBER` was recorded
    // in enum_member_vars. The variable already stores the member's value (so
    // `s == SomeEnum.MEMBER` holds), but `.value` on a Name otherwise fell
    // through to a nondet attribute read. Return the variable itself -- its
    // stored value IS the member's value (with the correct runtime tag for a
    // heterogeneous enum, so `s.value` used at the wrong type is caught by the
    // operand/tag obligations). `.name` is left nondet (the member identity is
    // not recovered from a reassignable variable).
    if(attr == "value" && is_node_type(inner, "Name"))
    {
      irep_idt sid{qualify_name(json_string(json_member(inner, "id")))};
      if(enum_member_vars.count(sid) > 0)
        return convert_expression(inner);
    }
    // enum-typed FIELD: `obj.<field>.value` where field was annotated with an
    // enum class (`self.<field>: SomeEnum`). The field stores the member value
    // (retagged on each `self.<field> = E.M`), so `.value` is the field itself.
    // Closes the field analogue of the variable case, incl. the heterogeneous
    // retag-after-method-mutation false proof (enum-value-after-mutation).
    if(attr == "value" && is_node_type(inner, "Attribute"))
    {
      const std::string fld = json_string(json_member(inner, "attr"));
      exprt base = convert_expression(json_member(inner, "value"));
      typet bt = base.type();
      if(bt.id() == ID_pointer)
        bt = to_pointer_type(bt).base_type();
      std::string btag;
      if(bt.id() == ID_struct)
        btag = id2string(to_struct_type(bt).get_tag());
      else if(bt.id() == ID_struct_tag)
        btag = id2string(to_struct_tag_type(bt).get_identifier());
      const auto pos = btag.find("python_class_");
      if(pos != std::string::npos)
      {
        const std::string cls = btag.substr(pos + 13);
        auto fit = enum_typed_fields.find(cls);
        if(fit != enum_typed_fields.end() && fit->second.count(fld) > 0)
          return convert_expression(inner);
      }
    }
  }

  // icontract Phase 5: resolve OLD.<name> to the captured
  // snapshot symbol while translating an ensure lambda body.
  // active_old_snapshots is populated by convert_function_def
  // for the duration of ensure-lambda translation only;
  // outside that scope, OLD is treated as an ordinary name
  // and Python's normal resolution applies.
  if(
    !active_old_snapshots.empty() &&
    is_node_type(json_member(expr, "value"), "Name") &&
    json_string(json_member(json_member(expr, "value"), "id")) == "OLD")
  {
    auto it = active_old_snapshots.find(attr);
    if(it != active_old_snapshots.end())
      return it->second;
  }

  // Math module constants: math.pi, math.e, etc.
  // Check BEFORE converting value (which would fail for module names)
  if(
    json_member(expr, "value").is_object() &&
    is_node_type(json_member(expr, "value"), "Name"))
  {
    std::string obj_name =
      json_string(json_member(json_member(expr, "value"), "id"));
    if(obj_name == "math")
    {
      if(attr == "pi")
        return double_to_floatbv(M_PI);
      if(attr == "e")
        return double_to_floatbv(M_E);
      if(attr == "tau")
        return double_to_floatbv(2.0 * M_PI);
      if(attr == "inf")
      {
        ieee_floatt v{
          ieee_float_spect::double_precision(),
          ieee_floatt::rounding_modet::ROUND_TO_EVEN};
        v.make_plus_infinity();
        return v.to_expr();
      }
      if(attr == "nan")
      {
        ieee_floatt v{
          ieee_float_spect::double_precision(),
          ieee_floatt::rounding_modet::ROUND_TO_EVEN};
        v.make_NaN();
        return v.to_expr();
      }
    }
    if(obj_name == "string")
    {
      // PLR: string module constants. CPython's `string` module
      // exposes a handful of static character-class strings.
      // Map each here so `string.digits == "0123456789"` etc.
      // fold directly without going through the library lookup
      // (which currently leaves them as nondet symbols).
      static const std::map<std::string, std::string> consts = {
        {"ascii_lowercase", "abcdefghijklmnopqrstuvwxyz"},
        {"ascii_uppercase", "ABCDEFGHIJKLMNOPQRSTUVWXYZ"},
        {"ascii_letters",
         "abcdefghijklmnopqrstuvwxyz"
         "ABCDEFGHIJKLMNOPQRSTUVWXYZ"},
        {"digits", "0123456789"},
        {"hexdigits", "0123456789abcdefABCDEF"},
        {"octdigits", "01234567"},
        {"punctuation", "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~"},
        {"whitespace", " \t\n\r\x0b\x0c"},
        {"printable",
         "0123456789"
         "abcdefghijklmnopqrstuvwxyz"
         "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
         "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~"
         " \t\n\r\x0b\x0c"}};
      auto it = consts.find(attr);
      if(it != consts.end())
        return python_string_literal(it->second);
    }

    // General imported-module constant: e.g. re.IGNORECASE / re.DOTALL and
    // any module-level `NAME = <literal>` in a library stub. When the module
    // is imported and python::<attr> is a registered symbol holding a
    // constant value, fold to that value instead of a nondet attribute read.
    // (Class/function attributes have no constant value and are left to the
    // normal path.)
    if(imported_modules.count(obj_name) > 0)
    {
      const symbolt *cs = symbol_table.lookup(irep_idt{"python::" + attr});
      // (not a global rebound through the module somewhere: its initial
      // value is not its value then)
      if(
        cs != nullptr && cs->value.is_not_nil() && cs->value.is_constant() &&
        module_attributes_stored().count(attr) == 0)
        return cs->value;
      // Non-constant module-level variable (e.g. `sys.argv`, a list struct):
      // return the SYMBOL as an lvalue read -- len()/subscript then operate on
      // the registered stub value instead of a nondet attribute (which raised
      // spurious not-subscriptable TypeErrors on `sys.argv[1]`, 3 real-world
      // benchmarks). Same python::<attr> keying (and the same main-module
      // name-collision caveat) as the constant fold above.
      if(
        cs != nullptr && cs->is_lvalue && cs->is_state_var &&
        cs->type.id() != ID_code)
      {
        // A nondet-initialised list-typed module global (sys.argv): assume the
        // bounded-container model on its length at each read (intrinsic,
        // inventory D -- the same assumption every nondet-list creation makes;
        // an uninitialised global otherwise has an unconstrained length, and
        // e.g. `len(sys.argv) >= 0` would spuriously fail).
        if(is_python_list_type(cs->type))
        {
          const signedbv_typet i64{64};
          member_exprt len{cs->symbol_expr(), "length", i64};
          pending_checks.push_back(code_assumet{and_exprt{
            binary_relation_exprt{len, ID_ge, from_integer(0, i64)},
            binary_relation_exprt{
              len, ID_le, from_integer(PYTHON_MAX_LIST_LENGTH, i64)}}});
          // Representation invariant for STRING elements: {0, NULL}
          // is reserved as the typed-slot None marker, so a nondet
          // list-of-str global (sys.argv) must not hand out
          // elements aliasing it (isinstance/is-None recognizers
          // key on data == NULL). In-range slots only.
          const auto &lst = to_struct_type(cs->type);
          const auto &dat = to_array_type(lst.components()[1].type());
          if(
            is_python_string_type(dat.element_type()) &&
            !python_smt_string_native_flag())
          {
            member_exprt data_arr{cs->symbol_expr(), "data", dat};
            mp_integer capi;
            std::size_t cap = PYTHON_MAX_LIST_LENGTH;
            if(
              dat.size().is_constant() &&
              !to_integer(to_constant_expr(dat.size()), capi))
              cap = numeric_cast_v<std::size_t>(capi);
            for(std::size_t i = 0; i < cap; i++)
            {
              exprt idx = from_integer(i, i64);
              pending_checks.push_back(code_assumet{or_exprt{
                binary_relation_exprt{idx, ID_ge, len},
                notequal_exprt{
                  member_exprt{
                    index_exprt{data_arr, idx},
                    "data",
                    pointer_typet{unsignedbv_typet{8}, 64}},
                  null_pointer_exprt{
                    pointer_typet{unsignedbv_typet{8}, 64}}}}});
            }
          }
        }
        return cs->symbol_expr();
      }
    }
  }

  exprt value = convert_expression(json_member(expr, "value"));

  if(value.is_nil())
    return nil_exprt{};

  // PLR §6.10: 'AttributeError: 'NoneType' object has no
  // attribute X'. Reading any attribute on None raises
  // AttributeError. Set __exception_active=True with
  // AttributeError tag and emit a nondet python_value result so
  // the rest of the conversion has something to bind. Mirrors
  // the iter-None / ordering-with-None / len(None) shape.
  if(is_python_none(value, symbol_table))
  {
    pending_checks.push_back(raise_if(true_exprt{}, "AttributeError"));
    return side_effect_expr_nondett{python_value_type(), get_location(expr)};
  }

  // PLR §3.3.2: a class that overrides __getattribute__ (intercepts EVERY
  // attribute access) or __setattr__ (intercepts every write, so a stored
  // field value can no longer be trusted) is not modelled by the frontend.
  // Reading the struct field directly would silently return a wrong value
  // (e.g. the `__setattr__` that stores a str into an int field -> the read
  // returns a stale int instead of raising TypeError when used). Over-
  // approximate such an instance read to a nondet python_value (Any), so a
  // subsequent use routes through the operator/subscript/call tag obligations
  // (a possible TypeError) instead of fabricating a concrete value. NOTE:
  // __getattr__ (the MISSING-attribute fallback only) is modelled precisely
  // via emit_getattr_fallback and is deliberately NOT over-approximated. The
  // class object itself (ClassName.attr) is excluded -- instance dunders do
  // not intercept class-object access.
  {
    std::string rcls;
    if(
      value.type().id() == ID_pointer &&
      to_pointer_type(value.type()).base_type().id() == ID_struct)
      rcls = id2string(
        to_struct_type(to_pointer_type(value.type()).base_type()).get_tag());
    else if(value.type().id() == ID_struct)
      rcls = id2string(to_struct_type(value.type()).get_tag());
    if(rcls.compare(0, 13, "python_class_") == 0)
    {
      const std::string bare = rcls.substr(13);
      bool is_class_object =
        value.id() == ID_symbol &&
        id2string(to_symbol_expr(value).get_identifier()) == "python::" + bare;
      if(
        !is_class_object && (class_mro_defines(bare, "__getattribute__") ||
                             class_mro_defines(bare, "__setattr__")))
        return side_effect_expr_nondett{
          python_value_type(), get_location(expr)};
    }
  }

  // PLR 6.3.1: reading an attribute a value of a built-in type does not
  // have raises AttributeError (attribute_presence: the parsing
  // interpreter's dir() of the type; an int may stand for an object the
  // model does not know, so only a computed or folded int is decided). A
  // class instance is handled below.
  {
    const typet &vt = value.type();
    const bool instance =
      (vt.id() == ID_pointer &&
       to_pointer_type(vt).base_type().id() == ID_struct &&
       id2string(to_struct_type(to_pointer_type(vt).base_type()).get_tag())
           .rfind("python_class_", 0) == 0) ||
      (vt.id() == ID_struct &&
       id2string(to_struct_type(vt).get_tag()).rfind("python_class_", 0) ==
         0) ||
      (vt.id() == ID_struct_tag &&
       id2string(to_struct_tag_type(vt).get_identifier())
           .rfind("tag-python_class_", 0) == 0);
    if(!instance && !is_python_value_type(vt))
    {
      const attribute_presencet p = attribute_presence(value, attr);
      if(p.absent.is_true())
      {
        emit_conditional_exception(true_exprt{}, "AttributeError");
        return side_effect_expr_nondett{
          python_value_type(), get_location(expr)};
      }
    }
  }
  // If value is a pointer (self in a method), dereference first
  if(value.type().id() == ID_pointer)
  {
    const auto &base = to_pointer_type(value.type()).base_type();
    if(base.id() == ID_struct)
    {
      const auto &st = to_struct_type(base);
      // §11b: @property dispatch on a pointer receiver (self, or a
      // class-typed parameter). The getter is resolved via the MRO so
      // own and inherited properties both work; without this the read
      // fell through to a field/nondet.
      {
        std::string ptag = id2string(st.get_tag());
        if(ptag.substr(0, 13) == "python_class_")
        {
          exprt pg =
            emit_property_get(ptag.substr(13), attr, value, get_location(expr));
          if(!pg.is_nil())
            return pg;
          exprt dg = emit_descriptor_get(
            ptag.substr(13), attr, value, get_location(expr));
          if(!dg.is_nil())
            return dg;
          // PLR §3.3.2.4: reading a non-slot attribute on a fully slots-
          // enforced instance is an AttributeError (closed attribute set).
          if(slots_read_forbidden(ptag.substr(13), attr))
          {
            emit_conditional_exception(true_exprt{}, "AttributeError");
            return side_effect_expr_nondett{
              python_value_type(), get_location(expr)};
          }
          if(plain_missing_attr_read(ptag.substr(13), attr, st))
          {
            emit_conditional_exception(true_exprt{}, "AttributeError");
            return side_effect_expr_nondett{
              python_value_type(), get_location(expr)};
          }
        }
      }
      if(st.has_component(attr))
      {
        // PLR §9.4: instance attribute read on a class
        // instance. If the attribute is a class-level
        // attribute (defined at class body, not via
        // self.X = in __init__), emit a shadow-fallback
        // ternary: read from instance if the synthetic
        // __shadow_<attr> flag is set, else fall back to
        // the class object's storage so updates to
        // Class.<attr> propagate to instances that have
        // not shadowed the field.
        std::string tag = id2string(st.get_tag());
        std::string cls_name =
          tag.substr(0, 13) == "python_class_" ? tag.substr(13) : tag;
        auto cla_it = class_level_attrs.find(cls_name);
        std::string shadow_name = "__shadow_" + attr;
        {
          // PLR §3.3.2: a method shadowed by an instance attribute.
          // `if(__shadow_m) instance.m else <nondet>` — the unshadowed
          // fallback is a sound nondet over-approximation.
          auto msa_it = method_shadow_attrs.find(cls_name);
          if(
            msa_it != method_shadow_attrs.end() &&
            msa_it->second.count(attr) > 0 && st.has_component(shadow_name))
          {
            dereference_exprt msd{value};
            member_exprt instance_v{msd, attr, st.get_component(attr).type()};
            member_exprt shadow_raw{msd, shadow_name, c_bool_typet{8}};
            typecast_exprt shadow_flag{shadow_raw, bool_typet{}};
            // Unshadowed fallback: the actual bound method (exact), else
            // a sound nondet if it cannot be boxed.
            exprt fb =
              try_box_bound_method_read(value, attr, get_location(expr));
            if(fb.is_nil() || fb.type() != instance_v.type())
              fb = side_effect_expr_nondett{
                st.get_component(attr).type(), get_location(expr)};
            return if_exprt{shadow_flag, std::move(instance_v), std::move(fb)};
          }
        }
        if(
          cla_it != class_level_attrs.end() && cla_it->second.count(attr) > 0 &&
          st.has_component(shadow_name))
        {
          // PLR §3.3.2: resolve fallback class storage via
          // MRO walk. If cls_name owns the attr, this returns
          // its own class object; if cls_name inherits the
          // attr, this returns the ancestor that owns it. The
          // distinction matters when the ancestor's class
          // storage is mutated at runtime (`Parent.attr = X`)
          // — without MRO walk the subclass's stale init-time
          // copy is read instead of the parent's updated
          // storage.
          auto mro_owner = mro_owner_class_object(cls_name, attr);
          if(mro_owner)
          {
            dereference_exprt deref{value};
            member_exprt instance_v{deref, attr, st.get_component(attr).type()};
            member_exprt shadow_raw{deref, shadow_name, c_bool_typet{8}};
            typecast_exprt shadow_flag{shadow_raw, bool_typet{}};
            // (the storage of the instance's own class along its MRO)
            exprt class_v = class_storage_read(
              deref, cls_name, attr, st.get_component(attr).type());
            // §11: a bare-annotation field with no class default and
            // no definite __init__ assignment is unbound until the
            // instance writes it — reading it unshadowed is an
            // AttributeError, not a silent zero/class-storage read.
            auto ae_it = class_attrerror_fields.find(cls_name);
            if(
              ae_it != class_attrerror_fields.end() &&
              ae_it->second.count(attr))
              emit_conditional_exception(
                not_exprt{shadow_flag}, "AttributeError");
            return if_exprt{
              shadow_flag, std::move(instance_v), std::move(class_v)};
          }
        }
        // PLR §7.5/§6.10: a `del`-tracked attribute that has been deleted (its
        // per-instance __present_<attr> flag is false) raises AttributeError on
        // read. The flag is set true by any store and false by `del c.a`; a
        // never-assigned del-tracked attr is absent (flag defaults false).
        {
          const std::string present_name = "__present_" + attr;
          if(st.has_component(present_name))
          {
            member_exprt present_raw{
              dereference_exprt{value}, present_name, c_bool_typet{8}};
            emit_conditional_exception(
              not_exprt{typecast_exprt{present_raw, bool_typet{}}},
              "AttributeError");
          }
        }
        return member_exprt{
          dereference_exprt{value}, attr, st.get_component(attr).type()};
      }
    }
  }

  // For struct types (classes), access the member directly.
  // PLR §3.3.2: an @property-decorated method is accessed
  // like a field — emit the call with self as sole arg.
  if(value.type().id() == ID_struct)
  {
    const auto &st = to_struct_type(value.type());
    std::string stag = id2string(st.get_tag());
    if(stag.substr(0, 13) == "python_class_")
    {
      // §11b: @property dispatch (own or inherited via MRO).
      exprt pg = emit_property_get(
        stag.substr(13), attr, address_of_exprt{value}, get_location(expr));
      if(!pg.is_nil())
        return pg;
      exprt dg = emit_descriptor_get(
        stag.substr(13), attr, address_of_exprt{value}, get_location(expr));
      if(!dg.is_nil())
        return dg;
      // PLR §3.3.2.4: reading a non-slot attribute on a fully slots-enforced
      // instance is an AttributeError (closed attribute set).
      if(slots_read_forbidden(stag.substr(13), attr))
      {
        emit_conditional_exception(true_exprt{}, "AttributeError");
        return side_effect_expr_nondett{
          python_value_type(), get_location(expr)};
      }
      if(plain_missing_attr_read(stag.substr(13), attr, st))
      {
        emit_conditional_exception(true_exprt{}, "AttributeError");
        return side_effect_expr_nondett{
          python_value_type(), get_location(expr)};
      }
    }
    if(st.has_component(attr))
    {
      // PLR §9.4: same shadow-fallback as the pointer-base
      // path above. `obj.x` on a struct-typed value: if x is
      // a class-level attribute and obj is not the class
      // object itself, route through the ternary so reads
      // see updated class storage when the instance hasn't
      // shadowed the attribute. The `obj is the class object`
      // case is detected by comparing the symbol identifier
      // to `python::<class_name>` — class-object Name reads
      // resolve to that symbol and want direct access.
      std::string tag = id2string(st.get_tag());
      std::string cls_name =
        tag.substr(0, 13) == "python_class_" ? tag.substr(13) : tag;
      auto cla_it = class_level_attrs.find(cls_name);
      std::string shadow_name = "__shadow_" + attr;
      bool is_class_object = false;
      if(value.id() == ID_symbol)
      {
        std::string sid = id2string(to_symbol_expr(value).get_identifier());
        if(sid == "python::" + cls_name)
          is_class_object = true;
      }
      if(
        !is_class_object && cla_it != class_level_attrs.end() &&
        cla_it->second.count(attr) > 0 && st.has_component(shadow_name))
      {
        // PLR §3.3.2: method shadowed by an instance attribute (struct
        // receiver) — see the pointer-receiver branch above. Placed
        // before the class-storage fallback because methods have no
        // class-object data field to fall back to (nondet instead).
        auto msa_it = method_shadow_attrs.find(cls_name);
        if(
          msa_it != method_shadow_attrs.end() && msa_it->second.count(attr) > 0)
        {
          member_exprt instance_v{value, attr, st.get_component(attr).type()};
          member_exprt shadow_raw{value, shadow_name, c_bool_typet{8}};
          typecast_exprt shadow_flag{shadow_raw, bool_typet{}};
          exprt fb = try_box_bound_method_read(value, attr, get_location(expr));
          if(fb.is_nil() || fb.type() != instance_v.type())
            fb = side_effect_expr_nondett{
              st.get_component(attr).type(), get_location(expr)};
          return if_exprt{shadow_flag, std::move(instance_v), std::move(fb)};
        }
      }
      if(
        !is_class_object && cla_it != class_level_attrs.end() &&
        cla_it->second.count(attr) > 0 && st.has_component(shadow_name))
      {
        // PLR §3.3.2: MRO walk for class-storage fallback.
        auto mro_owner = mro_owner_class_object(cls_name, attr);
        if(mro_owner)
        {
          member_exprt instance_v{value, attr, st.get_component(attr).type()};
          member_exprt shadow_raw{value, shadow_name, c_bool_typet{8}};
          typecast_exprt shadow_flag{shadow_raw, bool_typet{}};
          // (the storage of the object's own class along its MRO)
          exprt class_v = class_storage_read(
            value, cls_name, attr, st.get_component(attr).type());
          // §11: see pointer-receiver branch above.
          auto ae_it = class_attrerror_fields.find(cls_name);
          if(ae_it != class_attrerror_fields.end() && ae_it->second.count(attr))
            emit_conditional_exception(
              not_exprt{shadow_flag}, "AttributeError");
          return if_exprt{
            shadow_flag, std::move(instance_v), std::move(class_v)};
        }
      }
      // PLR §3.3.2: when value IS the class object itself
      // (e.g. `Subclass.attr` direct read), redirect to the
      // owning class via MRO if Subclass doesn't own the
      // attr. Without this, `Subclass.attr` returns the
      // stale init-time copy.
      if(
        is_class_object && cla_it != class_level_attrs.end() &&
        cla_it->second.count(attr) > 0)
      {
        auto owned_it = class_owned_attrs.find(cls_name);
        bool owns_here =
          owned_it != class_owned_attrs.end() && owned_it->second.count(attr);
        if(!owns_here)
        {
          if(auto mro_owner = mro_owner_class_object(cls_name, attr))
            return member_exprt{
              *mro_owner, attr, st.get_component(attr).type()};
        }
      }
      // PLR §7.5/§6.10: del-tracked attribute read guard (direct-struct path;
      // mirrors the pointer path). AttributeError when __present_<attr> false.
      {
        const std::string present_name = "__present_" + attr;
        if(st.has_component(present_name))
          emit_conditional_exception(
            not_exprt{typecast_exprt{
              member_exprt{value, present_name, c_bool_typet{8}},
              bool_typet{}}},
            "AttributeError");
      }
      return member_exprt{value, attr, st.get_component(attr).type()};
    }
  }

  // Attribute accesses on an already-opaque tagged python_value
  // base are the common case for imported module symbols and
  // unannotated parameters. The only information we can return is
  // a fresh nondet, so log at debug level (or warning level if
  // --python-strict-warnings is set) rather than falling through
  // to the louder 'attribute ...' path.
  const bool base_is_module_value =
    (value.type().id() == ID_struct_tag &&
     id2string(to_struct_tag_type(value.type()).get_identifier()) ==
       std::string{PYTHON_VALUE_TAG});
  if(base_is_module_value)
  {
    // PLR 6.3.1: where the value's runtime type has no such attribute the
    // read raises AttributeError (attribute_presence, by its tag)
    {
      value = evaluate_once(value);
      // By its tag only: deciding a class instance by its class (a
      // dereference of its class tag per class) doubled the solver time of
      // a harness; hasattr decides it.
      const attribute_presencet p = attribute_presence(value, attr, false);
      if(!p.absent.is_false())
        emit_conditional_exception(p.absent, "AttributeError");
      // an instance of a class with a presence flag for the attribute:
      // by its class tag (only such classes are tested)
      const std::string present = "__present_" + attr;
      for(const auto &[cname, ct] : class_types)
      {
        const auto tid = class_tag_ids.find(cname);
        if(!ct.has_component(present) || tid == class_tag_ids.end())
          continue;
        const exprt class_ptr = python_value_class_ptr(value);
        const dereference_exprt class_tag{
          typecast_exprt{class_ptr, pointer_typet{signedbv_typet{32}, 64}},
          signedbv_typet{32}};
        const dereference_exprt inst{
          typecast_exprt{class_ptr, pointer_typet{ct, 64}}};
        emit_conditional_exception(
          and_exprt{
            and_exprt{
              python_value_is(value, python_type_tagt::CLASS),
              equal_exprt{
                class_tag, from_integer(tid->second, signedbv_typet{32})}},
            not_exprt{typecast_exprt{
              member_exprt{inst, present, c_bool_typet{8}}, bool_typet{}}}},
          "AttributeError");
      }
    }
    // PLR 3.3.2, 6.3.1: the field of the instance's class. Each class
    // that has the attribute is read through its own struct type, by the
    // instance's class tag (read once); the results join as one type or
    // as tagged values.
    auto read_of =
      [&](const std::string &cls_name, const struct_typet &cls_type) -> exprt
    {
      const typet &field_type = cls_type.get_component(attr).type();
      exprt class_ptr = python_value_class_ptr(value);
      pointer_typet cls_ptr_type{cls_type, 64};
      dereference_exprt deref{
        typecast_exprt{class_ptr, cls_ptr_type}, cls_type};
      // PLR §9.4: shadow-fallback also through the tagged-
      // union read path so `o.x` for `o: python_value` bound
      // to a class instance sees updated class storage when
      // the instance hasn't shadowed.
      auto cla_it = class_level_attrs.find(cls_name);
      std::string shadow_name = "__shadow_" + attr;
      {
        // PLR §3.3.2: method shadowed by an instance attribute (tagged
        // python_value receiver) — nondet unshadowed fallback.
        auto msa_it = method_shadow_attrs.find(cls_name);
        if(
          msa_it != method_shadow_attrs.end() &&
          msa_it->second.count(attr) > 0 && cls_type.has_component(shadow_name))
        {
          member_exprt instance_v{deref, attr, field_type};
          member_exprt shadow_raw{deref, shadow_name, c_bool_typet{8}};
          typecast_exprt shadow_flag{shadow_raw, bool_typet{}};
          exprt fb = try_box_bound_method_read(deref, attr, get_location(expr));
          if(fb.is_nil() || fb.type() != instance_v.type())
            fb = side_effect_expr_nondett{field_type, get_location(expr)};
          return if_exprt{shadow_flag, std::move(instance_v), std::move(fb)};
        }
      }
      if(
        cla_it != class_level_attrs.end() && cla_it->second.count(attr) > 0 &&
        cls_type.has_component(shadow_name))
      {
        // PLR §3.3.2: MRO walk for class-storage fallback.
        auto mro_owner = mro_owner_class_object(cls_name, attr);
        if(mro_owner)
        {
          member_exprt instance_v{deref, attr, field_type};
          member_exprt shadow_raw{deref, shadow_name, c_bool_typet{8}};
          typecast_exprt shadow_flag{shadow_raw, bool_typet{}};
          member_exprt class_v{*mro_owner, attr, field_type};
          return if_exprt{
            shadow_flag, std::move(instance_v), std::move(class_v)};
        }
      }
      return member_exprt{std::move(deref), attr, field_type};
    };
    std::vector<std::pair<int, exprt>> reads;
    for(const auto &[cls_name, cls_type] : class_types)
    {
      if(!cls_type.has_component(attr))
        continue;
      const auto tid = class_tag_ids.find(cls_name);
      reads.emplace_back(
        tid == class_tag_ids.end() ? -1 : tid->second,
        read_of(cls_name, cls_type));
    }
    if(reads.size() == 1)
      return reads.front().second;
    if(!reads.empty())
    {
      const source_locationt loc = get_location(expr);
      auto temp = [&](const std::string &stem, const typet &t)
      {
        static unsigned ctr = 0;
        const std::string nm = stem + std::to_string(ctr++);
        const irep_idt id{qualify_name(nm)};
        symbolt ts{id, t, "python"};
        ts.base_name = nm;
        ts.is_lvalue = true;
        ts.is_state_var = true;
        ts.is_static_lifetime = current_function.empty();
        symbol_table.add(ts);
        return symbol_table.lookup_ref(id).symbol_expr();
      };
      const symbol_exprt class_tag = temp("__attr_class_", signedbv_typet{32});
      pending_checks.push_back(code_frontend_assignt{
        class_tag,
        if_exprt{
          python_value_is(value, python_type_tagt::CLASS),
          dereference_exprt{
            typecast_exprt{
              python_value_class_ptr(value),
              pointer_typet{signedbv_typet{32}, 64}},
            signedbv_typet{32}},
          from_integer(-1, signedbv_typet{32})}});
      bool same = true;
      for(const auto &r : reads)
        same = same && r.second.type() == reads.front().second.type();
      // one type: the field itself, of the instance's class (an lvalue, so
      // that a method mutating it, `o.l.append(x)`, reaches the object)
      if(same)
      {
        exprt chain = reads.back().second;
        for(std::size_t i = reads.size() - 1; i-- > 0;)
          if(reads[i].first >= 0)
            chain = if_exprt{
              equal_exprt{
                class_tag, from_integer(reads[i].first, signedbv_typet{32})},
              reads[i].second,
              chain};
        // a reference (a pointer field): the pointer, read once
        if(chain.type().id() == ID_pointer)
        {
          symbol_exprt p = temp("__attr_ref_", chain.type());
          pending_checks.push_back(code_frontend_assignt{p, std::move(chain)});
          // (convert_attribute dereferences a list or dict field)
          p.set("#python_field_reference", true);
          return exprt{p};
        }
        return chain;
      }
      const typet rt = python_value_type();
      const symbol_exprt res = temp("__attr_read_", rt);
      pending_checks.push_back(
        code_frontend_assignt{res, side_effect_expr_nondett{rt, loc}});
      for(auto &[tid, v] : reads)
      {
        if(tid < 0)
          continue;
        exprt w = v;
        if(w.type() != rt)
        {
          if(!can_wrap_method_result(w.type()))
            continue; // (any value)
          w = wrap_value(w);
        }
        pending_checks.push_back(code_ifthenelset{
          equal_exprt{class_tag, from_integer(tid, signedbv_typet{32})},
          code_frontend_assignt{res, std::move(w)}});
      }
      return exprt{res};
    }
    log_overapprox("attribute '" + attr + "': using nondet over-approximation");
    return side_effect_expr_nondett{python_int_type(), source_locationt{}};
  }

  // §11b: CPython calls __getattr__ when normal lookup fails. Try it
  // before over-approximating an unresolved attribute as nondet.
  {
    exprt ga = emit_getattr_fallback(value, attr, get_location(expr));
    if(!ga.is_nil())
      return ga;
  }

  // PLR §3.3.2: a bare read of a method name (not called here, not an
  // alias target) — box it as a runtime bound-method value so it can be
  // stored/passed/returned and dispatched later.
  {
    exprt bm = try_box_bound_method_read(value, attr, get_location(expr));
    if(!bm.is_nil())
      return bm;
  }

  log_overapprox("attribute '" + attr + "': using nondet over-approximation");
  return side_effect_expr_nondett{python_int_type(), source_locationt{}};
}

exprt python_convertert::try_box_bound_method_read(
  const exprt &value,
  const std::string &attr,
  const source_locationt &loc)
{
  // Normalise the receiver to a struct-typed expr + extract its class.
  exprt recv = value;
  typet rt = recv.type();
  if(rt.id() == ID_pointer)
  {
    recv = dereference_exprt{recv};
    rt = recv.type();
  }
  std::string cls_name;
  if(rt.id() == ID_struct)
    cls_name = id2string(to_struct_type(rt).get_tag());
  else if(rt.id() == ID_struct_tag)
    cls_name = id2string(to_struct_tag_type(rt).get_identifier());
  else
    return nil_exprt{};
  if(cls_name.rfind("tag-", 0) == 0)
    cls_name = cls_name.substr(4);
  if(cls_name.rfind("python_class_", 0) == 0)
    cls_name = cls_name.substr(13);

  // Resolve `attr` as a method across the MRO (own class first).
  std::vector<std::string> chain{cls_name};
  auto mro_it = class_mro.find(cls_name);
  if(mro_it != class_mro.end())
    chain = mro_it->second;
  for(const std::string &anc : chain)
  {
    // @property reads are values, not bound methods — leave them.
    auto pit = class_property_methods.find(anc);
    if(pit != class_property_methods.end() && pit->second.count(attr) > 0)
      return nil_exprt{};
    const symbolt *ms =
      symbol_table.lookup(irep_idt{"python::" + anc + "::" + attr});
    if(ms != nullptr && ms->type.id() == ID_code)
      return box_bound_method(ms->name, recv, loc);
  }
  return nil_exprt{};
}

// PLR §6.2.7: Dictionary displays
// Build a python_dict value from (key, value) pairs. Determines the
// key/value element types (promoting to the tagged union when
// heterogeneous), de-duplicates equal *constant* keys (PLR §6.4: a dict has
// at most one entry per key; the LAST value wins, matching Python's
// overwrite semantics — symbolic keys cannot be compared at conversion time
// and are kept as-is), pads to PYTHON_MAX_DICT_SIZE, and guards over-capacity.
// Shared by convert_dict (dict literals) and dict.fromkeys.
exprt python_convertert::allocate_boxed_leaf(
  const exprt &value,
  const typet &leaf_type)
{
  // Per-instance heap object (mirrors the closure capture-record allocation):
  // each execution of this construction site allocates a DISTINCT object, and
  // the container copies the pointer VALUE at construction, so values boxed in
  // a container built more than once (function return / loop) do not alias.
  pointer_typet ptr_type{leaf_type, 64};
  static unsigned box_ctr = 0;
  std::string pn = "__box_ptr_" + std::to_string(box_ctr++);
  irep_idt pid{qualify_name(pn)};
  if(symbol_table.lookup(pid) == nullptr)
  {
    symbolt ps{pid, ptr_type, "python"};
    ps.base_name = pn;
    ps.is_lvalue = true;
    ps.is_state_var = true;
    ps.is_static_lifetime = current_function.empty();
    symbol_table.add(ps);
  }
  symbol_exprt ptr = symbol_table.lookup_ref(pid).symbol_expr();
  namespacet ns{symbol_table};
  // A non-fixed-width leaf (smt_string / integer_typet) has no byte size; use
  // a fixed nonzero size so each ID_allocate yields a DISTINCT dynamic object
  // (a zero size collapses them to one, re-introducing aliasing).
  auto computed = pointer_offset_size(leaf_type, ns);
  std::size_t bytes = (computed.has_value() && *computed > bytest{0})
                        ? numeric_cast_v<std::size_t>(*computed)
                        : 16;
  exprt size = from_integer(bytes, size_type());
  side_effect_exprt alloc{
    ID_allocate, {size, false_exprt{}}, ptr_type, source_locationt{}};
  pending_checks.push_back(code_frontend_assignt{ptr, alloc});
  pending_checks.push_back(
    code_frontend_assignt{dereference_exprt{ptr}, value});
  return std::move(ptr);
}

exprt python_convertert::tagged_int_value(const exprt &v)
{
  const exprt is_bool = python_value_is(v, python_type_tagt::BOOL);
  const exprt is_int = python_value_is(v, python_type_tagt::INT);
  emit_conditional_exception(not_exprt{or_exprt{is_int, is_bool}}, "TypeError");
  return if_exprt{
    is_bool,
    typecast_exprt{
      notequal_exprt{
        python_value_bool(v), from_integer(0, python_value_bool(v).type())},
      python_int_type()},
    typecast_exprt::conditional_cast(python_value_int(v), python_int_type())};
}

exprt python_convertert::box_int_for_storage(const exprt &int_value)
{
  if(!unbounded_ints)
    return int_value;
  // Box the int behind a per-instance heap integer (allocate_boxed_leaf gives
  // a fresh object per execution; the dict-subscript const-fold is guarded
  // against re-reading the boxed pointer, see contains_boxed_leaf_pointer), so
  // a wrapped unbounded int keeps FULL PRECISION and does not alias across
  // instances of the same construction site.
  exprt v = int_value;
  // A non-numeric value here is a ROUTING bug in the caller (e.g. a
  // code-typed closure that should have taken the CLOSURE boxing);
  // casting it to Int would only crash later in the SMT backend with
  // a far-away diagnostic.
  INVARIANT(
    v.type().id() == ID_integer || v.type().id() == ID_signedbv ||
      v.type().id() == ID_unsignedbv || v.type().id() == ID_bool ||
      v.type().id() == ID_c_bool,
    "box_int_for_storage expects a numeric value, got " + v.type().id_string());
  if(v.type().id() != ID_integer)
    v = typecast_exprt{v, integer_typet{}};
  // INT-ID HANDLE (2026-07-21): the integer* box byte-extracted the pointed
  // mathematical integer when value sets failed to resolve (the same
  // unpack_struct family as string pointer boxing, probe-confirmed on
  // apigateway under --python-unbounded-ints --smt2). Arithmetic accepts
  // any Int term, so the inttab UF has no constant-recovery contract
  // (unlike the pv __str payload feeding the regex intrinsics).
  return int_to_handle(v);
}

// PLR §3: the canonical hash/equality key of a CONSTANT container key/element,
// over the full constant lattice. Two keys coalesce in a dict/set display iff
// their canonical_key strings are equal. Handles numeric cross-type
// (`1 == 1.0 == True` -> "n:<int>"), non-integral float (distinct, by bits),
// str VALUE, None (singleton), and -- recursively -- tuples (element-wise), so
// `(1, 2)` and `(1, 2.0)` canonicalise identically. Returns nullopt for a
// symbolic / non-constant / unknown key (SOUND: two such keys are never proven
// equal, so they are not merged). Shared by build_dict_value and the set-literal
// builder -- the container-key canonicalisation whole-group.
std::optional<std::string>
python_convertert::canonical_key(const exprt &e) const
{
  if(is_python_none_constant(e))
    return std::string{"N"};
  if(std::optional<mp_integer> nk = python_numeric_key(e))
    return "n:" + integer2string(*nk);
  if(e.is_constant() && e.type().id() == ID_floatbv)
  {
    ieee_floatt f(
      to_constant_expr(e), ieee_floatt::rounding_modet::ROUND_TO_EVEN);
    if(f.is_NaN() || f.is_infinity())
      return std::nullopt; // NaN != NaN; not a stable key
    return "f:" + id2string(to_constant_expr(e).get_value());
  }
  if(is_python_string_type(e.type()))
  {
    std::optional<std::string> s = extract_string_value(e);
    if(s.has_value())
      return "s:" + *s;
    return std::nullopt; // symbolic string
  }
  if(is_python_tuple_type(e.type()) && e.id() == ID_struct)
  {
    std::string acc = "t:(";
    for(const exprt &op : e.operands())
    {
      std::optional<std::string> ck = canonical_key(op);
      if(!ck.has_value())
        return std::nullopt; // a symbolic element -> tuple not canonicalisable
      acc += *ck + ",";
    }
    acc += ")";
    return acc;
  }
  return std::nullopt;
}

exprt python_convertert::build_dict_value(
  std::vector<std::pair<exprt, exprt>> pairs,
  const source_locationt &loc)
{
  // Python-equality soundness guard (PLR 6.10.1, the __eq__ audit):
  // every equality this constructor and its consumers apply --
  // conversion-time dedup, lookup folds, runtime scans, quantified
  // witnesses -- is STRUCTURAL/denotational. Python's key equality
  // for CLASS instances is IDENTITY by default and user __eq__ when
  // defined; both diverge from structural in BOTH directions
  // (missing dedup let len(d) == 3 falsely prove where CPython has
  // 2; a structural lookup match falsely proved no-KeyError where
  // CPython raises). REJECT the program loudly instead of modelling
  // it wrong: a definite property + a cut, the fail-closed
  // convention.
  // python_value keys are EXEMPT: their runtime comparator
  // (value_equal) is tag-aware -- structural for the fixed-eq scalar
  // tags, sound-NONDET for CLASS/container tags -- and the
  // conversion-time dedup cannot merge them (canonical_key sees
  // constants only; per-instance wraps have distinct trees). DIRECT
  // class-typed keys classify three ways (PLR 3.3 / 6.2.7):
  // - __eq__ WITHOUT __hash__: CPython sets __hash__ = None, the
  //   instance is UNHASHABLE -- key insertion raises TypeError.
  // - __eq__ AND __hash__: the user-eq dispatch tier -- runtime
  //   construction through a per-slot __eq__ CALL scan (dedup IS
  //   the replace-or-insert store semantics: key object + position
  //   from the FIRST occurrence, value from the LAST). Repeated
  //   SYNTACTICALLY IDENTICAL key expressions are rejected: the
  //   same OBJECT stored twice dedups by IDENTITY in CPython even
  //   when __eq__(x, x) is False, which by-value storage cannot
  //   model.
  // - default equality (identity): rejected -- by-value keys lose
  //   object identity.
  {
    std::string key_cls;
    for(const auto &p : pairs)
    {
      const std::string c = class_name_of_type(p.first.type());
      if(!c.empty())
      {
        key_cls = c;
        break;
      }
    }
    // --python-ref-instances: DEFAULT-equality class keys under the
    // flag use IDENTITY = POINTER equality. A key that converts as
    // the dereference of a heap-instance pointer stores the POINTER
    // (the object's identity token): lookups compare pointers -- a
    // PURE term, so the bounded scans, the dedup, and even the
    // quantified witness compose natively. Rebinding hazards are
    // gone by construction (rebinding allocates FRESH storage).
    // Classes WITH __eq__ keep the user-eq dispatch tier below
    // (PLR 6.10.1: __eq__ overrides identity).
    if(
      python_ref_instances_flag() && !key_cls.empty() &&
      !class_defines_eq(key_cls))
    {
      bool all_identity = true;
      for(auto &p : pairs)
      {
        if(
          p.first.id() == ID_dereference &&
          p.first.operands()[0].id() == ID_symbol &&
          ref_instance_locals.count(
            to_symbol_expr(p.first.operands()[0]).get_identifier()) > 0)
        {
          p.first = p.first.operands()[0]; // the pointer IS the key
        }
        else
        {
          all_identity = false;
          break;
        }
      }
      if(all_identity)
      {
        // The generic constructor path below now sees pointer-typed
        // keys: plain equality (= identity), canonical_key cannot
        // merge them (non-constants), the scans compare bits.
        key_cls.clear();
      }
      else
        emit_eq_semantics_guard(
          loc, "dict key (identity requires a bound instance)");
    }
    if(!key_cls.empty())
    {
      if(class_defines_eq(key_cls) && !class_defines_hash(key_cls))
      {
        // PLR 3.3: unhashable type -- TypeError at construction.
        emit_conditional_exception(true_exprt{}, "TypeError");
        return safe_zero(
          python_dict_type(pairs.front().first.type(), python_value_type()));
      }
      if(class_defines_eq(key_cls))
      {
        for(std::size_t a = 0; a < pairs.size(); a++)
          for(std::size_t b = a + 1; b < pairs.size(); b++)
            if(
              pairs[a].first.id() == ID_symbol &&
              pairs[a].first == pairs[b].first)
            {
              emit_eq_semantics_guard(
                loc, "repeated identical dict-key object");
              break;
            }
        return build_dict_value_user_eq(std::move(pairs), key_cls, loc);
      }
      emit_eq_semantics_guard(loc, "dict key");
    }
    else
    {
      for(const auto &p : pairs)
        if(
          !python_eq_is_structural(p.first.type()) &&
          !is_python_value_type(p.first.type()))
        {
          emit_eq_semantics_guard(loc, "dict key");
          break;
        }
    }
  }

  // De-dup equal constant keys (keep last value).
  {
    // PLR §3: coalesce keys equal under Python equality via the unified
    // canonical_key (numeric cross-type / non-integral float / str value / None
    // singleton / tuple element-wise -- so `(1,2)` and `(1,2.0)` coalesce). A
    // key with no canonical form (symbolic) falls back to exact-expr equality on
    // constants (sound: identical trees denote the same value; two symbolic keys
    // are never proven equal).
    std::vector<std::pair<exprt, exprt>> deduped;
    std::vector<std::optional<std::string>> dkeys;
    // COMPUTED keys over enumerated elements arrive as UNFOLDED
    // arithmetic trees (`0 % 2`, `1 % 2` from {x % 2: ...} over a
    // literal): fold them first, or canonical_key sees
    // non-constants and the PLR 6.2.7 clash dedup never fires
    // (len({x % 2: x for x in [0,1,2]}) came out 3). simplify_expr
    // is semantics-preserving, so this is a pure precision gain
    // for EVERY computed-key family at once.
    namespacet ns_dk{symbol_table};
    for(auto &p_mut : pairs)
      p_mut.first = simplify_expr(p_mut.first, ns_dk);
    for(const auto &p : pairs)
    {
      std::optional<std::string> ck = canonical_key(p.first);
      bool merged = false;
      for(std::size_t i = 0; i < deduped.size(); ++i)
      {
        bool eq;
        if(ck.has_value())
          eq = dkeys[i].has_value() && *dkeys[i] == *ck;
        else
          eq = !dkeys[i].has_value() && p.first.is_constant() &&
               deduped[i].first.is_constant() && deduped[i].first == p.first;
        if(eq)
        {
          deduped[i].second = p.second; // later value overwrites
          merged = true;
          break;
        }
      }
      if(!merged)
      {
        deduped.push_back(p);
        dkeys.push_back(ck);
      }
    }
    pairs = std::move(deduped);
  }

  // Determine key/value types from first pair
  typet key_type = pairs.empty() ? python_string_type() : pairs[0].first.type();
  typet val_type = pairs.empty() ? python_int_type() : pairs[0].second.type();
  // The dict may hold values of several categories (see
  // infer_container_element_classes): tagged values.
  if(force_pv_dict_values)
    val_type = python_value_type();

  // Heterogeneous-value detection: if any later value's type
  // disagrees with val_type, promote val_type to the tagged
  // union (python_value_type) so each value can be wrapped via
  // wrap_value rather than typecast through a smaller struct.
  for(std::size_t i = 1; i < pairs.size(); i++)
  {
    if(pairs[i].second.type() != val_type)
    {
      val_type = python_value_type();
      break;
    }
  }
  // Same for keys.
  for(std::size_t i = 1; i < pairs.size(); i++)
  {
    if(pairs[i].first.type() != key_type)
    {
      key_type = python_value_type();
      break;
    }
  }

  struct_typet dict_type = python_dict_type(key_type, val_type);
  const auto &keys_arr_type = to_array_type(dict_type.components()[1].type());
  const auto &vals_arr_type = to_array_type(dict_type.components()[2].type());
  // On native, string keys are string-id HANDLES (bv64): coerce_element
  // allocates/interns each stored key (padding is handle 0, whose strtab
  // image is unconstrained but never key-matched: reads are length-guarded).
  const typet &keys_elem_type = keys_arr_type.element_type();

  // Build keys array
  exprt::operandst key_elems;
  for(const auto &p : pairs)
  {
    exprt k = p.first;
    if(k.type() != key_type)
      k = is_python_value_type(key_type) ? wrap_value(k)
                                         : safe_typecast(k, key_type);
    // coerce_element allocates HANDLE keys under the native backend
    // (pointer key boxing carried the unresolved-deref weakness).
    key_elems.push_back(
      k.type() != keys_elem_type ? coerce_element(k, keys_elem_type) : k);
  }

  // Build values array. The STORED element type comes from the dict
  // type's values array (python_dict_type enforces the representation
  // invariant: str values become string-id handles under the native
  // backend), so route each value through coerce_element -- the single
  // write choke point that allocates handles / boxes as needed.
  const typet &vals_elem_type = vals_arr_type.element_type();
  exprt::operandst val_elems;
  for(const auto &p : pairs)
  {
    exprt v = p.second;
    if(v.type() != val_type)
      v = is_python_value_type(val_type) ? wrap_value(v)
                                         : safe_typecast(v, val_type);
    if(v.type() != vals_elem_type)
      v = coerce_element(v, vals_elem_type);
    val_elems.push_back(v);
  }

  exprt length =
    from_integer(static_cast<long long>(pairs.size()), signedbv_typet{64});

  // Over-capacity dict: bounded scans miss entries beyond the cap, so
  // report python-model-bound + cut at construction. NOT under
  // --python-smt-containers: the with-chain stores every literal
  // entry into the infinite arrays exactly, and lookups go through
  // the quantified witness (complete at any length) -- a 20-key
  // literal is fully representable.
  if(
    !python_smt_containers_flag() &&
    pairs.size() > static_cast<std::size_t>(PYTHON_MAX_DICT_SIZE))
  {
    emit_count_capacity_guard(
      pending_checks, length, PYTHON_MAX_DICT_SIZE, loc);
    key_elems.resize(PYTHON_MAX_DICT_SIZE);
    val_elems.resize(PYTHON_MAX_DICT_SIZE);
    length = from_integer(PYTHON_MAX_DICT_SIZE, signedbv_typet{64});
  }

  return struct_exprt{
    {length,
     build_list_data(std::move(key_elems), keys_arr_type),
     build_list_data(std::move(val_elems), vals_arr_type)},
    dict_type};
}

// "A dictionary display yields a new dictionary object."
exprt python_convertert::convert_dict(const jsont &expr)
{
  // A display the type analysis made a record (plan section 16.3).
  if(json_member(expr, "_rec").is_array())
    return convert_record_display(expr);
  const jsont &keys = json_member(expr, "keys");
  const jsont &values = json_member(expr, "values");

  if(!keys.is_array() || !values.is_array())
    return nil_exprt{};

  // Collect key-value pairs
  std::vector<std::pair<exprt, exprt>> pairs;
  auto key_it = as_array(keys).begin();
  auto val_it = as_array(values).begin();
  for(; key_it != as_array(keys).end(); ++key_it, ++val_it)
  {
    exprt k = convert_expression(*key_it);
    // PLR §3.2: a dict key must be hashable; a list/dict/set key raises
    // TypeError ('unhashable type').
    raise_if_unhashable(k);
    exprt v;
    // PLR §3.1: if the value is a Name resolving to an escaped
    // list/dict-typed symbol, wrap as `make_python_value(LIST/DICT,
    // &symbol)` — pointing to the original storage. Subsequent
    // mutations through this dict's value propagate to the symbol.
    bool wrapped_as_ref = false;
    if(is_node_type(*val_it, "Name"))
    {
      std::string vn = json_string(json_member(*val_it, "id"));
      irep_idt vq{qualify_name(vn)};
      if(escaped_mutables.count(vq) > 0)
      {
        const symbolt *vsym = symbol_table.lookup(vq);
        if(vsym != nullptr)
        {
          if(is_python_list_type(vsym->type))
          {
            v = make_python_value(
              python_type_tagt::LIST, address_of_exprt{vsym->symbol_expr()});
            wrapped_as_ref = true;
          }
          else if(is_python_dict_type(vsym->type))
          {
            v = make_python_value(
              python_type_tagt::DICT, address_of_exprt{vsym->symbol_expr()});
            wrapped_as_ref = true;
          }
        }
      }
    }
    if(!wrapped_as_ref)
      v = convert_expression(*val_it);
    if(k.is_nil() || v.is_nil())
      continue;
    pairs.emplace_back(k, v);
  }

  // Determine key/value types, dedup equal constant keys, build the struct.
  return build_dict_value(std::move(pairs), get_location(expr));
}
