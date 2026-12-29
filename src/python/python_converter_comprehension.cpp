/// Python to GOTO converter — ListComp (PLR §6.2.4) and
/// DictComp (PLR §6.2.6) implementation.
///
/// Extracted from python_converter.cpp to reduce the main file size.
/// All logic and class-member state remains unchanged — this file is
/// a pure source-split.

#include <util/arith_tools.h>
#include <util/bitvector_types.h>
#include <util/c_types.h>
#include <util/expr_util.h>
#include <util/json.h>
#include <util/namespace.h>
#include <util/replace_expr.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/symbol.h>

#include "python_converter.h"
#include "python_converter_helpers.h"
#include "python_types.h"
#include "python_value_type.h"

// §12c: lower `[elt for var in iter_list (if ...)*]` to a GOTO loop.
exprt python_convertert::emit_listcomp_loop(
  const jsont &elt,
  const std::string &var_name,
  const exprt &iter_list,
  const jsont &ifs,
  const source_locationt &loc,
  bool unroll)
{
  const struct_typet &ist = to_struct_type(iter_list.type());
  const array_typet &idata_t = to_array_type(ist.components()[1].type());
  typet elem_in_t = idata_t.element_type();
  typet len_t = signedbv_typet{64};

  // The loop variable: the comprehension's own (PLR 6.2.4: it does not
  // bind the name around the comprehension), the name redirected to it
  // while the element and the conditions are converted.
  static unsigned lv_ctr = 0;
  const std::string lv_name = var_name + "$lc_" + std::to_string(lv_ctr++);
  irep_idt var_id{qualify_name(lv_name)};
  {
    symbolt vs{var_id, elem_in_t, "python"};
    vs.base_name = lv_name;
    vs.is_lvalue = true;
    vs.is_state_var = true;
    vs.is_static_lifetime = current_function.empty();
    symbol_table.add(vs);
  }
  symbol_exprt var = symbol_table.lookup_ref(var_id).symbol_expr();
  const auto shadowed = comprehension_var_redirect.find(var_name);
  const std::optional<irep_idt> previous =
    shadowed == comprehension_var_redirect.end()
      ? std::optional<irep_idt>{}
      : std::optional<irep_idt>{shadowed->second};
  comprehension_var_redirect[var_name] = var_id;

  // Convert the element expression (and any filter conditions) with the
  // loop variable in scope, capturing their checks so they land INSIDE
  // the loop body (guarded by the iteration) rather than at the
  // comprehension site. The conditions are evaluated in order, each only
  // when the earlier ones hold, and the element only when all hold.
  std::vector<codet> saved;
  saved.swap(pending_checks);
  exprt elt_val = convert_expression(elt);
  std::vector<codet> elt_checks;
  elt_checks.swap(pending_checks);
  exprt cond = true_exprt{};
  std::vector<codet> cond_checks;
  if(ifs.is_array())
    for(const auto &c : as_array(ifs))
    {
      exprt cv = convert_expression(c);
      // (the truth test's own checks, an instance's __bool__ call and its
      // exceptions, belong to the condition)
      exprt truth = nil_exprt{};
      if(!cv.is_nil())
        truth = cv.type() == bool_typet{} ? cv : python_truthiness(cv);
      std::vector<codet> cc;
      cc.swap(pending_checks);
      if(!cc.empty())
      {
        code_blockt b;
        for(auto &s : cc)
          b.add(std::move(s));
        if(cond == true_exprt{})
          cond_checks.push_back(std::move(b));
        else
          cond_checks.push_back(code_ifthenelset{cond, std::move(b)});
      }
      if(truth.is_not_nil())
        cond = (cond == true_exprt{}) ? truth : exprt{and_exprt{cond, truth}};
    }
  saved.swap(pending_checks);
  if(previous.has_value())
    comprehension_var_redirect[var_name] = *previous;
  else
    comprehension_var_redirect.erase(var_name);
  if(elt_val.is_nil())
    return nil_exprt{};

  typet et_out = elt_val.type();
  struct_typet list_type = python_list_type(et_out);
  const array_typet &rdata_t = to_array_type(list_type.components()[1].type());

  // Result list + source-index + result-count temporaries.
  static unsigned lc_ctr = 0;
  auto mk = [&](const std::string &base, const typet &t) -> symbol_exprt
  {
    irep_idt id{qualify_name(base + std::to_string(lc_ctr))};
    if(symbol_table.lookup(id) == nullptr)
    {
      symbolt s{id, t, "python"};
      s.base_name = base + std::to_string(lc_ctr);
      s.is_lvalue = true;
      s.is_state_var = true;
      s.is_static_lifetime = current_function.empty();
      symbol_table.add(s);
    }
    return symbol_table.lookup_ref(id).symbol_expr();
  };
  symbol_exprt result = mk("__listcomp_", list_type);
  symbol_exprt si = mk("__listcomp_i_", len_t);
  symbol_exprt ni = mk("__listcomp_n_", len_t);

  member_exprt iter_len{iter_list, "length", len_t};
  member_exprt iter_data{iter_list, "data", idata_t};
  member_exprt res_len{result, "length", len_t};
  member_exprt res_data{result, "data", rdata_t};

  // Closed-form MAP encoding (--python-smt-containers): a
  // filter-free single-generator comprehension whose element
  // expression is PURE (its conversion emitted no checks: no
  // may-raise operations, no side-effecting calls) is a MAP --
  // result.length == iter.length and
  // result.data == (lambda j. elt[var := iter.data[j]]),
  // expressed with array_comprehension_exprt. This is EXACT at any
  // (symbolic) length: no loop, no unwinding, no capacity bound --
  // the loop lowering below would need iter.length unwindings and
  // silently truncates a symbolic-length iterable at the unwind
  // bound (an unwinding-assertion failure / false alarm). The
  // backends handle it as (lambda ...) (z3) or a universally
  // quantified array axiom (generic smt2, cvc5); the simplifier
  // folds constant-index reads by substitution, so concrete tests
  // keep folding at symex time.
  // Representative+lift (perf-study 5b, validated there against
  // this backend): a filter-free comprehension whose element VALUE
  // is a pure term but whose conversion emitted CHECKS (a may-raise
  // body like `a['appId']` -- the KeyError obligation) still gets
  // the exact closed form. The checks run ONCE at a fresh
  // NONDETERMINISTIC index j with the loop variable bound to
  // data[j]: an obligation proved at an arbitrary index holds for
  // every index (universal generalization), and is STRONGER than K
  // unrolled copies -- complete at every length. Guarded by len > 0
  // so an empty source has no obligations (PLR 6.2.4: the body
  // never evaluates). The raised-exception SET is over-approximated
  // when different elements would raise different exceptions (the
  // model explores each; the program raises the first) -- sound,
  // loud in the worst case. Without this, may-raise bodies fell to
  // the loop lowering, which under the flag is the fail-closed
  // bounded scan (and before that, a silent symex hang -- the
  // study's corpus wall).
  if(
    python_smt_containers_flag() && cond == true_exprt{} &&
    cond_checks.empty() && quantifier_safe_term(elt_val) && !elt_checks.empty())
  {
    static unsigned rep_ctr = 0;
    const std::string jn = "__rep_j_" + std::to_string(rep_ctr++);
    const irep_idt jid{qualify_name(jn)};
    if(symbol_table.lookup(jid) == nullptr)
    {
      symbolt js{jid, len_t, "python"};
      js.base_name = jn;
      js.is_lvalue = true;
      js.is_state_var = true;
      js.is_static_lifetime = current_function.empty();
      symbol_table.add(js);
    }
    const symbol_exprt j = symbol_table.lookup_ref(jid).symbol_expr();
    pending_checks.push_back(
      code_frontend_assignt{j, side_effect_expr_nondett{len_t, loc}});
    exprt nonempty =
      binary_relation_exprt{iter_len, ID_gt, from_integer(0, len_t)};
    pending_checks.push_back(code_assumet{implies_exprt{
      nonempty,
      and_exprt{
        binary_relation_exprt{from_integer(0, len_t), ID_le, j},
        binary_relation_exprt{j, ID_lt, iter_len}}}});
    exprt rep_slot = index_exprt{iter_data, j};
    exprt rep_bound = (rep_slot.type() != elem_in_t)
                        ? safe_typecast(rep_slot, elem_in_t)
                        : rep_slot;
    code_blockt rep_checks;
    rep_checks.add(code_frontend_assignt{var, std::move(rep_bound)});
    for(auto &c : elt_checks)
      rep_checks.add(std::move(c));
    pending_checks.push_back(
      code_ifthenelset{std::move(nonempty), std::move(rep_checks)});
    elt_checks.clear();
    // fall through to the closed-form map below (its gate now sees
    // empty elt_checks)
  }

  if(
    python_smt_containers_flag() && cond == true_exprt{} &&
    elt_checks.empty() && cond_checks.empty() && quantifier_safe_term(elt_val))
  {
    static unsigned cf_ctr = 0;
    const std::string jn = "__comp_j_" + std::to_string(cf_ctr++);
    const irep_idt jid{qualify_name(jn)};
    if(symbol_table.lookup(jid) == nullptr)
    {
      // The bound variable must be a REGISTERED symbol: symex renames
      // binder and body occurrences consistently through the L0/L1/L2
      // levels (the same route the C frontend's quantifier bound
      // variables take), and renaming requires table presence.
      symbolt js{jid, len_t, "python"};
      js.base_name = jn;
      js.is_lvalue = true;
      js.is_state_var = true;
      js.is_static_lifetime = current_function.empty();
      symbol_table.add(js);
    }
    const symbol_exprt j = symbol_table.lookup_ref(jid).symbol_expr();
    exprt slot = index_exprt{iter_data, j};
    exprt bound =
      (slot.type() != elem_in_t) ? safe_typecast(slot, elem_in_t) : slot;
    exprt body = elt_val;
    replace_expr(var, bound, body);
    if(body.type() != et_out)
      body = safe_typecast(body, et_out);
    lc_ctr++;
    pending_checks.push_back(code_frontend_assignt{
      result,
      struct_exprt{
        {iter_len, array_comprehension_exprt{j, std::move(body), rdata_t}},
        list_type}});
    return std::move(result);
  }
  lc_ctr++;

  pending_checks.push_back(code_frontend_assignt{result, safe_zero(list_type)});
  pending_checks.push_back(code_frontend_assignt{si, from_integer(0, len_t)});
  pending_checks.push_back(code_frontend_assignt{ni, from_integer(0, len_t)});

  // Loop body: var = iter.data[si]; <elt checks>; if(cond) { guard;
  // result.data[ni] = elt; ni += 1 } si += 1
  code_blockt body;
  {
    exprt slot = index_exprt{iter_data, si};
    exprt bound =
      (slot.type() != elem_in_t) ? safe_typecast(slot, elem_in_t) : slot;
    body.add(code_frontend_assignt{var, bound});
    for(auto &s : cond_checks)
      body.add(std::move(s));
    code_blockt store;
    for(auto &s : elt_checks)
      store.add(std::move(s));
    emit_capacity_guard(store, ni, PYTHON_MAX_LIST_LENGTH, loc, true);
    exprt sval =
      (elt_val.type() != et_out) ? safe_typecast(elt_val, et_out) : elt_val;
    store.add(code_frontend_assignt{index_exprt{res_data, ni}, sval});
    store.add(
      code_frontend_assignt{ni, plus_exprt{ni, from_integer(1, len_t)}});
    if(cond == true_exprt{})
      for(auto &s : store.statements())
        body.add(std::move(s));
    else
      body.add(code_ifthenelset{cond, std::move(store)});
    body.add(code_frontend_assignt{si, plus_exprt{si, from_integer(1, len_t)}});
  }
  if(unroll)
  {
    const auto cap = numeric_cast<mp_integer>(idata_t.size());
    if(cap.has_value() && *cap > 0 && !python_smt_containers_flag())
    {
      for(mp_integer k = 0; k < *cap; ++k)
        pending_checks.push_back(
          code_ifthenelset{binary_relation_exprt{si, ID_lt, iter_len}, body});
      pending_checks.push_back(code_frontend_assignt{res_len, ni});
      return std::move(result);
    }
  }
  exprt loop_cond = binary_relation_exprt{si, ID_lt, iter_len};
  // A list of the capacity model never has more elements than its data
  // array: bounded by that constant as well (implied), the loop unwinds at
  // most that often also when the length is symbolic.
  if(const auto cap = numeric_cast<mp_integer>(idata_t.size()))
    if(!python_smt_containers_flag() && *cap > 0)
      loop_cond = and_exprt{
        std::move(loop_cond),
        binary_relation_exprt{si, ID_lt, from_integer(*cap, len_t)}};
  if(python_smt_containers_flag())
  {
    // Ineligible comprehension (filtered / impure body) over a
    // SYMBOLIC-length iterable: the loop has no static trip count
    // and symex unwinds forever -- silently, with no property and
    // no formula (the perf-study's corpus wall: --program-only
    // hangs before SSA). Apply the flag's fail-closed convention:
    // a loud python-model-bound guard plus a hard loop bound, so
    // symex terminates and the truncation is REPORTED instead of
    // hanging. Closed-form-eligible comprehensions never reach
    // this loop; concrete lengths fold the guard away.
    emit_scan_bound_guard(iter_len, loc);
    loop_cond = and_exprt{
      std::move(loop_cond),
      binary_relation_exprt{
        si, ID_lt, from_integer(PYTHON_MAX_LIST_LENGTH, len_t)}};
  }
  pending_checks.push_back(code_whilet{std::move(loop_cond), std::move(body)});
  pending_checks.push_back(code_frontend_assignt{res_len, ni});
  return std::move(result);
}

// "A comprehension consists of a single expression followed by at least
// one for clause and zero or more for or if clauses."
/// SPIKE structure-of-arrays closed-form map (see soa_list_type):
/// a filter-free single-generator comprehension over an SoA list.
/// Returns nil when inapplicable or when the body escapes the
/// row-index binding (the caller falls through to its own path).
exprt python_convertert::try_soa_map(
  const jsont &elt,
  const std::string &var_name,
  const exprt &iter_val,
  const jsont &ifs,
  const source_locationt &loc)
{
  // SPIKE structure-of-arrays: a filter-free comprehension over
  // an SoA list binds the loop variable as a ROW INDEX
  // (soa_row_bindings); `a['f']` in the body converts to
  // `f_data[a]` -- a PURE term, so the exact closed-form map
  // applies with the standard substitution a := j. Filters and
  // bodies that use the row in any other way (escape) fall
  // through to the sound over-approximation below, loudly.
  // FILTERED SoA comprehension (the study's ex4 provenance
  // entailment): encode via a SKOLEM WITNESS ARRAY w --
  //   forall j in [0, out_len): 0 <= w[j] < src_len
  //                             AND filter(src[w[j]])
  //                             AND out[j] == body(src[w[j]])
  //   AND out_len <= src_len AND forall j1<j2: w[j1] < w[j2]
  // (strictly increasing witnesses = order preserved, no double
  // counting). FORALL-ONLY -- no exists under a forall, keeping
  // the q9 model-parse class and E-matching behavior intact. This
  // direction is EXACT for universal facts about the OUTPUT
  // (every out element IS the image of a PASSING source slot --
  // ex4's `no source passes P => no output is f(P-element)`), and
  // an UNDER-constrained out_len (completeness -- every passing
  // slot appears -- is NOT asserted: a fact counting or locating
  // specific outputs stays unprovable, sound, never wrong).
  if(
    !iter_val.is_nil() && is_soa_list_type(iter_val.type()) && ifs.is_array() &&
    as_array(ifs).size() == 1)
  {
    const typet len_t = signedbv_typet{64};
    const irep_idt var_id{qualify_name(var_name)};
    if(symbol_table.lookup(var_id) == nullptr)
    {
      symbolt vs{var_id, len_t, "python"};
      vs.base_name = var_name;
      vs.is_lvalue = true;
      vs.is_state_var = true;
      vs.is_static_lifetime = current_function.empty();
      symbol_table.add(vs);
    }
    else
      symbol_table.get_writeable_ref(var_id).type = len_t;
    symbol_exprt var = symbol_table.lookup_ref(var_id).symbol_expr();
    std::optional<exprt> saved_rv;
    auto srv_it = soa_row_bindings.find(var_id);
    if(srv_it != soa_row_bindings.end())
      saved_rv = srv_it->second;
    soa_row_bindings[var_id] = iter_val;
    const std::size_t pc_f0 = pending_checks.size();
    exprt body_val = convert_expression(elt);
    exprt filt_val = convert_expression(*as_array(ifs).begin());
    if(saved_rv.has_value())
      soa_row_bindings[var_id] = *saved_rv;
    else
      soa_row_bindings.erase(var_id);
    auto occurs_bare = [&](const exprt &e) -> bool
    {
      std::function<bool(const exprt &)> walk = [&](const exprt &n) -> bool
      {
        if(n == var)
          return true;
        if(n.id() == ID_index)
        {
          const auto &ix = to_index_expr(n);
          if(
            ix.index() == var && ix.array().id() == ID_member &&
            to_member_expr(ix.array()).compound() == iter_val)
            return walk(ix.array());
        }
        for(const auto &op : n.operands())
          if(walk(op))
            return true;
        return false;
      };
      return walk(e);
    };
    if(filt_val.is_not_nil() && filt_val.type().id() != ID_bool)
      filt_val = python_truthiness(filt_val);
    const bool fclean = pending_checks.size() == pc_f0 && !body_val.is_nil() &&
                        !filt_val.is_nil() && quantifier_safe_term(body_val) &&
                        quantifier_safe_term(filt_val) &&
                        !has_subexpr(body_val, ID_side_effect) &&
                        !has_subexpr(filt_val, ID_side_effect) &&
                        !occurs_bare(body_val) && !occurs_bare(filt_val);
    if(fclean)
    {
      member_exprt src_len{iter_val, "length", len_t};
      static unsigned soa_f_ctr = 0;
      const unsigned fid = soa_f_ctr++;
      // Witness array symbol (infinite i64 array).
      symbol_exprt w =
        mint_witness_array("__soa_filt_w_" + std::to_string(fid));
      typet et_out = body_val.type();
      struct_typet out_lt = python_list_type(et_out);
      const array_typet &out_dt = to_array_type(out_lt.components()[1].type());
      const std::string rn = "__soa_filt_" + std::to_string(fid);
      const irep_idt rid{qualify_name(rn)};
      if(symbol_table.lookup(rid) == nullptr)
      {
        symbolt rs{rid, out_lt, "python"};
        rs.base_name = rn;
        rs.is_lvalue = true;
        rs.is_state_var = true;
        rs.is_static_lifetime = current_function.empty();
        symbol_table.add(rs);
      }
      symbol_exprt res = symbol_table.lookup_ref(rid).symbol_expr();
      // Nondet-init then constrain (member-wise per the stub rule).
      pending_checks.push_back(
        code_frontend_assignt{res, side_effect_expr_nondett{out_lt, loc}});
      member_exprt out_len{res, "length", len_t};
      member_exprt out_data{res, "data", out_dt};
      pending_checks.push_back(code_assumet{and_exprt{
        binary_relation_exprt{out_len, ID_ge, from_integer(0, len_t)},
        binary_relation_exprt{out_len, ID_le, src_len}}});
      // The quantified j.
      const std::string qn = "__soa_filt_j_" + std::to_string(fid);
      const irep_idt qid{qualify_name(qn)};
      if(symbol_table.lookup(qid) == nullptr)
      {
        symbolt qs{qid, len_t, "python"};
        qs.base_name = qn;
        qs.is_lvalue = true;
        qs.is_state_var = true;
        qs.is_static_lifetime = current_function.empty();
        symbol_table.add(qs);
      }
      const symbol_exprt j = symbol_table.lookup_ref(qid).symbol_expr();
      exprt wj = index_exprt{w, j};
      exprt body_at_w = body_val;
      replace_expr(var, wj, body_at_w);
      exprt filt_at_w = filt_val;
      replace_expr(var, wj, filt_at_w);
      if(body_at_w.type() != out_dt.element_type())
        body_at_w = coerce_element(body_at_w, out_dt.element_type());
      exprt payload = and_exprt{
        binary_relation_exprt{from_integer(0, len_t), ID_le, wj},
        binary_relation_exprt{wj, ID_lt, src_len},
        std::move(filt_at_w),
        equal_exprt{index_exprt{out_data, j}, std::move(body_at_w)}};
      pending_checks.push_back(
        code_assumet{forall_in_range(j, out_len, std::move(payload))});
      // Strictly increasing witnesses (order + injectivity).
      assume_strictly_increasing(w, j, out_len);
      return std::move(res);
    }
    pending_checks.erase(pending_checks.begin() + pc_f0, pending_checks.end());
    // fall through to the generic path (loud fallback).
  }
  if(
    !iter_val.is_nil() && is_soa_list_type(iter_val.type()) &&
    (!ifs.is_array() || as_array(ifs).empty()))
  {
    const typet len_t = signedbv_typet{64};
    const irep_idt var_id{qualify_name(var_name)};
    if(symbol_table.lookup(var_id) == nullptr)
    {
      symbolt vs{var_id, len_t, "python"};
      vs.base_name = var_name;
      vs.is_lvalue = true;
      vs.is_state_var = true;
      vs.is_static_lifetime = current_function.empty();
      symbol_table.add(vs);
    }
    else
      symbol_table.get_writeable_ref(var_id).type = len_t;
    symbol_exprt var = symbol_table.lookup_ref(var_id).symbol_expr();
    // A PERSISTENT row view (r = xs[i]) may share the variable
    // name; save and restore it around the comprehension binding.
    std::optional<exprt> saved_rv;
    auto srv_it = soa_row_bindings.find(var_id);
    if(srv_it != soa_row_bindings.end())
      saved_rv = srv_it->second;
    soa_row_bindings[var_id] = iter_val;
    const std::size_t pc_before2 = pending_checks.size();
    exprt elt_val = convert_expression(elt);
    if(saved_rv.has_value())
      soa_row_bindings[var_id] = *saved_rv;
    else
      soa_row_bindings.erase(var_id);
    // ESCAPE GATE: the row variable is an INDEX pun -- sound
    // ONLY while every occurrence is as the index of a select
    // into THIS SoA list's field arrays (the subscript hook's
    // output shape). A surviving BARE occurrence (identity body
    // `[a for a in xs]`, comparison, call argument) would leak
    // the index as the element VALUE -- a demonstrated FALSE
    // PROOF (rows[0] == 0 verified). Occurs-check: strip the
    // legal f_data[var] selects, then reject if var still
    // occurs.
    auto row_escapes = [&](const exprt &e) -> bool
    {
      std::function<bool(const exprt &)> walk = [&](const exprt &n) -> bool
      {
        if(n == var)
          return true; // bare occurrence
        if(n.id() == ID_index)
        {
          const auto &ix = to_index_expr(n);
          // A select of a member of the bound SoA value with
          // the row var as index is the LEGAL shape; don't
          // descend into its index operand.
          if(
            ix.index() == var && ix.array().id() == ID_member &&
            to_member_expr(ix.array()).compound() == iter_val)
            return walk(ix.array());
        }
        for(const auto &op : n.operands())
          if(walk(op))
            return true;
        return false;
      };
      return walk(e);
    };
    // PEP 589 optional fields: the subscript hook emits a
    // presence-guarded KeyError (a code_ifthenelset raise) into
    // pending_checks, which used to make the body IMPURE (loud
    // fallback). RELOCATE such checks to a REPRESENTATIVE index
    // instead (the study-§5b lift): the comprehension evaluates the
    // body at EVERY row, so an exception fires iff it fires at SOME
    // in-range row -- checking once at a nondet in-range index is
    // exact. Only the recognized raise shape relocates (guard =
    // and(cond-over-var, !exception_active), body = flag/type
    // assigns); anything else keeps the loud fallback.
    auto occurs = [&](const exprt &e) -> bool
    {
      std::function<bool(const exprt &)> w = [&](const exprt &n) -> bool
      {
        if(n == var)
          return true;
        for(const auto &op : n.operands())
          if(w(op))
            return true;
        return false;
      };
      return w(e);
    };
    std::vector<codet> relocated;
    bool reloc_ok = true;
    for(std::size_t pi = pc_before2; pi < pending_checks.size(); ++pi)
    {
      const codet &pc = pending_checks[pi];
      if(pc.get_statement() == ID_ifthenelse)
      {
        const auto &ite = to_code_ifthenelse(pc);
        bool guard_uses_var = occurs(ite.cond());
        bool body_uses_var =
          ite.then_case().is_not_nil() && occurs(ite.then_case());
        if(guard_uses_var && !body_uses_var && !ite.else_case().is_not_nil())
        {
          relocated.push_back(pc);
          continue;
        }
      }
      reloc_ok = false;
      break;
    }
    const bool checks_relocatable =
      reloc_ok || pending_checks.size() == pc_before2;
    const bool clean = checks_relocatable && !elt_val.is_nil() &&
                       quantifier_safe_term(elt_val) &&
                       !has_subexpr(elt_val, ID_side_effect) &&
                       !row_escapes(elt_val);
    if(clean && !relocated.empty())
    {
      // Drop the per-statement copies; re-emit each at a fresh
      // nondet representative r with 0 <= r < len assumed.
      pending_checks.erase(
        pending_checks.begin() + pc_before2, pending_checks.end());
      static unsigned soa_rep_ctr = 0;
      const std::string rpn = "__soa_rep_" + std::to_string(soa_rep_ctr++);
      const irep_idt rpid{qualify_name(rpn)};
      if(symbol_table.lookup(rpid) == nullptr)
      {
        symbolt rs{rpid, len_t, "python"};
        rs.base_name = rpn;
        rs.is_lvalue = true;
        rs.is_state_var = true;
        rs.is_static_lifetime = current_function.empty();
        symbol_table.add(rs);
      }
      const symbol_exprt rep = symbol_table.lookup_ref(rpid).symbol_expr();
      member_exprt rep_len{iter_val, "length", len_t};
      pending_checks.push_back(
        code_frontend_assignt{rep, side_effect_expr_nondett{len_t, loc}});
      // Only for a non-empty iterable: assuming 0 <= r < len of an empty
      // one is false and cut every path after the comprehension (the
      // rest of the program was proven vacuously).
      code_assumet rng{implies_exprt{
        binary_relation_exprt{from_integer(0, len_t), ID_lt, rep_len},
        and_exprt{
          binary_relation_exprt{from_integer(0, len_t), ID_le, rep},
          binary_relation_exprt{rep, ID_lt, rep_len}}}};
      rng.add_source_location() = loc;
      pending_checks.push_back(std::move(rng));
      for(codet rc : relocated)
      {
        exprt rc_e = rc;
        replace_expr(var, rep, rc_e);
        // A zero-length iterable has no rows: the representative
        // range assume is vacuous there, but the nondet rep is
        // unconstrained -- guard the relocated raise by len > 0.
        auto &rite = to_code_ifthenelse(to_code(rc_e));
        rite.cond() = and_exprt{
          binary_relation_exprt{from_integer(0, len_t), ID_lt, rep_len},
          rite.cond()};
        pending_checks.push_back(to_code(rc_e));
      }
    }
    if(clean)
    {
      typet et_out = elt_val.type();
      struct_typet out_lt = python_list_type(et_out);
      const array_typet &out_dt = to_array_type(out_lt.components()[1].type());
      member_exprt src_len{iter_val, "length", len_t};
      static unsigned soa_cf_ctr = 0;
      const std::string jn2 = "__soa_map_j_" + std::to_string(soa_cf_ctr);
      const irep_idt jid2{qualify_name(jn2)};
      if(symbol_table.lookup(jid2) == nullptr)
      {
        symbolt js{jid2, len_t, "python"};
        js.base_name = jn2;
        js.is_lvalue = true;
        js.is_state_var = true;
        js.is_static_lifetime = current_function.empty();
        symbol_table.add(js);
      }
      const symbol_exprt j2 = symbol_table.lookup_ref(jid2).symbol_expr();
      exprt body = elt_val;
      replace_expr(var, j2, body);
      if(body.type() != out_dt.element_type())
        body = coerce_element(body, out_dt.element_type());
      const std::string rn2 = "__soa_map_" + std::to_string(soa_cf_ctr++);
      const irep_idt rid2{qualify_name(rn2)};
      if(symbol_table.lookup(rid2) == nullptr)
      {
        symbolt rs{rid2, out_lt, "python"};
        rs.base_name = rn2;
        rs.is_lvalue = true;
        rs.is_state_var = true;
        rs.is_static_lifetime = current_function.empty();
        symbol_table.add(rs);
      }
      symbol_exprt res2 = symbol_table.lookup_ref(rid2).symbol_expr();
      pending_checks.push_back(code_frontend_assignt{
        res2,
        struct_exprt{
          {src_len, array_comprehension_exprt{j2, std::move(body), out_dt}},
          out_lt}});
      return std::move(res2);
    }
    pending_checks.erase(
      pending_checks.begin() + pc_before2, pending_checks.end());
    log_overapprox(
      "SoA comprehension body escapes the row-index binding: "
      "using nondet list");
  }
  return nil_exprt{};
}

exprt python_convertert::convert_list_comp(const jsont &expr)
{
  const jsont &elt = json_member(expr, "elt");
  const jsont &generators = json_member(expr, "generators");

  if(!generators.is_array() || as_array(generators).empty())
    return nil_exprt{};

  // Shapes the lowerings below do not model: the comprehension as the loop
  // it is (comprehension_as_loop).
  if(comprehension_needs_loop(expr))
  {
    exprt r = comprehension_as_loop(expr);
    if(r.is_not_nil())
      return r;
  }

  // Two-generator nested comprehension over a recursive-SoA source
  // (study ex2): witness-pair encoding. Tried FIRST (the nested-
  // comp over-approximation below would otherwise catch it).
  if(as_array(generators).size() == 2)
  {
    auto git = as_array(generators).begin();
    const jsont &g1 = *git;
    ++git;
    const jsont &g2 = *git;
    exprt r = try_soa_nested_map(elt, g1, g2, get_location(expr));
    if(!r.is_nil())
      return r;
  }

  // Nested comprehension: an element expression that itself contains a
  // comprehension (e.g. `[len([j for j in range(i)]) for i in range(n)]`) is
  // not correctly re-evaluated per OUTER iteration by the unroll path -- the
  // inner comp's outer-var-dependent iterable produced definite-WRONG element
  // values (a false proof found by the mutation-oracle). Over-approximate
  // soundly with a nondet list until nested comps are precisely modelled.
  {
    std::function<bool(const jsont &)> has_comp = [&](const jsont &n) -> bool
    {
      if(
        is_node_type(n, "ListComp") || is_node_type(n, "SetComp") ||
        is_node_type(n, "DictComp") || is_node_type(n, "GeneratorExp"))
        return true;
      if(n.is_array())
      {
        for(const auto &e : as_array(n))
          if(has_comp(e))
            return true;
      }
      else if(n.is_object())
      {
        for(const auto &kv : to_json_object(n))
          if(has_comp(kv.second))
            return true;
      }
      return false;
    };
    if(has_comp(elt))
      return side_effect_expr_nondett{
        python_list_type(python_value_type()), get_location(expr)};
  }

  // §12c: single generator over a runtime list whose length is
  // symbolic (a `list` parameter, or a call/expression yielding a
  // non-constant-length list). The unroll path below only supports
  // compile-time-enumerable iterables and otherwise drops the
  // assignment; lower these to a real loop populating a temporary.
  // Excludes literal-list / range() / a Name tracked as a literal
  // list, which the unroll path handles without needing --unwind.
  if(as_array(generators).size() == 1)
  {
    const jsont &gen = *as_array(generators).begin();
    const jsont &gen_iter = json_member(gen, "iter");
    const jsont &target = json_member(gen, "target");
    bool is_range_call =
      is_node_type(gen_iter, "Call") &&
      is_node_type(json_member(gen_iter, "func"), "Name") &&
      json_string(json_member(json_member(gen_iter, "func"), "id")) == "range";
    bool is_tracked_name =
      is_node_type(gen_iter, "Name") &&
      list_literals.count(
        irep_idt{qualify_name(json_string(json_member(gen_iter, "id")))}) > 0;
    // Closed-form PRODUCERS (comprehension-closedform plan, P3
    // residual; --python-smt-containers): a filter-free
    // tuple-unpacking comprehension over enumerate()/zip() is a
    // MULTI-SOURCE MAP -- no tuple is ever materialized, each
    // unpacked name is substituted with its index-wise source
    // expression:
    //   [body for i, v in enumerate(xs, start)]
    //     -> {len(xs), array_comprehension j. body[i := j+start,
    //                                             v := xs.data[j]]}
    //   [body for x, y in zip(a, b)]
    //     -> {min(la, lb), array_comprehension j. body[x := a.data[j],
    //                                                  y := b.data[j]]}
    // (zip stops at the shortest input per PLR 5.8 -- the min length
    // is exact, and enumerate's start offset rides along.) The same
    // purity gate as the other closed forms; ineligible shapes keep
    // the existing lowering.
    const jsont &gen_ifs_cf = json_member(gen, "ifs");
    const bool no_filters_cf =
      !gen_ifs_cf.is_array() || as_array(gen_ifs_cf).empty();
    if(
      python_smt_containers_flag() && no_filters_cf &&
      is_node_type(target, "Tuple") && is_node_type(gen_iter, "Call") &&
      is_node_type(json_member(gen_iter, "func"), "Name"))
    {
      const std::string fn =
        json_string(json_member(json_member(gen_iter, "func"), "id"));
      const jsont &telts = json_member(target, "elts");
      std::vector<std::string> names;
      if(telts.is_array())
        for(const auto &t : as_array(telts))
        {
          if(!is_node_type(t, "Name"))
          {
            names.clear();
            break;
          }
          names.push_back(json_string(json_member(t, "id")));
        }
      const jsont &cargs = json_member(gen_iter, "args");
      const std::size_t n_args = cargs.is_array() ? as_array(cargs).size() : 0;
      const bool is_enum =
        fn == "enumerate" && names.size() == 2 && (n_args == 1 || n_args == 2);
      const bool is_zip =
        fn == "zip" && names.size() == n_args && (n_args == 2 || n_args == 3);
      if(is_enum || is_zip)
      {
        // Convert the sources; every source must yield an iteration
        // view (a list, possibly boxed).
        std::vector<codet> saved_cf;
        saved_cf.swap(pending_checks);
        std::vector<iteration_viewt> views;
        exprt start_ofs = from_integer(0, signedbv_typet{64});
        bool ok = true;
        auto it_arg = as_array(cargs).begin();
        const std::size_t n_sources = is_enum ? 1 : n_args;
        for(std::size_t k = 0; k < n_sources && ok; ++k, ++it_arg)
        {
          exprt src = convert_expression(*it_arg);
          auto v = make_iteration_view(src);
          if(v.has_value())
            views.push_back(std::move(*v));
          else
            ok = false;
        }
        if(is_enum && ok && n_args == 2)
        {
          exprt se = convert_expression(*it_arg);
          if(se.type() != signedbv_typet{64})
            se = safe_typecast(se, signedbv_typet{64});
          start_ofs = std::move(se);
        }
        // The source conversions themselves must be pure, too.
        ok = ok && pending_checks.empty();
        if(ok)
        {
          // Bind the unpacked names: enumerate -> (int64, elem);
          // zip -> one name per source element type.
          std::vector<symbol_exprt> name_syms;
          for(std::size_t k = 0; k < names.size(); ++k)
          {
            const typet nt = (is_enum && k == 0)
                               ? typet{signedbv_typet{64}}
                               : views[is_enum ? 0 : k].element_type;
            irep_idt nid{qualify_name(names[k])};
            if(symbol_table.lookup(nid) == nullptr)
            {
              symbolt ns_{nid, nt, "python"};
              ns_.base_name = names[k];
              ns_.is_lvalue = true;
              ns_.is_state_var = true;
              ns_.is_static_lifetime = current_function.empty();
              symbol_table.add(ns_);
            }
            else
              symbol_table.get_writeable_ref(nid).type = nt;
            name_syms.push_back(symbol_table.lookup_ref(nid).symbol_expr());
          }
          exprt elt_val_cf = convert_expression(elt);
          if(
            pending_checks.empty() && !elt_val_cf.is_nil() &&
            quantifier_safe_term(elt_val_cf))
          {
            symbol_exprt j = fresh_bound_index("__prod_j_");
            if(is_enum)
            {
              exprt iv = plus_exprt{j, start_ofs};
              replace_expr(name_syms[0], iv, elt_val_cf);
              replace_expr(name_syms[1], views[0].elem(j), elt_val_cf);
            }
            else
            {
              for(std::size_t k = 0; k < names.size(); ++k)
                replace_expr(name_syms[k], views[k].elem(j), elt_val_cf);
            }
            exprt length = views[0].length;
            for(std::size_t k = 1; k < views.size(); ++k)
              length = if_exprt{
                binary_relation_exprt{views[k].length, ID_lt, length},
                views[k].length,
                length};
            const typet et_out_cf = elt_val_cf.type();
            struct_typet lt_cf = python_list_type(et_out_cf);
            const array_typet &rd_cf =
              to_array_type(lt_cf.components()[1].type());
            saved_cf.swap(pending_checks);
            static unsigned prod_ctr = 0;
            irep_idt rid{
              qualify_name("__prodcomp_" + std::to_string(prod_ctr++))};
            if(symbol_table.lookup(rid) == nullptr)
            {
              symbolt rs{rid, lt_cf, "python"};
              rs.base_name = id2string(rid);
              rs.is_lvalue = true;
              rs.is_state_var = true;
              rs.is_static_lifetime = current_function.empty();
              symbol_table.add(rs);
            }
            symbol_exprt result_cf = symbol_table.lookup_ref(rid).symbol_expr();
            pending_checks.push_back(code_frontend_assignt{
              result_cf,
              struct_exprt{
                {std::move(length),
                 array_comprehension_exprt{j, std::move(elt_val_cf), rd_cf}},
                lt_cf}});
            return std::move(result_cf);
          }
        }
        // ineligible: discard trial conversions, restore, fall through
        pending_checks.clear();
        saved_cf.swap(pending_checks);
      }
      else
        (void)0;
    }

    if(
      is_node_type(target, "Name") && !is_node_type(gen_iter, "List") &&
      !is_range_call && !is_tracked_name)
    {
      // Convert the iterable once, capturing its checks so a
      // fall-through (non-list / constant-length) doesn't leave them
      // emitted twice; the unroll path re-converts as needed.
      std::vector<codet> saved;
      saved.swap(pending_checks);
      exprt iter_val = convert_expression(gen_iter);
      std::vector<codet> iter_checks;
      iter_checks.swap(pending_checks);
      saved.swap(pending_checks);
      if(iter_val.type().id() == ID_pointer)
        iter_val = dereference_exprt{iter_val};
      // PLR 6.2.7 / stdtypes dict: a dict iterable yields keys in
      // insertion order
      // -- lower to the keys-list view so every downstream path
      // (closed forms, filters, unrolling) applies unchanged.
      {
        exprt dkv = dict_keys_view(iter_val, get_location(gen_iter));
        if(dkv.is_not_nil())
          iter_val = std::move(dkv);
      }

      // PLR §3.3.1: a comprehension over a class instance whose MRO defines
      // neither __iter__ nor __getitem__ is not iterable -> TypeError (mirrors
      // the for-loop check). Gated identically so a __getitem__-only sequence
      // class is not flagged.
      {
        // PLR §3.3.1: a provably non-iterable SCALAR (int/float/bool/complex/
        // None) as the comprehension source raises TypeError (`[x for x in 5]`).
        // Shared predicate with the for-loop / unpack sites; PROVABLE scalars
        // only (Any / str / containers never fire).
        if(provably_non_iterable_scalar(iter_val))
          emit_conditional_exception(true_exprt{}, "TypeError");
        std::string itag;
        if(iter_val.type().id() == ID_struct)
          itag = id2string(to_struct_type(iter_val.type()).get_tag());
        else if(iter_val.type().id() == ID_struct_tag)
          itag =
            id2string(to_struct_tag_type(iter_val.type()).get_identifier());
        if(
          itag.substr(0, 13) == "python_class_" &&
          !class_mro_defines(itag.substr(13), "__iter__") &&
          !class_mro_defines(itag.substr(13), "__getitem__"))
        {
          emit_conditional_exception(true_exprt{}, "TypeError");
        }
      }
      // Shared pv-iterable lowering (iterability obligation + identity-
      // refined __iter__ dispatch) -- the same whole-group as the for-loop:
      // a comprehension over an Any-held CLASS instance previously iterated
      // the garbage list slot (wholly-nondet elements, false alarms) with NO
      // iterability obligation (false proof for an Any-held int). Runs
      // AFTER the provably-non-iterable-scalar check above: lowering
      // replaces iter_val with the list view, which would MASK the
      // constant-None detection (a regression the noniterable-comprehension
      // test caught).
      // SPIKE structure-of-arrays provenance: an iterable Name bound
      // to a List[TD-SoA] dict FIELD (apps = resp['apps']) holds a
      // pv BOX whose target is an SoA heap object (see the TypedDict
      // stub synthesis) -- deref through the box at the SoA type so
      // the row-index machinery applies. Falls through to the
      // generic pv lowering when no provenance exists.
      if(python_smt_containers_flag() && is_python_value_type(iter_val.type()))
      {
        std::string soa_td;
        const jsont &it_n = json_member(gen, "iter");
        if(is_node_type(it_n, "Name"))
        {
          auto se = var_soa_elem.find(
            irep_idt{qualify_name(json_string(json_member(it_n, "id")))});
          if(se != var_soa_elem.end())
            soa_td = se->second;
        }
        else if(is_node_type(it_n, "Subscript"))
        {
          // Inline `for a in resp['field']` (no intermediate
          // binding): the same provenance chain, resolved directly.
          const jsont &sv = json_member(it_n, "value");
          const jsont &sl = json_member(it_n, "slice");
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
          // MEMOIZED materialisation of the dereferenced SoA value
          // (shared with len() and any other read of this field):
          // independent derefs through the infinite values array
          // yield unrelated failure objects, and independent lookup
          // witnesses are not provably equal within solver
          // quantifier budgets.
          exprt memo = nil_exprt{};
          if(is_node_type(it_n, "Subscript"))
            memo = td_field_read_memo(it_n, soat);
          else if(is_node_type(it_n, "Name"))
            memo = soa_value_of_name(
              irep_idt{qualify_name(json_string(json_member(it_n, "id")))},
              soat);
          if(memo.is_not_nil())
            iter_val = memo;
          else
            iter_val = dereference_exprt{typecast_exprt{
              python_value_class_ptr(iter_val), pointer_typet{soat, 64}}};
        }
      }
      if(is_python_value_type(iter_val.type()))
      {
        code_blockt pv_header;
        iter_val = lower_pv_iterable(iter_val, pv_header, get_location(expr));
        for(auto &st : pv_header.statements())
          iter_checks.push_back(std::move(st));
      }
      bool const_len = iter_val.id() == ID_struct &&
                       !iter_val.operands().empty() &&
                       iter_val.operands()[0].is_constant();
      if(!iter_val.is_nil() && is_soa_list_type(iter_val.type()))
      {
        for(auto &c : iter_checks)
          pending_checks.push_back(std::move(c));
        exprt r = try_soa_map(
          elt,
          json_string(json_member(target, "id")),
          iter_val,
          json_member(gen, "ifs"),
          get_location(expr));
        if(!r.is_nil())
          return r;
      }
      if(
        !iter_val.is_nil() && is_python_list_type(iter_val.type()) &&
        !const_len)
      {
        for(auto &c : iter_checks)
          pending_checks.push_back(std::move(c));
        exprt r = emit_listcomp_loop(
          elt,
          json_string(json_member(target, "id")),
          iter_val,
          json_member(gen, "ifs"),
          get_location(expr));
        if(!r.is_nil())
          return r;
      }
    }
  }

  // Collect all generators (support nested for)
  struct gen_info
  {
    std::string var_name;
    std::vector<const jsont *> values;
    std::vector<exprt> const_values;
  };
  std::vector<gen_info> gens;

  for(const auto &gen : as_array(generators))
  {
    const jsont &gen_iter = json_member(gen, "iter");
    gen_info gi;
    gi.var_name = json_string(json_member(json_member(gen, "target"), "id"));
    // Literal-list form: [f(x) for x in [1, 2, 3]]
    if(is_node_type(gen_iter, "List"))
    {
      const jsont &elts = json_member(gen_iter, "elts");
      if(elts.is_array())
      {
        for(const auto &e : as_array(elts))
          gi.values.push_back(&e);
      }
    }
    // Name form: xs = [1, 2, 3]; [f(x) for x in xs]
    // Resolve via list_literals if the name points to a
    // tracked literal list.
    else if(is_node_type(gen_iter, "Name"))
    {
      std::string iter_name = json_string(json_member(gen_iter, "id"));
      auto it = list_literals.find(irep_idt{qualify_name(iter_name)});
      if(it != list_literals.end())
      {
        // The list_literal is a struct_exprt with [length,
        // data]. data is an array_exprt whose operands are
        // the values. But we need JSON pointers for the same
        // values — we can't plug non-JSON exprt values into
        // the gens structure.
        // Build synthetic JSON Constant nodes? Too complex.
        // Instead, just take the values directly into
        // a secondary 'const_values' stream.
        const exprt &list_struct = it->second;
        if(list_struct.operands().size() >= 2)
        {
          const exprt &length_expr = list_struct.operands()[0];
          if(length_expr.is_constant())
          {
            mp_integer len;
            if(!to_integer(to_constant_expr(length_expr), len))
            {
              const exprt &data_arr = list_struct.operands()[1];
              for(mp_integer i = 0; i < len; ++i)
              {
                auto el = list_literal_element(data_arr, i.to_ulong());
                if(el.has_value())
                  gi.const_values.push_back(std::move(*el));
              }
            }
          }
        }
      }
      if(gi.values.empty() && gi.const_values.empty())
      {
        body_diagnostic(
          false,
          "List comprehension iterable '" + iter_name +
            "' is not a known literal list");
        return nil_exprt{};
      }
    }
    // Range form: [f(x) for x in range(N)] or range(a, b[, c])
    else if(
      is_node_type(gen_iter, "Call") &&
      is_node_type(json_member(gen_iter, "func"), "Name") &&
      json_string(json_member(json_member(gen_iter, "func"), "id")) == "range")
    {
      const jsont &args_n = json_member(gen_iter, "args");
      if(!args_n.is_array() || as_array(args_n).empty())
      {
        log.warning() << "range() in comprehension requires arguments"
                      << messaget::eom;
        return nil_exprt{};
      }
      std::vector<mp_integer> ints;
      bool ok = true;
      // The converted bounds (each converted once).
      std::vector<exprt> bound_exprs;
      for(const auto &a : as_array(args_n))
      {
        exprt av = convert_expression(a);
        bound_exprs.push_back(av);
        // Try constant. Accept integer_typet (--python-unbounded-ints)
        // as well as signedbv, else range() args are unrecognised
        // under that flag and the comprehension is silently dropped.
        if(
          av.is_constant() &&
          (av.type().id() == ID_signedbv || av.type().id() == ID_integer))
        {
          mp_integer v;
          if(!to_integer(to_constant_expr(av), v))
          {
            ints.push_back(v);
            continue;
          }
        }
        // Fall back to try_eval_double for tracked-symbol cases
        auto evd = try_eval_double(av);
        if(evd.has_value())
        {
          ints.push_back(mp_integer{static_cast<long long>(evd.value())});
          continue;
        }
        // Not a constant (the other bounds are still converted, once).
        ok = false;
      }
      if(!ok || ints.size() < 1 || ints.size() > 3)
      {
        // PLR §6.3.3: `[f(x) for x in range(n)]` with a NON-constant int bound
        // cannot be unrolled, but its result LENGTH is the bound (clamped to
        // [0, capacity]: range(<0) is empty, range(>=cap) is modelled up to the
        // array capacity). Return a symbolic-length list with nondet data --
        // NOT nil, which would DROP the enclosing assignment and unsoundly
        // retain the target's stale value (e.g. `xs = sorted([5]); xs =
        // [i for i in range(len(xs))][1:5]` kept the old [5], hiding the
        // min()-of-empty ValueError). Element values are unknown (nondet); only
        // the length is tracked, which is what len()/slice/min-empty need.
        bool bound_is_int = !bound_exprs.empty() && bound_exprs.size() <= 3 &&
                            bound_exprs.size() == as_array(args_n).size();
        for(const auto &b : bound_exprs)
          bound_is_int =
            bound_is_int &&
            (b.type().id() == ID_signedbv || b.type().id() == ID_integer ||
             b.type().id() == ID_unsignedbv || b.type().id() == ID_bool);
        // Only safe with exactly ONE generator. A filter (`if ...`) means fewer
        // elements survive, so the length is not exactly the bound -- handled
        // below by a NONDET length bounded by the range size (still lets
        // min()-of-empty fire). Multiple generators multiply lengths -> fall
        // through to conservative nil.
        const jsont &cur_ifs = json_member(gen, "ifs");
        const bool no_ifs = !cur_ifs.is_array() || as_array(cur_ifs).empty();
        const bool single_gen = as_array(generators).size() == 1;
        if(bound_is_int && single_gen)
        {
          const source_locationt loc = get_location(expr);
          // The number of elements of the range (library "Built-in
          // Types", ranges), exact; a range longer than the capacity is
          // reported (python-model-bound) and the path cut, not truncated.
          const typet &it = python_int_type();
          const exprt r_start = bound_exprs.size() == 1
                                  ? exprt{from_integer(0, it)}
                                  : safe_typecast(bound_exprs[0], it);
          const exprt r_stop = safe_typecast(
            bound_exprs.size() == 1 ? bound_exprs[0] : bound_exprs[1], it);
          const exprt r_step = bound_exprs.size() == 3
                                 ? safe_typecast(bound_exprs[2], it)
                                 : exprt{from_integer(1, it)};
          if(bound_exprs.size() == 3)
            emit_conditional_exception(
              equal_exprt{r_step, from_integer(0, it)}, "ValueError");
          // An element that depends on the loop variable: the elements are
          // computed, over the range as a list (reported and cut beyond the
          // capacity), unrolled (no loop is added to the function). An
          // element that does not is handled below (uniform_elt).
          const jsont &tgt = json_member(gen, "target");
          auto mentions_target = [&](const jsont &e)
          {
            const std::string v = json_string(json_member(tgt, "id"));
            std::function<bool(const jsont &)> m = [&](const jsont &n)
            {
              if(n.is_array())
              {
                for(const auto &c : as_array(n))
                  if(m(c))
                    return true;
                return false;
              }
              if(!n.is_object())
                return false;
              if(
                is_node_type(n, "Name") &&
                json_string(json_member(n, "id")) == v)
                return true;
              for(const auto &kv : to_json_object(n))
                if(kv.first != "_type" && m(kv.second))
                  return true;
              return false;
            };
            return m(e);
          };
          if(is_node_type(tgt, "Name") && mentions_target(elt))
          {
            const std::size_t pcr = pending_checks.size();
            const symbol_exprt rl =
              materialise_range(r_start, r_stop, r_step, loc);
            exprt r = emit_listcomp_loop(
              elt,
              json_string(json_member(tgt, "id")),
              rl,
              json_member(gen, "ifs"),
              loc,
              /*unroll=*/true);
            if(r.is_not_nil())
              return r;
            pending_checks.erase(
              pending_checks.begin() + pcr, pending_checks.end());
          }
          const exprt n = range_length(r_start, r_stop, r_step);
          emit_count_capacity_guard(
            pending_checks, n, static_cast<long>(PYTHON_MAX_LIST_LENGTH), loc);
          // A filter-free element expression that does not mention the
          // comprehension variable (`[[] for _ in range(n)]`,
          // `[0 for _ in range(n)]`) denotes the SAME value in every
          // slot: PLR 6.2.4 evaluates it once per iteration, and a fresh
          // empty/constant value is equal each time. Fill the data with
          // it instead of nondet, with the element's real type (the int
          // default made `[[] ...]` a list of nondet ints).
          exprt uniform_elt = nil_exprt{};
          if(no_ifs)
          {
            const std::string vn =
              json_string(json_member(json_member(gen, "target"), "id"));
            std::function<bool(const jsont &)> mentions =
              [&](const jsont &n) -> bool
            {
              if(n.is_array())
              {
                for(const auto &c : as_array(n))
                  if(mentions(c))
                    return true;
                return false;
              }
              if(!n.is_object())
                return false;
              if(
                is_node_type(n, "Name") &&
                json_string(json_member(n, "id")) == vn)
                return true;
              // Calls may have effects or read state: not uniform.
              if(
                is_node_type(n, "Call") || is_node_type(n, "NamedExpr") ||
                is_node_type(n, "Await") || is_node_type(n, "Yield"))
                return true;
              for(const auto &kv : to_json_object(n))
                if(kv.first != "_type" && mentions(kv.second))
                  return true;
              return false;
            };
            if(!mentions(elt))
            {
              const std::size_t pc0 = pending_checks.size();
              exprt ev = convert_expression(elt);
              if(ev.is_not_nil() && !has_subexpr(ev, ID_side_effect))
              {
                // The element's checks (e.g. an unbound-local obligation
                // for a Name) hold only when it is evaluated at all: guard
                // them by a non-empty range (PLR 6.2.4). Declarations stay
                // outside the guard.
                if(pending_checks.size() > pc0)
                {
                  std::vector<codet> elt_checks(
                    pending_checks.begin() + pc0, pending_checks.end());
                  pending_checks.erase(
                    pending_checks.begin() + pc0, pending_checks.end());
                  code_blockt guarded;
                  for(auto &c : elt_checks)
                  {
                    if(c.get_statement() == ID_decl)
                      pending_checks.push_back(std::move(c));
                    else
                      guarded.add(std::move(c));
                  }
                  pending_checks.push_back(code_ifthenelset{
                    binary_relation_exprt{n, ID_gt, from_integer(0, n.type())},
                    std::move(guarded)});
                }
                uniform_elt = std::move(ev);
              }
              else
                pending_checks.erase(
                  pending_checks.begin() + pc0, pending_checks.end());
            }
          }
          typet et =
            uniform_elt.is_nil() ? python_int_type() : uniform_elt.type();
          struct_typet lt = python_list_type(et);
          static unsigned rc_ctr = 0;
          irep_idt tid{
            qualify_name("__range_comp_" + std::to_string(rc_ctr++))};
          if(symbol_table.lookup(tid) == nullptr)
          {
            symbolt ts{tid, lt, "python"};
            ts.base_name = id2string(tid);
            ts.is_lvalue = true;
            ts.is_state_var = true;
            ts.is_static_lifetime = current_function.empty();
            symbol_table.add(ts);
          }
          symbol_exprt tmp = symbol_table.lookup_ref(tid).symbol_expr();
          // Nondet the whole list (havocs length AND data)...
          pending_checks.push_back(
            code_frontend_assignt{tmp, side_effect_expr_nondett{lt, loc}});
          exprt zero = from_integer(0, signedbv_typet{64});
          const exprt clamped = typecast_exprt{n, signedbv_typet{64}};
          member_exprt len_m{tmp, "length", signedbv_typet{64}};
          if(no_ifs)
          {
            // No filter: length is EXACTLY the range size.
            pending_checks.push_back(code_frontend_assignt{len_m, clamped});
            if(uniform_elt.is_not_nil())
            {
              const typet &data_t = lt.components()[1].type();
              const typet &slot_t = to_array_type(data_t).element_type();
              exprt slot_v = uniform_elt.type() == slot_t
                               ? uniform_elt
                               : coerce_element(uniform_elt, slot_t);
              pending_checks.push_back(code_frontend_assignt{
                member_exprt{tmp, "data", data_t},
                array_of_exprt{std::move(slot_v), to_array_type(data_t)}});
            }
          }
          else
          {
            // Filter: 0 <= length <= range size (unknown how many survive).
            code_assumet a{and_exprt{
              binary_relation_exprt{len_m, ID_ge, zero},
              binary_relation_exprt{len_m, ID_le, clamped}}};
            a.add_source_location() = loc;
            pending_checks.push_back(std::move(a));
          }
          return std::move(tmp);
        }
        log.warning()
          << "range() in comprehension requires constant integer arguments"
          << messaget::eom;
        return nil_exprt{};
      }
      mp_integer start{0}, stop, step{1};
      if(ints.size() == 1)
        stop = ints[0];
      else
      {
        start = ints[0];
        stop = ints[1];
        if(ints.size() == 3)
          step = ints[2];
      }
      if(step == 0)
      {
        log.warning() << "range() step cannot be zero" << messaget::eom;
        return nil_exprt{};
      }
      // Iteration values take the Python int type so the bound
      // variable composes with other int literals/operations in the
      // element expression (under --python-unbounded-ints both are
      // integer_typet; in the default mode both are signedbv[64]).
      typet i64 = python_int_type();
      if(step > 0)
      {
        for(mp_integer i = start; i < stop; i += step)
          gi.const_values.push_back(from_integer(i, i64));
      }
      else
      {
        for(mp_integer i = start; i > stop; i += step)
          gi.const_values.push_back(from_integer(i, i64));
      }
    }
    else
    {
      // Generic fallback: evaluate the iterable expression and,
      // if it produces a list struct with a compile-time-constant
      // length, extract its data values. This covers iterables
      // that aren't a literal list, a tracked Name, or range() —
      // most importantly a function call returning a list
      // (`[g(x) for x in f()]`) and a subscript/attribute that
      // resolves to a list literal. Without this, such
      // comprehensions returned nil and the enclosing assignment
      // was silently dropped (the target Name became nondet).
      exprt iter_val = convert_expression(gen_iter);
      bool extracted = false;
      // When the iterable is a call to a function that returns a
      // constant list literal, convert_expression yields a
      // function-call side-effect rather than the literal struct.
      // Recover the literal from function_returned_literal (the
      // same single-return-literal cache used by dict/list
      // propagation in convert_assign).
      if(
        (iter_val.is_nil() || iter_val.id() == ID_side_effect) &&
        is_node_type(gen_iter, "Call") &&
        is_node_type(json_member(gen_iter, "func"), "Name"))
      {
        std::string callee =
          json_string(json_member(json_member(gen_iter, "func"), "id"));
        auto fl_it = function_returned_literal.find(callee);
        auto rc_it = function_return_count.find(callee);
        if(
          fl_it != function_returned_literal.end() &&
          rc_it != function_return_count.end() && rc_it->second == 1 &&
          is_python_list_type(fl_it->second.type()))
          iter_val = fl_it->second;
      }
      if(
        !iter_val.is_nil() && is_python_list_type(iter_val.type()) &&
        iter_val.id() == ID_struct && iter_val.operands().size() >= 2 &&
        iter_val.operands()[0].is_constant())
      {
        // Restrict to scalar element types. When the iterable's
        // elements are themselves containers (list/dict/tuple/
        // python_value), binding them to the iteration variable
        // and evaluating the element expression can exercise
        // container-valued code paths (e.g. `[1] + r` list
        // concatenation) whose nondet/exception modelling would
        // turn a previously-vacuous comprehension into a spurious
        // failure. The common useful case — a function returning
        // a list of scalars — is fully covered.
        const auto &iv_data =
          to_array_type(to_struct_type(iter_val.type()).components()[1].type());
        const typet &elem_t = iv_data.element_type();
        bool scalar_elem =
          elem_t.id() == ID_signedbv || elem_t.id() == ID_unsignedbv ||
          elem_t.id() == ID_floatbv || elem_t.id() == ID_bool ||
          is_python_string_type(elem_t);
        mp_integer len;
        if(
          scalar_elem &&
          !to_integer(to_constant_expr(iter_val.operands()[0]), len))
        {
          const exprt &data_arr = iter_val.operands()[1];
          for(mp_integer i = 0; i < len; ++i)
          {
            auto el = list_literal_element(data_arr, i.to_ulong());
            if(el.has_value())
              gi.const_values.push_back(std::move(*el));
          }
          extracted = true;
        }
      }
      if(!extracted)
      {
        log.warning()
          << "List comprehension iterable shape not supported (only literal "
             "list, name-of-tracked-list, range(), or a call/expression "
             "yielding a constant-length list)"
          << messaget::eom;
        return nil_exprt{};
      }
    }
    gens.push_back(std::move(gi));
  }

  if(gens.empty())
    return nil_exprt{};

  // Create symbols for all iteration variables
  for(auto &gi : gens)
  {
    std::string qname = qualify_name(gi.var_name);
    irep_idt sym_id{qname};
    if(symbol_table.lookup(sym_id) == nullptr)
    {
      symbolt sym{sym_id, python_int_type(), "python"};
      sym.base_name = gi.var_name;
      sym.is_lvalue = true;
      sym.is_state_var = true;
      symbol_table.add(sym);
    }
  }

  // Closure cell substrate (PLR §4.2.2), comprehension late-binding.
  // When the element is a closure (lambda) and no filters are present,
  // Python-3 semantics make every element closure share the loop
  // variable's cell, so all observe its FINAL value. Bind a unique
  // per-comprehension symbol to that final value and redirect the loop
  // variable to it while the element closures are converted, so they
  // reference the unique symbol (not the enclosing same-named binding,
  // which must not be clobbered). Gated to the closure element + no-ifs
  // case; anything else keeps the existing per-combination substitution.
  std::vector<std::string> comp_redirect_keys;
  {
    bool no_ifs = true;
    for(const auto &gen : as_array(generators))
    {
      const jsont &ifs = json_member(gen, "ifs");
      if(ifs.is_array() && !as_array(ifs).empty())
        no_ifs = false;
    }
    if(is_node_type(elt, "Lambda") && no_ifs)
    {
      static unsigned lcb_ctr = 0;
      for(auto &gi : gens)
      {
        if(gi.const_values.empty())
          continue; // only compile-time-enumerable iterables
        const exprt &final_val = gi.const_values.back();
        std::string un = gi.var_name + "$lc" + std::to_string(lcb_ctr++);
        irep_idt uid{qualify_name(un)};
        if(symbol_table.lookup(uid) == nullptr)
        {
          symbolt us{uid, final_val.type(), "python"};
          us.base_name = un;
          us.is_lvalue = true;
          us.is_state_var = true;
          us.is_static_lifetime = current_function.empty();
          symbol_table.add(us);
        }
        pending_checks.push_back(code_frontend_assignt{
          symbol_table.lookup_ref(uid).symbol_expr(), final_val});
        comprehension_var_redirect[gi.var_name] = uid;
        comp_redirect_keys.push_back(gi.var_name);
      }
    }
  }

  // Unroll all combinations
  // For single generator: iterate values
  // For nested: iterate cartesian product
  std::vector<std::vector<std::size_t>> combos;
  combos.push_back({});
  for(const auto &gi : gens)
  {
    std::vector<std::vector<std::size_t>> new_combos;
    // Use whichever source of values is populated.
    std::size_t n =
      gi.values.empty() ? gi.const_values.size() : gi.values.size();
    for(const auto &combo : combos)
    {
      for(std::size_t i = 0; i < n; i++)
      {
        auto new_combo = combo;
        new_combo.push_back(i);
        new_combos.push_back(std::move(new_combo));
      }
    }
    combos = std::move(new_combos);
  }

  // Evaluate elt for each combination
  exprt::operandst elements;
  // A filter clause that does not constant-evaluate cannot be decided
  // during unrolling; detect it and bail out to an exact loop lowering
  // (or a sound over-approximation) below. Snapshot pending_checks so
  // the abandoned partial unroll's side-effect checks are rolled back.
  bool symbolic_filter = false;
  const std::size_t pc_snapshot = pending_checks.size();
  // PLR 6.2.4: the first iterable is evaluated once, before the first
  // element (a display of calls: all its calls first, in order)
  if(!gens.empty() && !gens[0].values.empty())
  {
    bool effects = false;
    for(const jsont *v : gens[0].values)
      effects = effects || has_effectful_call(*v);
    if(effects)
    {
      std::vector<exprt> vals;
      static unsigned iter_val_ctr = 0;
      for(const jsont *v : gens[0].values)
      {
        exprt e = convert_expression(*v);
        if(!e.is_constant() && !e.is_nil())
        {
          // (its value now: a later value's call may change what it reads)
          const std::string nm =
            "__comp_iter_" + std::to_string(iter_val_ctr++);
          const irep_idt id{qualify_name(nm)};
          symbolt ts{id, e.type(), "python"};
          ts.base_name = nm;
          ts.is_lvalue = true;
          ts.is_state_var = true;
          ts.is_static_lifetime = current_function.empty();
          symbol_table.add(ts);
          const symbol_exprt t = symbol_table.lookup_ref(id).symbol_expr();
          pending_checks.push_back(code_frontend_assignt{t, e});
          e = t;
        }
        vals.push_back(std::move(e));
      }
      gens[0].const_values = std::move(vals);
      gens[0].values.clear();
    }
  }
  // PLR 6.2.4: a comprehension's iteration variables are its own, and
  // each element is evaluated with them bound. Each element binds them to
  // symbols of its own (assigned before the element is converted, so that
  // what the conversion emits beside the value -- a call's temporary, a
  // walrus's assignment -- reads the element's values: substituting the
  // value into the converted expression alone left `g(v)` called with an
  // unassigned v); the converted value is then substituted as before, for
  // the folds.
  std::map<std::string, std::optional<irep_idt>> shadowed_redirects;
  for(const auto &gi : gens)
    if(
      std::find(
        comp_redirect_keys.begin(), comp_redirect_keys.end(), gi.var_name) ==
        comp_redirect_keys.end() &&
      shadowed_redirects.count(gi.var_name) == 0)
    {
      auto r = comprehension_var_redirect.find(gi.var_name);
      shadowed_redirects[gi.var_name] = r == comprehension_var_redirect.end()
                                          ? std::optional<irep_idt>{}
                                          : std::optional<irep_idt>{r->second};
    }
  static unsigned element_binding_ctr = 0;
  for(const auto &combo : combos)
  {
    // Convert each iteration variable's value
    std::vector<std::pair<irep_idt, exprt>> bindings;
    for(std::size_t g = 0; g < gens.size(); g++)
    {
      exprt val;
      if(!gens[g].values.empty())
        val = convert_expression(*gens[g].values[combo[g]]);
      else
        val = gens[g].const_values[combo[g]];
      irep_idt bound_id{qualify_name(gens[g].var_name)};
      if(shadowed_redirects.count(gens[g].var_name) != 0)
      {
        const std::string nm =
          gens[g].var_name + "$elt" + std::to_string(element_binding_ctr++);
        bound_id = irep_idt{qualify_name(nm)};
        symbolt bs{bound_id, val.type(), "python"};
        bs.base_name = nm;
        bs.is_lvalue = true;
        bs.is_state_var = true;
        bs.is_static_lifetime = current_function.empty();
        symbol_table.add(bs);
        pending_checks.push_back(code_frontend_assignt{
          symbol_table.lookup_ref(bound_id).symbol_expr(), val});
        comprehension_var_redirect[gens[g].var_name] = bound_id;
      }
      bindings.push_back({bound_id, val});
    }

    // Bind types and string-constant values for THIS combination BEFORE
    // converting the element/filters: the iteration symbols are created
    // above with a placeholder int type, so conversion-time folds and
    // coercions otherwise see wrongly-typed operands (e.g. a
    // `'s' in x` filter folded against an int-typed symbol to a
    // definite-wrong constant, emptying or overfilling the result —
    // caught by ground-truth probes).
    for(const auto &[sym_id, val] : bindings)
    {
      symbol_table.get_writeable_ref(sym_id).type = val.type();
      auto sv = extract_string_value(val);
      if(sv.has_value())
        string_constants[sym_id] = sv.value();
      else
        string_constants.erase(sym_id);
    }

    // PLR 6.2.4: the conditions first; the element only for a combination
    // that passes them (its effects do not happen otherwise)
    // Check if conditions (filters) for this combination
    bool passes_filter = true;
    for(std::size_t g = 0; g < gens.size() && passes_filter; g++)
    {
      const jsont &gen = *std::next(as_array(generators).begin(), g);
      const jsont &ifs = json_member(gen, "ifs");
      if(ifs.is_array())
      {
        for(const auto &cond_json : as_array(ifs))
        {
          exprt cond_expr = convert_expression(cond_json);
          for(const auto &binding : bindings)
          {
            // Named locals: capturing a structured binding is a C++20
            // extension (see the elt-substitution loop above).
            const irep_idt &b_sym = binding.first;
            const exprt &b_val = binding.second;
            std::function<void(exprt &)> subst2 = [&](exprt &e)
            {
              if(
                e.id() == ID_symbol &&
                to_symbol_expr(e).get_identifier() == b_sym)
                e = b_val;
              else
                for(auto &op : e.operands())
                  subst2(op);
            };
            subst2(cond_expr);
          }
          // Try constant evaluation: check if all operands are constant
          // and the result can be computed
          // Try constant evaluation after substitution
          // Recursively simplify the expression
          std::function<exprt(const exprt &)> try_eval =
            [&](const exprt &e) -> exprt
          {
            if(e.is_constant())
              return e;
            // Simplify binary ops with constant operands
            if(e.operands().size() == 2)
            {
              exprt l = try_eval(e.operands()[0]);
              exprt r = try_eval(e.operands()[1]);
              if(
                l.is_constant() && r.is_constant() &&
                l.type().id() == ID_signedbv)
              {
                mp_integer a, b;
                if(
                  !to_integer(to_constant_expr(l), a) &&
                  !to_integer(to_constant_expr(r), b))
                {
                  if(e.id() == ID_mod && b != 0)
                    return from_integer(a % b, l.type());
                  if(e.id() == ID_plus)
                    return from_integer(a + b, l.type());
                  if(e.id() == ID_minus)
                    return from_integer(a - b, l.type());
                  if(e.id() == ID_mult)
                    return from_integer(a * b, l.type());
                  if(e.id() == ID_bitxor)
                  {
                    long long av = a.to_long(), bv = b.to_long();
                    return from_integer(av ^ bv, l.type());
                  }
                  if(e.id() == ID_div && b != 0)
                    return from_integer(a / b, l.type());
                  if(e.id() == ID_equal)
                    return a == b ? static_cast<exprt>(true_exprt{})
                                  : static_cast<exprt>(false_exprt{});
                  if(e.id() == ID_notequal)
                    return a != b ? static_cast<exprt>(true_exprt{})
                                  : static_cast<exprt>(false_exprt{});
                  if(e.id() == ID_lt)
                    return a < b ? static_cast<exprt>(true_exprt{})
                                 : static_cast<exprt>(false_exprt{});
                  if(e.id() == ID_gt)
                    return a > b ? static_cast<exprt>(true_exprt{})
                                 : static_cast<exprt>(false_exprt{});
                  if(e.id() == ID_le)
                    return a <= b ? static_cast<exprt>(true_exprt{})
                                  : static_cast<exprt>(false_exprt{});
                  if(e.id() == ID_ge)
                    return a >= b ? static_cast<exprt>(true_exprt{})
                                  : static_cast<exprt>(false_exprt{});
                }
              }
            }
            // if_exprt: evaluate condition
            if(e.id() == ID_if && e.operands().size() == 3)
            {
              exprt c = try_eval(e.operands()[0]);
              if(c.is_true())
                return try_eval(e.operands()[1]);
              if(c.is_false())
                return try_eval(e.operands()[2]);
            }
            // and/or
            if(e.id() == ID_and && e.operands().size() == 2)
            {
              exprt l = try_eval(e.operands()[0]);
              exprt r = try_eval(e.operands()[1]);
              if(l.is_false() || r.is_false())
                return false_exprt{};
              if(l.is_true() && r.is_true())
                return true_exprt{};
            }
            if(e.id() == ID_not && e.operands().size() == 1)
            {
              exprt o = try_eval(e.operands()[0]);
              if(o.is_true())
                return false_exprt{};
              if(o.is_false())
                return true_exprt{};
            }
            return e;
          };
          exprt simplified = try_eval(cond_expr);
          if(simplified.is_false())
            passes_filter = false;
          else if(!simplified.is_true())
          {
            // Symbolic filter: neither provably true nor false at
            // conversion time. The unroll previously INCLUDED such
            // elements unconditionally, producing definite-wrong list
            // contents in both directions (false failures and false
            // proofs of len()/content properties). Bail out to the
            // loop lowering below.
            symbolic_filter = true;
            passes_filter = false;
          }
        }
      }
    }
    if(symbolic_filter)
      break;
    if(!passes_filter)
      continue;
    // Evaluate elt and substitute
    const std::size_t before_elt = pending_checks.size();
    exprt elt_expr = convert_expression(elt);
    // what the conversion emitted may change state a later element reads
    // (a walrus's name): the value now, in a temporary
    const bool elt_effects = pending_checks.size() > before_elt;
    for(const auto &binding : bindings)
    {
      // Named locals rather than a structured binding: capturing a
      // structured binding in a lambda is a C++20 extension AppleClang
      // rejects under -Werror in this C++17 build.
      const irep_idt &b_sym = binding.first;
      const exprt &b_val = binding.second;
      std::function<void(exprt &)> subst = [&](exprt &e)
      {
        if(e.id() == ID_symbol && to_symbol_expr(e).get_identifier() == b_sym)
          e = b_val;
        else
          for(auto &op : e.operands())
            subst(op);
      };
      subst(elt_expr);
    }
    // PLR §6.2.7: if the element expression is `str(<iter-var>)`,
    // fold it to a concrete python_string_literal at conversion
    // time. (Mirrors the dict-comp constant-folding for the same
    // reason: the runtime-emitted cprover_string_of_int_func is
    // a side effect that the element-equal comparison can't see
    // through.)
    auto try_fold_str_call =
      [&](
        const jsont &call_ast,
        const std::vector<std::pair<irep_idt, exprt>> &binds) -> exprt
    {
      if(!is_node_type(call_ast, "Call"))
        return nil_exprt{};
      const jsont &func = json_member(call_ast, "func");
      if(!is_node_type(func, "Name"))
        return nil_exprt{};
      std::string fn_name = json_string(json_member(func, "id"));
      const jsont &args_n = json_member(call_ast, "args");
      if(!args_n.is_array() || as_array(args_n).size() != 1)
        return nil_exprt{};
      const jsont &arg = *as_array(args_n).begin();
      if(!is_node_type(arg, "Name"))
        return nil_exprt{};
      std::string aname = json_string(json_member(arg, "id"));
      const exprt *bound = nullptr;
      for(std::size_t g = 0; g < gens.size() && g < binds.size(); ++g)
        if(gens[g].var_name == aname)
          bound = &binds[g].second;
      if(bound == nullptr || !bound->is_constant())
        return nil_exprt{};
      mp_integer iv;
      if(
        bound->type().id() != ID_signedbv ||
        to_integer(to_constant_expr(*bound), iv))
        return nil_exprt{};
      if(fn_name == "str")
        return python_string_literal(integer2string(iv));
      return nil_exprt{};
    };
    if(exprt folded = try_fold_str_call(elt, bindings); folded.is_not_nil())
      elt_expr = std::move(folded);
    if(elt_effects && has_subexpr(elt_expr, ID_symbol))
    {
      const std::string nm =
        "__comp_elt_" + std::to_string(element_binding_ctr++);
      const irep_idt id{qualify_name(nm)};
      symbolt es{id, elt_expr.type(), "python"};
      es.base_name = nm;
      es.is_lvalue = true;
      es.is_state_var = true;
      es.is_static_lifetime = current_function.empty();
      symbol_table.add(es);
      const symbol_exprt e = symbol_table.lookup_ref(id).symbol_expr();
      pending_checks.push_back(code_frontend_assignt{e, elt_expr});
      elt_expr = e;
    }
    elements.push_back(elt_expr);
  }
  for(const auto &[name, previous] : shadowed_redirects)
  {
    if(previous.has_value())
      comprehension_var_redirect[name] = *previous;
    else
      comprehension_var_redirect.erase(name);
  }

  // Clear the per-combination string-constant bindings of the
  // iteration variables (they are conversion-scope only).
  for(const auto &gi : gens)
    string_constants.erase(irep_idt{qualify_name(gi.var_name)});

  // Clear the comprehension late-binding redirect now that all element
  // closures have been converted (they have baked in the unique symbol).
  for(const auto &k : comp_redirect_keys)
    comprehension_var_redirect.erase(k);

  if(symbolic_filter)
  {
    // Roll back checks emitted by the abandoned partial unroll.
    pending_checks.erase(
      pending_checks.begin() + pc_snapshot, pending_checks.end());
    const source_locationt loc = get_location(expr);
    // Exact route for the single-generator case: materialize the
    // iterable as a list value and lower to a real filtered loop
    // (emit_listcomp_loop evaluates the filter per iteration).
    if(gens.size() == 1)
    {
      const jsont &gen0 = *as_array(generators).begin();
      const jsont &gen0_iter = json_member(gen0, "iter");
      exprt iter_val = convert_expression(gen0_iter);
      if(
        (iter_val.is_nil() || !is_python_list_type(iter_val.type())) &&
        !gens[0].const_values.empty())
      {
        // range() with constant bounds: build the list struct from the
        // enumerated values (homogeneous ints).
        const typet et = gens[0].const_values.front().type();
        struct_typet lt = python_list_type(et);
        const typet stored_et =
          to_array_type(lt.components()[1].type()).element_type();
        const std::size_t cap = std::max<std::size_t>(
          PYTHON_MAX_LIST_LENGTH, gens[0].const_values.size());
        array_typet dt{stored_et, from_integer(cap, signedbv_typet{64})};
        {
          auto &comps = lt.components();
          if(comps.size() == 2)
            comps[1].type() = dt;
        }
        exprt::operandst data_elems;
        bool homogeneous = true;
        for(const auto &cv : gens[0].const_values)
        {
          if(cv.type() != stored_et)
          {
            homogeneous = false;
            break;
          }
          data_elems.push_back(cv);
        }
        if(homogeneous)
        {
          while(data_elems.size() < cap)
            data_elems.push_back(safe_zero(stored_et));
          iter_val = struct_exprt{
            {from_integer(
               static_cast<long long>(gens[0].const_values.size()),
               signedbv_typet{64}),
             build_list_data(std::move(data_elems), dt)},
            lt};
        }
      }
      if(!iter_val.is_nil() && is_soa_list_type(iter_val.type()))
      {
        exprt r = try_soa_map(
          elt, gens[0].var_name, iter_val, json_member(gen0, "ifs"), loc);
        if(!r.is_nil())
          return r;
      }
      if(!iter_val.is_nil() && is_python_list_type(iter_val.type()))
      {
        exprt r = emit_listcomp_loop(
          elt, gens[0].var_name, iter_val, json_member(gen0, "ifs"), loc);
        if(!r.is_nil())
          return r;
        pending_checks.erase(
          pending_checks.begin() + pc_snapshot, pending_checks.end());
      }
    }
    // Sound over-approximation for the remaining shapes (multiple
    // generators, or an iterable emit_listcomp_loop cannot take):
    // nondet data with 0 <= length <= unfiltered-combination count.
    // Imprecise but never definite-wrong, unlike the previous
    // include-unconditionally behaviour.
    typet et = python_int_type();
    struct_typet lt = python_list_type(et);
    static unsigned sf_ctr = 0;
    irep_idt tid{qualify_name("__symfilter_comp_" + std::to_string(sf_ctr++))};
    if(symbol_table.lookup(tid) == nullptr)
    {
      symbolt ts{tid, lt, "python"};
      ts.base_name = id2string(tid);
      ts.is_lvalue = true;
      ts.is_state_var = true;
      ts.is_static_lifetime = current_function.empty();
      symbol_table.add(ts);
    }
    symbol_exprt tmp = symbol_table.lookup_ref(tid).symbol_expr();
    pending_checks.push_back(
      code_frontend_assignt{tmp, side_effect_expr_nondett{lt, loc}});
    member_exprt len_m{tmp, "length", signedbv_typet{64}};
    exprt zero = from_integer(0, signedbv_typet{64});
    exprt nmax = from_integer(
      static_cast<long long>(
        std::min<std::size_t>(combos.size(), PYTHON_MAX_LIST_LENGTH)),
      signedbv_typet{64});
    code_assumet a{and_exprt{
      binary_relation_exprt{len_m, ID_ge, zero},
      binary_relation_exprt{len_m, ID_le, nmax}}};
    a.add_source_location() = loc;
    pending_checks.push_back(std::move(a));
    return std::move(tmp);
  }

  if(elements.empty())
  {
    // PLR §6.2.4: an empty comprehension yields an empty list,
    // NOT nil. Returning nil_exprt caused the surrounding
    // assignment / equality check to be silently dropped at
    // conversion time, masking incorrect assertions like
    // [x for x in []] == [0, 1, 4, 9].
    typet elem_type = python_int_type();
    struct_typet list_type = python_list_type(elem_type);
    const auto &data_type = to_array_type(list_type.components()[1].type());
    exprt::operandst zeros;
    return struct_exprt{
      {from_integer(0, signedbv_typet{64}),
       build_list_data(std::move(zeros), data_type)},
      list_type};
  }

  // Build the result list
  typet elem_type = elements[0].type();
  struct_typet list_type = python_list_type(elem_type);
  const auto &data_type = to_array_type(list_type.components()[1].type());

  // Coerce to the STORED element type: under the native string backend a
  // str element is stored as a string-id handle, not as the string itself.
  exprt::operandst data_elems;
  for(auto &e : elements)
  {
    e = coerce_element(e, data_type.element_type());
    data_elems.push_back(e);
  }

  exprt data = build_list_data(std::move(data_elems), data_type);
  exprt length =
    from_integer(static_cast<long long>(elements.size()), signedbv_typet{64});

  return struct_exprt{{length, data}, list_type};
}

// PLR §6.2.7: dict comprehension '{k: v for x in xs}'. Shares the
// generator-unrolling logic with convert_list_comp; builds a
// python_dict struct (length, keys array, values array) at the end.
/// Filtered DICT comprehension over an SoA list (the study's ex7):
/// the asymmetric clash rule (PLR 6.2.7 Dictionary displays: on
/// duplicate keys "the last datum ... stored" wins for the VALUE;
/// the surviving KEY OBJECT and its insertion position are the
/// first occurrence's -- the latter is CPython behaviour, verified
/// against CPython 3 since the PLR text pins only the value) --
///   KEY object + insertion POSITION <- FIRST passing occurrence
///   VALUE                           <- LAST  passing occurrence
/// Encoded with per-slot witness ARRAYS, forall-only:
///  single-binder tier (shape + images):
///   forall j < out_len:
///     0 <= w[j] < src_len AND filter(src[w[j]])
///     AND keys[j] == keyf(src[w[j]])
///     AND w[j] <= vw[j] < src_len AND filter(src[vw[j]])
///     AND keyf(src[vw[j]]) == keys[j]
///     AND values[j] == valf(src[vw[j]])
///   AND out_len <= src_len AND strictly-increasing w
///  two-binder tier (clash exactness):
///   forall j1 < j2 < out_len: keys[j1] != keys[j2]   (real dict)
///   forall j < out_len, i < w[j]:
///     filter(src[i]) => keyf(src[i]) != keys[j]      (FIRSTNESS)
///   forall j < out_len, i in (vw[j], src_len):
///     filter(src[i]) => keyf(src[i]) != keys[j]      (LASTNESS)
/// Completeness (every passing slot's key appears) is deliberately
/// NOT asserted: counting facts stay unprovable (sound). Nil when
/// the shape does not apply.
exprt python_convertert::try_soa_dict_comp(
  const jsont &key_expr_json,
  const jsont &val_expr_json,
  const jsont &gen,
  const source_locationt &loc)
{
  if(!python_smt_containers_flag())
    return nil_exprt{};
  const jsont &target = json_member(gen, "target");
  const jsont &ifs = json_member(gen, "ifs");
  if(!is_node_type(target, "Name"))
    return nil_exprt{};
  if(!ifs.is_array() || as_array(ifs).size() != 1)
    return nil_exprt{};
  const jsont &gen_iter = json_member(gen, "iter");
  // Resolve the iterable to an SoA value (Name or boxed field).
  exprt src = nil_exprt{};
  {
    std::string soa_td;
    if(is_node_type(gen_iter, "Subscript"))
    {
      const jsont &sv = json_member(gen_iter, "value");
      const jsont &sl = json_member(gen_iter, "slice");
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
      if(!soa_td.empty())
        src = td_field_read_memo(gen_iter, soa_list_type(soa_td));
    }
    else if(is_node_type(gen_iter, "Name"))
    {
      const irep_idt inid{
        qualify_name(json_string(json_member(gen_iter, "id")))};
      auto se = var_soa_elem.find(inid);
      if(se != var_soa_elem.end() && soa_eligible_td(se->second))
        src = soa_value_of_name(inid, soa_list_type(se->second));
      else
      {
        const symbolt *isym = symbol_table.lookup(inid);
        if(isym != nullptr && is_soa_list_type(isym->type))
          src = isym->symbol_expr();
      }
    }
  }
  if(src.is_nil() || !is_soa_list_type(src.type()))
    return nil_exprt{};
  const typet len_t = signedbv_typet{64};
  // Bind the loop var as a row index; convert key/value/filter.
  const std::string var_name = json_string(json_member(target, "id"));
  const irep_idt var_id{qualify_name(var_name)};
  if(symbol_table.lookup(var_id) == nullptr)
  {
    symbolt vs{var_id, len_t, "python"};
    vs.base_name = var_name;
    vs.is_lvalue = true;
    vs.is_state_var = true;
    vs.is_static_lifetime = current_function.empty();
    symbol_table.add(vs);
  }
  else
    symbol_table.get_writeable_ref(var_id).type = len_t;
  symbol_exprt var = symbol_table.lookup_ref(var_id).symbol_expr();
  std::optional<exprt> saved_rv;
  auto srv = soa_row_bindings.find(var_id);
  if(srv != soa_row_bindings.end())
    saved_rv = srv->second;
  soa_row_bindings[var_id] = src;
  const std::size_t pc0 = pending_checks.size();
  // A CALL in the key/value/filter is not a pure term; let
  // convert_user_call expression-inline small pure callees
  // (if/return chains) so e.g. a non-injective key function
  // becomes a nested if_exprt instead of tripping the purity
  // gate into the nondet fallback (the J-experiment gap).
  const bool saved_pic = pure_inline_context;
  pure_inline_context = true;
  exprt keyf = convert_expression(key_expr_json);
  exprt valf = convert_expression(val_expr_json);
  exprt filt = convert_expression(*as_array(ifs).begin());
  pure_inline_context = saved_pic;
  if(saved_rv.has_value())
    soa_row_bindings[var_id] = *saved_rv;
  else
    soa_row_bindings.erase(var_id);
  auto occurs_bare = [&](const exprt &e) -> bool
  {
    std::function<bool(const exprt &)> walk = [&](const exprt &n) -> bool
    {
      if(n == var)
        return true;
      if(n.id() == ID_index)
      {
        const auto &ix = to_index_expr(n);
        if(
          ix.index() == var && ix.array().id() == ID_member &&
          to_member_expr(ix.array()).compound() == src)
          return walk(ix.array());
      }
      for(const auto &op : n.operands())
        if(walk(op))
          return true;
      return false;
    };
    return walk(e);
  };
  if(filt.is_not_nil() && filt.type().id() != ID_bool)
    filt = python_truthiness(filt);
  const bool clean =
    pending_checks.size() == pc0 && !keyf.is_nil() && !valf.is_nil() &&
    !filt.is_nil() && quantifier_safe_term(keyf) &&
    quantifier_safe_term(valf) && quantifier_safe_term(filt) &&
    !has_subexpr(keyf, ID_side_effect) && !has_subexpr(valf, ID_side_effect) &&
    !has_subexpr(filt, ID_side_effect) && !occurs_bare(keyf) &&
    !occurs_bare(valf) && !occurs_bare(filt);
  if(!clean)
  {
    pending_checks.erase(pending_checks.begin() + pc0, pending_checks.end());
    return nil_exprt{};
  }
  member_exprt src_len{src, "length", len_t};
  static unsigned dcw_ctr = 0;
  const unsigned did = dcw_ctr++;
  symbol_exprt w = mint_witness_array("__dc_w_" + std::to_string(did));
  symbol_exprt vw = mint_witness_array("__dc_vw_" + std::to_string(did));
  struct_typet dict_t = python_dict_type(keyf.type(), valf.type());
  const auto &keys_at = to_array_type(dict_t.components()[1].type());
  const auto &vals_at = to_array_type(dict_t.components()[2].type());
  const irep_idt rid{qualify_name("__dc_out_" + std::to_string(did))};
  if(symbol_table.lookup(rid) == nullptr)
  {
    symbolt rs{rid, dict_t, "python"};
    rs.base_name = "__dc_out_" + std::to_string(did);
    rs.is_lvalue = true;
    rs.is_state_var = true;
    rs.is_static_lifetime = current_function.empty();
    symbol_table.add(rs);
  }
  symbol_exprt res = symbol_table.lookup_ref(rid).symbol_expr();
  // Member-wise nondet (the stub rule).
  for(const auto &comp : to_struct_type(dict_t).components())
    pending_checks.push_back(code_frontend_assignt{
      member_exprt{res, comp.get_name(), comp.type()},
      side_effect_expr_nondett{comp.type(), loc}});
  member_exprt out_len{res, "length", len_t};
  member_exprt out_keys{res, "keys", keys_at};
  member_exprt out_vals{res, "values", vals_at};
  pending_checks.push_back(code_assumet{and_exprt{
    binary_relation_exprt{out_len, ID_ge, from_integer(0, len_t)},
    binary_relation_exprt{out_len, ID_le, src_len}}});
  // Quantified binders.
  const irep_idt jid{qualify_name("__dc_j_" + std::to_string(did))};
  const irep_idt iid{qualify_name("__dc_i_" + std::to_string(did))};
  for(const irep_idt &qid : {jid, iid})
    if(symbol_table.lookup(qid) == nullptr)
    {
      symbolt qs{qid, len_t, "python"};
      qs.base_name = id2string(qid);
      qs.is_lvalue = true;
      qs.is_state_var = true;
      qs.is_static_lifetime = current_function.empty();
      symbol_table.add(qs);
    }
  const symbol_exprt j = symbol_table.lookup_ref(jid).symbol_expr();
  const symbol_exprt i = symbol_table.lookup_ref(iid).symbol_expr();
  exprt wj = index_exprt{w, j};
  exprt vwj = index_exprt{vw, j};
  auto subst = [&](const exprt &e, const exprt &row) -> exprt
  {
    exprt r = e;
    replace_expr(var, row, r);
    return r;
  };
  exprt key_e = keyf;
  if(key_e.type() != keys_at.element_type())
    key_e = coerce_element(key_e, keys_at.element_type());
  exprt val_e = valf;
  if(val_e.type() != vals_at.element_type())
    val_e = coerce_element(val_e, vals_at.element_type());
  // Single-binder tier.
  exprt payload = and_exprt{
    {binary_relation_exprt{from_integer(0, len_t), ID_le, wj},
     binary_relation_exprt{wj, ID_lt, src_len},
     subst(filt, wj),
     equal_exprt{index_exprt{out_keys, j}, subst(key_e, wj)},
     binary_relation_exprt{wj, ID_le, vwj},
     binary_relation_exprt{vwj, ID_lt, src_len},
     subst(filt, vwj),
     equal_exprt{subst(key_e, vwj), index_exprt{out_keys, j}},
     equal_exprt{index_exprt{out_vals, j}, subst(val_e, vwj)}}};
  pending_checks.push_back(
    code_assumet{forall_in_range(j, out_len, std::move(payload))});
  // Strictly increasing key witnesses (insertion order of FIRSTS).
  assume_strictly_increasing(w, j, out_len);
  // Two-binder tier: distinct keys; FIRSTNESS; LASTNESS.
  exprt keys_i_ne_j =
    notequal_exprt{index_exprt{out_keys, i}, index_exprt{out_keys, j}};
  pending_checks.push_back(code_assumet{forall_exprt{
    i,
    forall_exprt{
      j,
      implies_exprt{
        and_exprt{
          binary_relation_exprt{from_integer(0, len_t), ID_le, i},
          and_exprt{
            binary_relation_exprt{i, ID_lt, j},
            binary_relation_exprt{j, ID_lt, out_len}}},
        std::move(keys_i_ne_j)}}}});
  exprt::operandst fconj;
  fconj.push_back(binary_relation_exprt{from_integer(0, len_t), ID_le, j});
  fconj.push_back(binary_relation_exprt{j, ID_lt, out_len});
  fconj.push_back(binary_relation_exprt{from_integer(0, len_t), ID_le, i});
  fconj.push_back(binary_relation_exprt{i, ID_lt, wj});
  fconj.push_back(subst(filt, i));
  exprt firstness = implies_exprt{
    conjunction(fconj),
    notequal_exprt{subst(key_e, i), index_exprt{out_keys, j}}};
  pending_checks.push_back(
    code_assumet{forall_exprt{j, forall_exprt{i, std::move(firstness)}}});
  exprt::operandst lconj;
  lconj.push_back(binary_relation_exprt{from_integer(0, len_t), ID_le, j});
  lconj.push_back(binary_relation_exprt{j, ID_lt, out_len});
  lconj.push_back(binary_relation_exprt{vwj, ID_lt, i});
  lconj.push_back(binary_relation_exprt{i, ID_lt, src_len});
  lconj.push_back(subst(filt, i));
  exprt lastness = implies_exprt{
    conjunction(lconj),
    notequal_exprt{subst(key_e, i), index_exprt{out_keys, j}}};
  pending_checks.push_back(
    code_assumet{forall_exprt{j, forall_exprt{i, std::move(lastness)}}});
  // D5 COMPLETENESS (Remi's schema study): every passing source
  // element's key occupies a result slot -- via the slotof witness
  // array, DEPTH 1. This is real PLR semantics (the dict DOES
  // contain every passing key), so presence facts become provable
  // (`K in by` given a known passing element with key K).
  // AFFORDABILITY: the study's leave-one-out shows D5 is what makes
  // z3 model-finding intractable UNLESS triggered on its own
  // witness read -- the binder carries the trigger by NAME
  // (__pt$<array-key>$: smt2_conv emits
  // `:pattern ((select slotof c))`). Measured there: all six dict
  // configs timeout -> 0.3-3.4s with exactly this trigger.
  symbol_exprt slotof = mint_witness_array("__dc_slot_" + std::to_string(did));
  const irep_idt cid_t{
    qualify_name("__pt$__dc_slot_" + std::to_string(did) + "$c")};
  if(symbol_table.lookup(cid_t) == nullptr)
  {
    symbolt cs{cid_t, len_t, "python"};
    cs.base_name = id2string(cid_t);
    cs.is_lvalue = true;
    cs.is_state_var = true;
    cs.is_static_lifetime = current_function.empty();
    symbol_table.add(cs);
  }
  const symbol_exprt c_t = symbol_table.lookup_ref(cid_t).symbol_expr();
  exprt slot_c = index_exprt{slotof, c_t};
  exprt::operandst d5c;
  d5c.push_back(binary_relation_exprt{from_integer(0, len_t), ID_le, slot_c});
  d5c.push_back(binary_relation_exprt{slot_c, ID_lt, out_len});
  {
    exprt key_at_c = key_e;
    replace_expr(var, c_t, key_at_c);
    d5c.push_back(
      equal_exprt{index_exprt{out_keys, slot_c}, std::move(key_at_c)});
  }
  exprt filt_at_c = filt;
  replace_expr(var, c_t, filt_at_c);
  // NOT emitted here: registered for DEMAND-DRIVEN flush at the
  // first presence-consuming read of the result (see flush_d5_for).
  // Always-on D5 flipped refutation (SAT-direction) queries to
  // timeouts -- the study's model-finding diagnosis, reproduced.
  {
    code_assumet d5{forall_exprt{
      c_t,
      implies_exprt{
        and_exprt{
          binary_relation_exprt{from_integer(0, len_t), ID_le, c_t},
          and_exprt{
            binary_relation_exprt{c_t, ID_lt, src_len}, std::move(filt_at_c)}},
        conjunction(d5c)}}};
    d5_slott slot;
    slot.assume = std::move(d5);
    slot.var = var;
    slot.keyf = key_e;
    slot.filt = filt;
    slot.src_len = src_len;
    slot.slotof = slotof;
    slot.out_len = out_len;
    slot.out_keys = out_keys;
    slot.uid = did;
    // The bridge trigger: the first source-array read in keyf
    // (member of src indexed by var) -- its COMPONENT name keys
    // the __pt$ convention; those reads occur GROUNDED in program
    // guards, so E-matching fires where slotof never does.
    {
      std::function<void(const exprt &)> find_src = [&](const exprt &e) -> void
      {
        if(!slot.trig_comp.empty())
          return;
        if(
          e.id() == ID_index && to_index_expr(e).index() == var &&
          to_index_expr(e).array().id() == ID_member)
          slot.trig_comp = id2string(
            to_member_expr(to_index_expr(e).array()).get_component_name());
        for(const auto &op : e.operands())
          find_src(op);
      };
      find_src(key_e);
    }
    d5_slots.push_back(std::move(slot));
    d5_pending[rid] = d5_slots.size() - 1;
  }
  return std::move(res);
}

/// Demand-driven D5: if `dict_val` is (a symbol holding) a
/// witness-built dictcomp result with a registered completeness
/// axiom, emit it ONCE into pending_checks. Call at presence-
/// consuming sites (membership tests, subscript lookups).
void python_convertert::flush_d5_for(const exprt &dict_val)
{
  flush_d5_for(dict_val, nil_exprt{});
}

void python_convertert::flush_d5_for(const exprt &dict_val, const exprt &key)
{
  if(d5_pending.empty() || dict_val.id() != ID_symbol)
    return;
  auto it = d5_pending.find(to_symbol_expr(dict_val).get_identifier());
  if(it == d5_pending.end())
    return;
  d5_slott &slot = d5_slots[it->second];
  if(!slot.emitted)
  {
    slot.emitted = true;
    pending_checks.push_back(slot.assume);
  }
  // Per-key BRIDGE: the K-specialized instance
  //   forall b in [0, src_len): (filt(b) AND keyf(b) == K)
  //     => (0 <= slotof[b] < out_len AND out_keys[slotof[b]] == K)
  // -- follows from the general axiom (sound to assume), and
  // emitting it SPECIALIZED with a trigger on the SOURCE read cuts
  // the presence proof from MBQI-only minutes to E-matching
  // seconds: the source reads occur GROUNDED in program guards,
  // where the slotof select never does. One bridge per key text.
  if(key.is_nil() || slot.trig_comp.empty())
    return;
  if(!quantifier_safe_term(key) || has_subexpr(key, ID_side_effect))
    return;
  const std::string ktxt = key.pretty(0, 0);
  if(!slot.bridged_keys.insert(ktxt).second)
    return;
  const typet len_t = signedbv_typet{64};
  static unsigned bridge_ctr = 0;
  const irep_idt bcid{qualify_name(
    "__pt$" + slot.trig_comp + "$b" + std::to_string(bridge_ctr++))};
  if(symbol_table.lookup(bcid) == nullptr)
  {
    symbolt bs{bcid, len_t, "python"};
    bs.base_name = id2string(bcid);
    bs.is_lvalue = true;
    bs.is_state_var = true;
    bs.is_static_lifetime = current_function.empty();
    symbol_table.add(bs);
  }
  const symbol_exprt b = symbol_table.lookup_ref(bcid).symbol_expr();
  exprt keyf_b = slot.keyf;
  replace_expr(slot.var, b, keyf_b);
  exprt filt_b = slot.filt;
  replace_expr(slot.var, b, filt_b);
  exprt key_c = key;
  if(key_c.type() != keyf_b.type())
    key_c = coerce_element(key_c, keyf_b.type());
  exprt slot_b = index_exprt{slot.slotof, b};
  exprt::operandst concl;
  concl.push_back(binary_relation_exprt{from_integer(0, len_t), ID_le, slot_b});
  concl.push_back(binary_relation_exprt{slot_b, ID_lt, slot.out_len});
  concl.push_back(equal_exprt{index_exprt{slot.out_keys, slot_b}, key_c});
  exprt::operandst antec;
  antec.push_back(binary_relation_exprt{from_integer(0, len_t), ID_le, b});
  antec.push_back(binary_relation_exprt{b, ID_lt, slot.src_len});
  antec.push_back(std::move(filt_b));
  antec.push_back(equal_exprt{std::move(keyf_b), key_c});
  pending_checks.push_back(code_assumet{
    forall_exprt{b, implies_exprt{conjunction(antec), conjunction(concl)}}});
}

/// Two-generator nested comprehension over a recursive-SoA source
/// (the study's ex2):
///   [body for c in xs if F1 for n in c['f'] if F2]
/// via witness PAIRS (w1[j], w2[j]), forall-only:
///   forall j < out_len:
///     0 <= w1[j] < len(xs) AND F1(w1[j])
///     AND 0 <= w2[j] < f_len[w1[j]] AND F2(w1[j], w2[j])
///     AND out[j] == body(w1[j], w2[j])
///   lexicographically increasing pairs (order + injectivity).
/// out_len's upper bound is IMPLIED by injective in-range pairs;
/// completeness deliberately not asserted (counting facts stay
/// unprovable). Filters optional (0 or 1 per generator). Nil when
/// the shape does not apply.
exprt python_convertert::try_soa_nested_map(
  const jsont &elt,
  const jsont &gen1,
  const jsont &gen2,
  const source_locationt &loc)
{
  if(!python_smt_containers_flag())
    return nil_exprt{};
  const jsont &t1 = json_member(gen1, "target");
  const jsont &t2 = json_member(gen2, "target");
  if(!is_node_type(t1, "Name") || !is_node_type(t2, "Name"))
    return nil_exprt{};
  const jsont &ifs1 = json_member(gen1, "ifs");
  const jsont &ifs2 = json_member(gen2, "ifs");
  if(ifs1.is_array() && as_array(ifs1).size() > 1)
    return nil_exprt{};
  if(ifs2.is_array() && as_array(ifs2).size() > 1)
    return nil_exprt{};
  // Outer iterable: SoA (Name or boxed field).
  const jsont &it1 = json_member(gen1, "iter");
  exprt src = nil_exprt{};
  {
    std::string soa_td;
    if(is_node_type(it1, "Subscript"))
    {
      const jsont &sv = json_member(it1, "value");
      const jsont &sl = json_member(it1, "slice");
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
      if(!soa_td.empty())
        src = td_field_read_memo(it1, soa_list_type(soa_td));
    }
    else if(is_node_type(it1, "Name"))
    {
      const irep_idt inid{qualify_name(json_string(json_member(it1, "id")))};
      auto se = var_soa_elem.find(inid);
      if(se != var_soa_elem.end() && soa_eligible_td(se->second))
        src = soa_value_of_name(inid, soa_list_type(se->second));
      else
      {
        const symbolt *isym = symbol_table.lookup(inid);
        if(isym != nullptr && is_soa_list_type(isym->type))
          src = isym->symbol_expr();
      }
    }
  }
  if(src.is_nil() || !is_soa_list_type(src.type()))
    return nil_exprt{};
  // Inner iterable: Subscript(outer_var)['f'] with a flattened
  // nested-TD matrix family.
  const std::string v1 = json_string(json_member(t1, "id"));
  const std::string v2 = json_string(json_member(t2, "id"));
  const jsont &it2 = json_member(gen2, "iter");
  if(
    !is_node_type(it2, "Subscript") ||
    !is_node_type(json_member(it2, "value"), "Name") ||
    json_string(json_member(json_member(it2, "value"), "id")) != v1)
    return nil_exprt{};
  const jsont &isl = json_member(it2, "slice");
  if(!is_node_type(isl, "Constant") || !json_member(isl, "value").is_string())
    return nil_exprt{};
  const std::string fld = json_member(isl, "value").value;
  const auto &sst = to_struct_type(src.type());
  const std::string lcomp = fld + "_len";
  if(!sst.has_component(lcomp))
    return nil_exprt{};
  const typet len_t = signedbv_typet{64};
  // Bind both loop vars.
  auto bind_var = [&](const std::string &nm) -> symbol_exprt
  {
    const irep_idt id{qualify_name(nm)};
    if(symbol_table.lookup(id) == nullptr)
    {
      symbolt vs{id, len_t, "python"};
      vs.base_name = nm;
      vs.is_lvalue = true;
      vs.is_state_var = true;
      vs.is_static_lifetime = current_function.empty();
      symbol_table.add(vs);
    }
    else
      symbol_table.get_writeable_ref(id).type = len_t;
    return symbol_table.lookup_ref(id).symbol_expr();
  };
  symbol_exprt cvar = bind_var(v1);
  symbol_exprt nvar = bind_var(v2);
  const irep_idt cid{qualify_name(v1)};
  const irep_idt nid{qualify_name(v2)};
  std::optional<exprt> saved_c;
  auto sc = soa_row_bindings.find(cid);
  if(sc != soa_row_bindings.end())
    saved_c = sc->second;
  soa_row_bindings[cid] = src;
  std::optional<soa_nested_bindingt> saved_n;
  auto sn = soa_nested_row_bindings.find(nid);
  if(sn != soa_nested_row_bindings.end())
    saved_n = sn->second;
  soa_nested_row_bindings[nid] = soa_nested_bindingt{src, fld, cvar};
  const std::size_t pc0 = pending_checks.size();
  exprt body = convert_expression(elt);
  exprt f1 = ifs1.is_array() && !as_array(ifs1).empty()
               ? convert_expression(*as_array(ifs1).begin())
               : exprt{true_exprt{}};
  exprt f2 = ifs2.is_array() && !as_array(ifs2).empty()
               ? convert_expression(*as_array(ifs2).begin())
               : exprt{true_exprt{}};
  if(saved_c.has_value())
    soa_row_bindings[cid] = *saved_c;
  else
    soa_row_bindings.erase(cid);
  if(saved_n.has_value())
    soa_nested_row_bindings[nid] = *saved_n;
  else
    soa_nested_row_bindings.erase(nid);
  auto occurs_bare = [&](const exprt &e) -> bool
  {
    std::function<bool(const exprt &)> walk = [&](const exprt &n) -> bool
    {
      if(n == cvar || n == nvar)
      {
        return true;
      }
      if(n.id() == ID_index)
      {
        const auto &ix = to_index_expr(n);
        // legal: <member of src>[cvar]  (outer field read)
        if(
          ix.index() == cvar && ix.array().id() == ID_member &&
          to_member_expr(ix.array()).compound() == src)
          return walk(ix.array());
        // legal: (<member of src>[cvar])[nvar]  (nested field read)
        if(
          ix.index() == nvar && ix.array().id() == ID_index &&
          to_index_expr(ix.array()).index() == cvar &&
          to_index_expr(ix.array()).array().id() == ID_member &&
          to_member_expr(to_index_expr(ix.array()).array()).compound() == src)
          return walk(to_index_expr(ix.array()).array());
      }
      for(const auto &op : n.operands())
        if(walk(op))
          return true;
      return false;
    };
    return walk(e);
  };
  if(f1.is_not_nil() && f1.type().id() != ID_bool)
    f1 = python_truthiness(f1);
  if(f2.is_not_nil() && f2.type().id() != ID_bool)
    f2 = python_truthiness(f2);
  const bool clean =
    pending_checks.size() == pc0 && !body.is_nil() && !f1.is_nil() &&
    !f2.is_nil() && quantifier_safe_term(body) && quantifier_safe_term(f1) &&
    quantifier_safe_term(f2) && !has_subexpr(body, ID_side_effect) &&
    !has_subexpr(f1, ID_side_effect) && !has_subexpr(f2, ID_side_effect) &&
    !occurs_bare(body) && !occurs_bare(f1) && !occurs_bare(f2);
  if(!clean)
  {
    pending_checks.erase(pending_checks.begin() + pc0, pending_checks.end());
    return nil_exprt{};
  }
  member_exprt src_len{src, "length", len_t};
  member_exprt flen_arr{src, lcomp, sst.get_component(lcomp).type()};
  static unsigned nm_ctr = 0;
  const unsigned mid = nm_ctr++;
  symbol_exprt w1 = mint_witness_array("__nm_w1_" + std::to_string(mid));
  symbol_exprt w2 = mint_witness_array("__nm_w2_" + std::to_string(mid));
  typet et_out = body.type();
  struct_typet out_lt = python_list_type(et_out);
  const array_typet &out_dt = to_array_type(out_lt.components()[1].type());
  const irep_idt rid{qualify_name("__nm_out_" + std::to_string(mid))};
  if(symbol_table.lookup(rid) == nullptr)
  {
    symbolt rs{rid, out_lt, "python"};
    rs.base_name = "__nm_out_" + std::to_string(mid);
    rs.is_lvalue = true;
    rs.is_state_var = true;
    rs.is_static_lifetime = current_function.empty();
    symbol_table.add(rs);
  }
  symbol_exprt res = symbol_table.lookup_ref(rid).symbol_expr();
  for(const auto &comp : to_struct_type(out_lt).components())
    pending_checks.push_back(code_frontend_assignt{
      member_exprt{res, comp.get_name(), comp.type()},
      side_effect_expr_nondett{comp.type(), loc}});
  member_exprt out_len{res, "length", len_t};
  member_exprt out_data{res, "data", out_dt};
  pending_checks.push_back(code_assumet{
    binary_relation_exprt{out_len, ID_ge, from_integer(0, len_t)}});
  const irep_idt jid{qualify_name("__nm_j_" + std::to_string(mid))};
  if(symbol_table.lookup(jid) == nullptr)
  {
    symbolt js{jid, len_t, "python"};
    js.base_name = "__nm_j_" + std::to_string(mid);
    js.is_lvalue = true;
    js.is_state_var = true;
    js.is_static_lifetime = current_function.empty();
    symbol_table.add(js);
  }
  const symbol_exprt j = symbol_table.lookup_ref(jid).symbol_expr();
  exprt w1j = index_exprt{w1, j};
  exprt w2j = index_exprt{w2, j};
  auto subst2 = [&](const exprt &e) -> exprt
  {
    exprt r = e;
    replace_expr(cvar, w1j, r);
    replace_expr(nvar, w2j, r);
    return r;
  };
  exprt body_w = subst2(body);
  if(body_w.type() != out_dt.element_type())
    body_w = coerce_element(body_w, out_dt.element_type());
  // The BODY is DEFINITIONAL, not quantified: out_data is an
  // array_comprehension over j (total: junk beyond out_len, never
  // read there). Reads out_data[r] then beta-reduce in the backend
  // -- no quantifier instantiation on the two-level witness
  // selects, which Z3's saturation failed to close (x6 unknown).
  pending_checks.push_back(code_frontend_assignt{
    out_data, array_comprehension_exprt{j, std::move(body_w), out_dt}});
  // SEPARATE binder for the range/filter forall: sharing the
  // lambda's binder symbol corrupts one of the two bindings under
  // SSA renaming.
  const irep_idt kid{qualify_name("__nm_k_" + std::to_string(mid))};
  if(symbol_table.lookup(kid) == nullptr)
  {
    symbolt ks{kid, len_t, "python"};
    ks.base_name = "__nm_k_" + std::to_string(mid);
    ks.is_lvalue = true;
    ks.is_state_var = true;
    ks.is_static_lifetime = current_function.empty();
    symbol_table.add(ks);
  }
  const symbol_exprt k = symbol_table.lookup_ref(kid).symbol_expr();
  exprt w1k = index_exprt{w1, k};
  exprt w2k = index_exprt{w2, k};
  auto substk = [&](const exprt &e) -> exprt
  {
    exprt r = e;
    replace_expr(cvar, w1k, r);
    replace_expr(nvar, w2k, r);
    return r;
  };
  exprt::operandst conj;
  conj.push_back(binary_relation_exprt{from_integer(0, len_t), ID_le, w1k});
  conj.push_back(binary_relation_exprt{w1k, ID_lt, src_len});
  conj.push_back(substk(f1));
  conj.push_back(binary_relation_exprt{from_integer(0, len_t), ID_le, w2k});
  conj.push_back(binary_relation_exprt{w2k, ID_lt, index_exprt{flen_arr, w1k}});
  conj.push_back(substk(f2));
  pending_checks.push_back(
    code_assumet{forall_in_range(k, out_len, conjunction(conj))});
  // Lexicographic strict increase (order + injectivity).
  exprt w1p = index_exprt{w1, minus_exprt{k, from_integer(1, len_t)}};
  exprt w2p = index_exprt{w2, minus_exprt{k, from_integer(1, len_t)}};
  exprt lex = or_exprt{
    binary_relation_exprt{w1p, ID_lt, w1k},
    and_exprt{equal_exprt{w1p, w1k}, binary_relation_exprt{w2p, ID_lt, w2k}}};
  pending_checks.push_back(code_assumet{forall_exprt{
    k,
    implies_exprt{
      and_exprt{
        binary_relation_exprt{from_integer(1, len_t), ID_le, k},
        binary_relation_exprt{k, ID_lt, out_len}},
      std::move(lex)}}});
  return std::move(res);
}

/// Lower `all(<pred> for v1 in range(<hi1>) [for v2 in
/// range(<lo2>, <hi2>)])` (a GeneratorExp) to a nested forall term:
/// the quantified-assume channel. Range bounds may be arbitrary
/// pure expressions (len(xs), the outer binder for triangular
/// contracts). Binders are fresh i64 symbols bound over
/// [lo, hi); the predicate converts under row bindings when it
/// subscripts SoA lists (r['f'] resolves through the standard
/// hooks with the binder as the row index -- the iteration
/// variables here ARE indices by construction of range()).
/// Nil when the shape does not apply or the predicate is impure.
exprt python_convertert::try_quantified_all(const jsont &genexp)
{
  if(!is_node_type(genexp, "GeneratorExp"))
    return nil_exprt{};
  const jsont &elt = json_member(genexp, "elt");
  const jsont &gens = json_member(genexp, "generators");
  if(!gens.is_array() || as_array(gens).empty() || as_array(gens).size() > 2)
    return nil_exprt{};
  const typet len_t = signedbv_typet{64};
  struct boundt
  {
    symbol_exprt var{irep_idt{}, typet{}};
    exprt lo;
    exprt hi;
    irep_idt user_id;
    std::optional<typet> saved_type;
  };
  std::vector<boundt> binders;
  for(const auto &g : as_array(gens))
  {
    const jsont &tgt = json_member(g, "target");
    const jsont &ifs = json_member(g, "ifs");
    if(!is_node_type(tgt, "Name") || (ifs.is_array() && !as_array(ifs).empty()))
      return nil_exprt{};
    const jsont &it = json_member(g, "iter");
    if(
      !is_node_type(it, "Call") ||
      !is_node_type(json_member(it, "func"), "Name") ||
      json_string(json_member(json_member(it, "func"), "id")) != "range")
      return nil_exprt{};
    const jsont &rargs = json_member(it, "args");
    if(
      !rargs.is_array() || as_array(rargs).empty() ||
      as_array(rargs).size() > 2)
      return nil_exprt{};
    boundt b;
    const std::string vn = json_string(json_member(tgt, "id"));
    const irep_idt vid{qualify_name(vn)};
    // PLR 6.2.4: the comprehension's scope is SEPARATE -- the
    // iteration variable must not leak into (or clobber) an
    // equally-named enclosing variable. The user-visible symbol is
    // only TEMPORARILY retyped for predicate conversion (restored
    // below); the forall quantifies over a FRESH binder substituted
    // in afterwards, so the user's symbol is never bound or
    // assigned (reusing it as the binder corrupted the
    // UnboundLocal tracking of an existing same-named local -- a
    // crash found in the PLR review).
    if(symbol_table.lookup(vid) == nullptr)
    {
      symbolt vs{vid, len_t, "python"};
      vs.base_name = vn;
      vs.is_lvalue = true;
      vs.is_state_var = true;
      vs.is_static_lifetime = current_function.empty();
      symbol_table.add(vs);
      b.saved_type = std::nullopt;
    }
    else
    {
      b.saved_type = symbol_table.lookup_ref(vid).type;
      symbol_table.get_writeable_ref(vid).type = len_t;
    }
    b.user_id = vid;
    b.var = symbol_table.lookup_ref(vid).symbol_expr();
    const std::size_t pc0 = pending_checks.size();
    if(as_array(rargs).size() == 1)
    {
      b.lo = from_integer(0, len_t);
      b.hi = convert_expression(*as_array(rargs).begin());
    }
    else
    {
      auto ai = as_array(rargs).begin();
      b.lo = convert_expression(*ai);
      ++ai;
      b.hi = convert_expression(*ai);
    }
    if(
      b.lo.is_nil() || b.hi.is_nil() || pending_checks.size() != pc0 ||
      !quantifier_safe_term(b.lo) || !quantifier_safe_term(b.hi))
    {
      pending_checks.erase(pending_checks.begin() + pc0, pending_checks.end());
      return nil_exprt{};
    }
    if(b.lo.type() != len_t)
      b.lo = safe_typecast(std::move(b.lo), len_t);
    if(b.hi.type() != len_t)
      b.hi = safe_typecast(std::move(b.hi), len_t);
    binders.push_back(std::move(b));
  }
  // Convert the predicate with the binders in scope. A SPEC's
  // reads carry no runtime obligations (PLR-wise the assume()
  // primitive never executes its argument as checked program
  // code): emitted conditional-raise obligations (IndexError of
  // the contract's own subscripts) are DROPPED -- constraining
  // extra cells of an infinite array is benign (they are free
  // otherwise), and the range-bounded binder makes in-range reads
  // the intended reading. Any OTHER side effect (an assignment,
  // an unrecognized check) still rejects.
  const std::size_t pc1 = pending_checks.size();
  exprt pred = convert_expression(elt);
  bool only_obligations = true;
  for(std::size_t pi = pc1; pi < pending_checks.size(); ++pi)
    if(pending_checks[pi].get_statement() != ID_ifthenelse)
    {
      only_obligations = false;
      break;
    }
  const bool clean = only_obligations && !pred.is_nil() &&
                     quantifier_safe_term(pred) &&
                     !has_subexpr(pred, ID_side_effect);
  pending_checks.erase(pending_checks.begin() + pc1, pending_checks.end());
  if(!clean)
    return nil_exprt{};
  if(pred.type().id() != ID_bool)
    pred = python_truthiness(pred);
  // Substitute FRESH binder symbols for the user-visible ones
  // (inner binders may appear in outer bounds -- triangular
  // ranges -- so substitute in lo/hi too), then RESTORE the user
  // symbols' original types: the enclosing scope never sees the
  // binder (PLR 6.2.4).
  static unsigned qa_ctr = 0;
  for(auto &bnd : binders)
  {
    const irep_idt fid{qualify_name("__qa_b_" + std::to_string(qa_ctr++))};
    if(symbol_table.lookup(fid) == nullptr)
    {
      symbolt fs{fid, len_t, "python"};
      fs.base_name = id2string(fid);
      fs.is_lvalue = true;
      fs.is_state_var = true;
      fs.is_static_lifetime = current_function.empty();
      symbol_table.add(fs);
    }
    const symbol_exprt fresh = symbol_table.lookup_ref(fid).symbol_expr();
    replace_expr(bnd.var, fresh, pred);
    for(auto &other : binders)
    {
      replace_expr(bnd.var, fresh, other.lo);
      replace_expr(bnd.var, fresh, other.hi);
    }
    bnd.var = fresh;
    if(bnd.saved_type.has_value())
      symbol_table.get_writeable_ref(bnd.user_id).type = *bnd.saved_type;
  }
  // Innermost-out: wrap in foralls.
  exprt body = pred;
  for(auto it = binders.rbegin(); it != binders.rend(); ++it)
  {
    and_exprt range{
      binary_relation_exprt{it->lo, ID_le, it->var},
      binary_relation_exprt{it->var, ID_lt, it->hi}};
    body = forall_exprt{it->var, implies_exprt{std::move(range), body}};
  }
  return body;
}

/// Dict comprehension over a RUNTIME list value (PLR 6.2.4: the
/// comprehension's semantics IS its for-clause loop): a REAL
/// while-loop -- goto-level unwinding bounds it exactly like the
/// user-written `for x in xs: d[k(x)] = v(x)` -- with each
/// iteration binding the loop variable from data[i] and routing
/// the store through emit_dict_store (PLR 6.2.7 clash semantics:
/// replace-or-insert). The key/value expressions' conditional-
/// raise obligations (e.g. `%` TypeError) are REAL program
/// obligations (unlike an assume spec's) and are flushed INTO the
/// loop body, so they hold per iteration under unwinding.
/// Filter-free single generator with a plain Name target (the
/// caller gates). Nil when the shape cannot bind.
exprt python_convertert::build_dict_comp_over_list(
  const jsont &key_expr_json,
  const jsont &val_expr_json,
  const std::string &var_name,
  const exprt &src,
  const source_locationt &loc)
{
  const typet len_t = signedbv_typet{64};
  const auto &src_st = to_struct_type(src.type());
  const auto &src_data_t = to_array_type(src_st.components()[1].type());
  member_exprt src_len{src, "length", len_t};
  member_exprt src_data{src, "data", src_data_t};
  // The loop variable: a REAL symbol of the element type, assigned
  // per iteration (PLR 6.2.4 comprehension-scope latitude matches
  // the existing unroll path: the name is function-scoped here).
  const irep_idt vid{qualify_name(var_name)};
  const typet elem_t = src_data_t.element_type();
  std::optional<typet> saved_vt;
  if(symbol_table.lookup(vid) == nullptr)
  {
    symbolt vs{vid, elem_t, "python"};
    vs.base_name = var_name;
    vs.is_lvalue = true;
    vs.is_state_var = true;
    vs.is_static_lifetime = current_function.empty();
    symbol_table.add(vs);
  }
  else
  {
    saved_vt = symbol_table.lookup_ref(vid).type;
    symbol_table.get_writeable_ref(vid).type = elem_t;
  }
  symbol_exprt var = symbol_table.lookup_ref(vid).symbol_expr();
  // Convert key/value in the BODY context: their pending checks
  // (conditional raises of the key/value expressions) belong
  // inside the loop body.
  const std::size_t pc0 = pending_checks.size();
  exprt key_e = convert_expression(key_expr_json);
  exprt val_e = convert_expression(val_expr_json);
  std::vector<codet> body_checks(
    pending_checks.begin() + pc0, pending_checks.end());
  pending_checks.erase(pending_checks.begin() + pc0, pending_checks.end());
  if(saved_vt.has_value())
    symbol_table.get_writeable_ref(vid).type = *saved_vt;
  if(
    key_e.is_nil() || val_e.is_nil() || has_subexpr(key_e, ID_side_effect) ||
    has_subexpr(val_e, ID_side_effect))
    return nil_exprt{};
  struct_typet dict_t = python_dict_type(key_e.type(), val_e.type());
  const auto &keys_at = to_array_type(dict_t.components()[1].type());
  const auto &vals_at = to_array_type(dict_t.components()[2].type());
  static unsigned rdc_ctr = 0;
  const unsigned rdid = rdc_ctr++;
  const irep_idt rid{qualify_name("__rdc_out_" + std::to_string(rdid))};
  if(symbol_table.lookup(rid) == nullptr)
  {
    symbolt rs{rid, dict_t, "python"};
    rs.base_name = id2string(rid);
    rs.is_lvalue = true;
    rs.is_state_var = true;
    rs.is_static_lifetime = current_function.empty();
    symbol_table.add(rs);
  }
  symbol_exprt res = symbol_table.lookup_ref(rid).symbol_expr();
  code_blockt blk;
  blk.add(code_frontend_assignt{res, safe_zero(dict_t)});
  member_exprt dlen{res, "length", len_t};
  member_exprt dkeys{res, "keys", keys_at};
  member_exprt dvals{res, "values", vals_at};
  const irep_idt iid{qualify_name("__rdc_i_" + std::to_string(rdid))};
  if(symbol_table.lookup(iid) == nullptr)
  {
    symbolt is{iid, len_t, "python"};
    is.base_name = id2string(iid);
    is.is_lvalue = true;
    is.is_state_var = true;
    is.is_static_lifetime = current_function.empty();
    symbol_table.add(is);
  }
  symbol_exprt i_sym = symbol_table.lookup_ref(iid).symbol_expr();
  blk.add(code_frontend_assignt{i_sym, from_integer(0, len_t)});
  code_blockt body_blk;
  // var := data[i]  (bind, then the key/value obligations, then
  // the store -- the user-loop shape exactly).
  body_blk.add(code_frontend_assignt{var, index_exprt{src_data, i_sym}});
  for(const codet &c : body_checks)
    body_blk.add(c);
  exprt key_i = key_e;
  exprt val_i = val_e;
  if(key_i.type() != keys_at.element_type())
    key_i = coerce_element(key_i, keys_at.element_type());
  if(val_i.type() != vals_at.element_type())
    val_i = coerce_element(val_i, vals_at.element_type());
  emit_dict_store(body_blk, dkeys, dvals, dlen, key_i, val_i, loc);
  body_blk.add(
    code_frontend_assignt{i_sym, plus_exprt{i_sym, from_integer(1, len_t)}});
  code_whilet loop{
    binary_relation_exprt{i_sym, ID_lt, src_len}, std::move(body_blk)};
  loop.add_source_location() = loc;
  blk.add(std::move(loop));
  pending_checks.push_back(std::move(blk));
  return std::move(res);
}

exprt python_convertert::convert_dict_comp(const jsont &expr)
{
  const jsont &key_expr_json = json_member(expr, "key");
  const jsont &val_expr_json = json_member(expr, "value");
  const jsont &generators = json_member(expr, "generators");

  if(!generators.is_array() || as_array(generators).empty())
    return nil_exprt{};

  // Shapes the lowerings below do not model: the comprehension as the loop
  // it is (comprehension_as_loop).
  if(comprehension_needs_loop(expr))
  {
    exprt r = comprehension_as_loop(expr);
    if(r.is_not_nil())
      return r;
  }

  // Filtered single-generator dictcomp over an SoA list: the
  // two-witness asymmetric-clash encoding (study ex7). Tried
  // FIRST -- the constant-iterable path below requires literal
  // sources.
  if(as_array(generators).size() == 1)
  {
    exprt r = try_soa_dict_comp(
      key_expr_json,
      val_expr_json,
      *as_array(generators).begin(),
      get_location(expr));
    if(!r.is_nil())
      return r;
  }

  // Collect generators: supported iterables are literal lists and
  // range() calls with constant-integer arguments. Anything else
  // falls back to a nondet dict over-approximation.
  struct gen_info
  {
    // Plain-Name target: one name. Tuple-of-Names target (PLR §6.2.6:
    // `{k: v for k, v in pairs}` destructures each element): one name
    // per position.
    std::vector<std::string> var_names;
    // Either a list of jsont pointers from a literal [ ... ] or a
    // list of pre-computed integer values from a range().
    std::vector<const jsont *> json_values;
    std::vector<mp_integer> int_values;
    bool is_range = false;
    bool tuple_target = false;
  };
  std::vector<gen_info> gens;

  // Helper: try to evaluate range(a[, b[, c]]) with constant ints.
  auto try_range = [&](const jsont &call, std::vector<mp_integer> &out) -> bool
  {
    if(!is_node_type(call, "Call"))
      return false;
    const jsont &func = json_member(call, "func");
    if(!is_node_type(func, "Name"))
      return false;
    if(json_string(json_member(func, "id")) != "range")
      return false;
    const jsont &args_n = json_member(call, "args");
    if(!args_n.is_array() || as_array(args_n).empty())
      return false;
    std::vector<mp_integer> ints;
    for(const auto &a : as_array(args_n))
    {
      exprt av = convert_expression(a);
      if(!av.is_constant() || av.type().id() != ID_signedbv)
        return false;
      mp_integer v;
      if(to_integer(to_constant_expr(av), v))
        return false;
      ints.push_back(v);
    }
    mp_integer start{0}, stop, step{1};
    if(ints.size() == 1)
      stop = ints[0];
    else if(ints.size() == 2)
    {
      start = ints[0];
      stop = ints[1];
    }
    else if(ints.size() == 3)
    {
      start = ints[0];
      stop = ints[1];
      step = ints[2];
    }
    else
      return false;
    if(step == 0)
      return false;
    out.clear();
    if(step > 0)
    {
      for(mp_integer i = start; i < stop; i += step)
        out.push_back(i);
    }
    else
    {
      for(mp_integer i = start; i > stop; i += step)
        out.push_back(i);
    }
    return true;
  };

  for(const auto &gen : as_array(generators))
  {
    const jsont &gen_iter = json_member(gen, "iter");
    gen_info gi;
    const jsont &target = json_member(gen, "target");
    if(is_node_type(target, "Name"))
      gi.var_names.push_back(json_string(json_member(target, "id")));
    else if(is_node_type(target, "Tuple"))
    {
      // PLR §6.2.6 / §7.2: a tuple target destructures each element.
      // Support the flat Tuple-of-Names form; anything else (nested
      // tuples, starred targets) falls back to the sound nondet dict.
      const jsont &t_elts = json_member(target, "elts");
      bool all_names = t_elts.is_array() && !as_array(t_elts).empty();
      if(t_elts.is_array())
        for(const auto &te : as_array(t_elts))
        {
          if(is_node_type(te, "Name"))
            gi.var_names.push_back(json_string(json_member(te, "id")));
          else
            all_names = false;
        }
      if(!all_names)
      {
        log_overapprox(
          "dict comprehension with unsupported target shape: "
          "using nondet dict");
        return side_effect_expr_nondett{
          python_dict_type(python_value_type(), python_value_type()),
          source_locationt{}};
      }
      gi.tuple_target = true;
    }
    else
    {
      log_overapprox(
        "dict comprehension with unsupported target shape: "
        "using nondet dict");
      return side_effect_expr_nondett{
        python_dict_type(python_value_type(), python_value_type()),
        source_locationt{}};
    }
    std::vector<mp_integer> r_values;
    if(is_node_type(gen_iter, "List"))
    {
      const jsont &elts = json_member(gen_iter, "elts");
      if(elts.is_array())
      {
        for(const auto &e : as_array(elts))
          gi.json_values.push_back(&e);
      }
    }
    else if(try_range(gen_iter, r_values))
    {
      if(gi.tuple_target)
      {
        // PLR §7.2: destructuring an int raises TypeError; don't
        // mis-bind — fall back soundly.
        log_overapprox(
          "dict comprehension tuple target over range(): "
          "using nondet dict");
        return side_effect_expr_nondett{
          python_dict_type(python_value_type(), python_value_type()),
          source_locationt{}};
      }
      gi.is_range = true;
      gi.int_values = std::move(r_values);
    }
    else if(is_node_type(gen_iter, "Name"))
    {
      // A Name bound to a TRACKED list literal (`src = [1, 2, 1];
      // {k: k * 10 for k in src}`) enumerates exactly like the
      // inline literal -- previously this fell to the nondet-dict
      // over-approximation, so even the CONCRETE duplicate-key case
      // lost its dedup semantics (perf-study k1).
      const irep_idt nid{
        qualify_name(json_string(json_member(gen_iter, "id")))};
      // AST provenance first: enumerate the bound List literal's
      // ELEMENT NODES exactly like the inline form (covers tuples of
      // class instances -- the user-__eq__ dictcomp, k5).
      auto ast_it = name_list_ast.find(nid);
      if(ast_it != name_list_ast.end())
      {
        const jsont &lits = json_member(*ast_it->second, "elts");
        if(lits.is_array())
        {
          for(const auto &e : as_array(lits))
            gi.json_values.push_back(&e);
          gens.push_back(std::move(gi));
          continue;
        }
      }
      auto ll = list_literals.find(nid);
      bool resolved = false;
      if(ll != list_literals.end() && ll->second.id() == ID_struct)
      {
        auto entries = list_literal_leading(ll->second);
        if(entries.has_value())
        {
          bool all_const = true;
          for(const exprt &e : *entries)
            if(!e.is_constant())
              all_const = false;
          if(all_const)
          {
            for(const exprt &e : *entries)
            {
              mp_integer iv;
              if(
                e.type().id() == ID_signedbv &&
                !to_integer(to_constant_expr(e), iv))
                gi.int_values.push_back(iv);
              else
              {
                gi.int_values.clear();
                break;
              }
            }
            if(gi.int_values.size() == entries->size())
            {
              gi.is_range = true; // reuse the pre-evaluated-ints path
              resolved = true;
            }
          }
        }
      }
      if(!resolved)
      {
        // RUNTIME list iterable (a list parameter / a call
        // result): desugar to the comprehension's DEFINING loop
        // (PLR 6.2.4 -- the comprehension IS the for-clause
        // nest) over emit_dict_store, the choke point that
        // already implements the clash semantics (PLR 6.2.7:
        // replace-or-insert = first key position, last value).
        // The unroll is bounded by the list model's capacity,
        // with the standard fail-closed scan-bound guard past
        // it -- exactly the for-loop latitude.
        if(
          as_array(generators).size() == 1 && !gi.tuple_target &&
          gi.var_names.size() == 1)
        {
          exprt src = convert_expression(gen_iter);
          if(
            !src.is_nil() && is_python_list_type(src.type()) &&
            (!json_member(gen, "ifs").is_array() ||
             as_array(json_member(gen, "ifs")).empty()))
          {
            exprt r = build_dict_comp_over_list(
              key_expr_json,
              val_expr_json,
              gi.var_names.front(),
              src,
              get_location(expr));
            if(!r.is_nil())
              return r;
          }
        }
        log_overapprox(
          "dict comprehension with non-literal iterable: using nondet dict");
        return side_effect_expr_nondett{
          python_dict_type(python_value_type(), python_value_type()),
          source_locationt{}};
      }
    }
    else
    {
      log_overapprox(
        "dict comprehension with non-literal iterable: using nondet dict");
      return side_effect_expr_nondett{
        python_dict_type(python_value_type(), python_value_type()),
        source_locationt{}};
    }
    gens.push_back(std::move(gi));
  }

  // Register iteration-variable symbols.
  for(auto &gi : gens)
  {
    for(const auto &vn : gi.var_names)
    {
      std::string qname = qualify_name(vn);
      irep_idt sym_id{qname};
      if(symbol_table.lookup(sym_id) == nullptr)
      {
        symbolt sym{sym_id, python_int_type(), "python"};
        sym.base_name = vn;
        sym.is_lvalue = true;
        sym.is_state_var = true;
        symbol_table.add(sym);
      }
    }
  }

  // Cartesian-product unroll.
  std::vector<std::vector<std::size_t>> combos{{}};
  for(const auto &gi : gens)
  {
    const std::size_t n =
      gi.is_range ? gi.int_values.size() : gi.json_values.size();
    std::vector<std::vector<std::size_t>> next;
    for(const auto &combo : combos)
      for(std::size_t i = 0; i < n; i++)
      {
        auto c = combo;
        c.push_back(i);
        next.push_back(std::move(c));
      }
    combos = std::move(next);
  }

  // Evaluate (key, value) pairs for each combination, applying ifs.
  std::vector<std::pair<exprt, exprt>> pairs;
  for(const auto &combo : combos)
  {
    std::vector<std::pair<irep_idt, exprt>> bindings;
    for(std::size_t g = 0; g < gens.size(); g++)
    {
      if(gens[g].is_range)
      {
        bindings.push_back(
          {irep_idt{qualify_name(gens[g].var_names.front())},
           from_integer(gens[g].int_values[combo[g]], python_int_type())});
      }
      else if(!gens[g].tuple_target)
      {
        bindings.push_back(
          {irep_idt{qualify_name(gens[g].var_names.front())},
           convert_expression(*gens[g].json_values[combo[g]])});
      }
      else
      {
        // Tuple target: the element must be a literal Tuple of the
        // same arity (PLR §7.2 raises ValueError on arity mismatch
        // and TypeError on non-iterables; those shapes fall back to
        // the sound nondet dict rather than mis-binding).
        const jsont &ev = *gens[g].json_values[combo[g]];
        const jsont &ev_elts = json_member(ev, "elts");
        if(
          !is_node_type(ev, "Tuple") || !ev_elts.is_array() ||
          as_array(ev_elts).size() != gens[g].var_names.size())
        {
          log_overapprox(
            "dict comprehension tuple target over a non-tuple or "
            "arity-mismatched element: using nondet dict");
          return side_effect_expr_nondett{
            python_dict_type(python_value_type(), python_value_type()),
            source_locationt{}};
        }
        std::size_t vi = 0;
        for(const auto &ee : as_array(ev_elts))
          bindings.push_back(
            {irep_idt{qualify_name(gens[g].var_names[vi++])},
             convert_expression(ee)});
      }
    }

    std::function<void(exprt &)> subst = [&](exprt &e)
    {
      for(const auto &[sym_id, val] : bindings)
        if(e.id() == ID_symbol && to_symbol_expr(e).get_identifier() == sym_id)
        {
          e = val;
          return;
        }
      for(auto &op : e.operands())
        subst(op);
    };

    // Bind the iteration variables' types and string values for THIS
    // combination before converting the filters, key and value (as the list
    // comprehension does): the symbols carry a placeholder int type, so a
    // string variable in `x + "v"` would otherwise raise a TypeError.
    for(const auto &[sym_id, val] : bindings)
    {
      if(val.is_nil())
        continue;
      symbol_table.get_writeable_ref(sym_id).type = val.type();
      auto sv = extract_string_value(val);
      if(sv.has_value())
        string_constants[sym_id] = sv.value();
      else
        string_constants.erase(sym_id);
    }

    // Check filter 'if' clauses.
    bool passes = true;
    for(std::size_t g = 0; g < gens.size() && passes; g++)
    {
      const jsont &gen = *std::next(as_array(generators).begin(), g);
      const jsont &ifs = json_member(gen, "ifs");
      if(ifs.is_array())
      {
        for(const auto &cond_json : as_array(ifs))
        {
          exprt cond = convert_expression(cond_json);
          subst(cond);
          simplify(cond, namespacet{symbol_table});
          // Constant-fold obvious cases.
          if(cond.is_false())
          {
            passes = false;
            break;
          }
          if(!cond.is_true())
          {
            // Symbolic filter: not decidable during the unroll.
            // Treating it as true produced definite-wrong dict
            // contents (the same disease the list-comp unroll had);
            // over-approximate soundly instead.
            log_overapprox(
              "dict comprehension with non-constant filter: "
              "using nondet dict");
            for(const auto &[sym_id, val] : bindings)
              string_constants.erase(sym_id);
            return side_effect_expr_nondett{
              python_dict_type(python_value_type(), python_value_type()),
              source_locationt{}};
          }
        }
      }
    }
    if(!passes)
      continue;

    exprt k = convert_expression(key_expr_json);
    exprt v = convert_expression(val_expr_json);
    subst(k);
    subst(v);
    // PLR §3.2: a dict-comprehension key must be hashable; a list/dict/set key
    // raises TypeError ('unhashable type').
    raise_if_unhashable(k);
    // PLR §6.2.7: when a dict-comp key/value is a function call
    // whose only non-constant argument was the iteration variable,
    // the post-substitution expression is a side-effect (e.g.
    // {__string_len, __string_ptr} for str(i)) that no longer
    // refers to the constant. To recover the constant fold, when
    // the key was the AST `str(<iter-var>)` we re-convert it with
    // the iteration variable replaced by its concrete constant.
    auto try_constant_fold_call =
      [&](
        const jsont &call_ast,
        const std::vector<std::pair<irep_idt, exprt>> &binds) -> exprt
    {
      if(!is_node_type(call_ast, "Call"))
        return nil_exprt{};
      const jsont &func = json_member(call_ast, "func");
      if(!is_node_type(func, "Name"))
        return nil_exprt{};
      std::string fn_name = json_string(json_member(func, "id"));
      const jsont &args_n = json_member(call_ast, "args");
      if(!args_n.is_array() || as_array(args_n).size() != 1)
        return nil_exprt{};
      const jsont &arg = *as_array(args_n).begin();
      // Only support an argument that is the iteration variable
      // directly. (Compound expressions like str(i+1) would
      // require recursive AST evaluation.)
      if(!is_node_type(arg, "Name"))
        return nil_exprt{};
      std::string aname = json_string(json_member(arg, "id"));
      irep_idt qid{qualify_name(aname)};
      const exprt *bound = nullptr;
      for(const auto &[sid, val] : binds)
      {
        if(sid == qid)
        {
          bound = &val;
          break;
        }
      }
      if(bound == nullptr || !bound->is_constant())
        return nil_exprt{};
      mp_integer iv;
      if(
        bound->type().id() != ID_signedbv ||
        to_integer(to_constant_expr(*bound), iv))
        return nil_exprt{};
      // Fold known builtins.
      if(fn_name == "str")
        return python_string_literal(integer2string(iv));
      return nil_exprt{};
    };
    if(exprt folded_k = try_constant_fold_call(key_expr_json, bindings);
       folded_k.is_not_nil())
      k = std::move(folded_k);
    if(exprt folded_v = try_constant_fold_call(val_expr_json, bindings);
       folded_v.is_not_nil())
      v = std::move(folded_v);
    pairs.emplace_back(std::move(k), std::move(v));
  }

  // The per-combination string values are conversion-scope only.
  for(const auto &gi : gens)
    for(const auto &vn : gi.var_names)
      string_constants.erase(irep_idt{qualify_name(vn)});

  // Assemble through build_dict_value -- the ONE dict constructor.
  // It implements Python's clash rule for duplicate keys (PLR 6.2.7,
  // verified on CPython: KEY object and insertion POSITION from the
  // FIRST occurrence, VALUE from the LAST), which this enumerated
  // path previously skipped -- {k: k * 10 for k in [1, 2, 1]} kept 3
  // entries where Python has 2 (perf-study k1), and len()/iteration
  // over the result were wrong.
  return build_dict_value(std::move(pairs), get_location(expr));
}

bool python_convertert::comprehension_needs_loop(const jsont &expr)
{
  const jsont &generators = json_member(expr, "generators");
  if(!generators.is_array())
    return false;
  // The closed forms under --python-smt-containers keep their shapes.
  if(python_smt_containers_flag())
    return false;
  // A dict comprehension: its lowering takes literal and range() iterables
  // of names, and read the elements' contents imprecisely
  // (`{x["k"]: x["v"] for x in items}` lost the keys); the loop takes every
  // iterable a for statement takes.
  if(is_node_type(expr, "DictComp"))
    return true;
  std::function<bool(const jsont &)> has_comp = [&](const jsont &n) -> bool
  {
    if(
      is_node_type(n, "ListComp") || is_node_type(n, "SetComp") ||
      is_node_type(n, "DictComp") || is_node_type(n, "GeneratorExp"))
      return true;
    if(n.is_array())
    {
      for(const auto &e : as_array(n))
        if(has_comp(e))
          return true;
      return false;
    }
    if(!n.is_object())
      return false;
    for(const auto &kv : to_json_object(n))
      if(kv.first != "_type" && has_comp(kv.second))
        return true;
    return false;
  };
  bool first = true;
  for(const auto &gen : as_array(generators))
  {
    const jsont &target = json_member(gen, "target");
    // A target that is not a name (`for k, v in d.items()`).
    if(!is_node_type(target, "Name"))
      return true;
    const jsont &it = json_member(gen, "iter");
    if(first)
    {
      // A tuple, displayed or bound to a name.
      if(is_node_type(it, "Tuple"))
        return true;
      if(is_node_type(it, "Name"))
      {
        const symbolt *s =
          symbol_table.lookup(qualify_name(json_string(json_member(it, "id"))));
        if(s != nullptr && is_python_tuple_type(s->type))
          return true;
      }
    }
    first = false;
  }
  // An element or condition that is itself a comprehension (it is
  // evaluated again at each iteration).
  for(const char *k : {"elt", "key", "value"})
    if(has_comp(json_member(expr, k)))
      return true;
  return false;
}

exprt python_convertert::comprehension_as_loop(const jsont &expr)
{
  // PLR 6.2.4: `[E for T1 in I1 if C1 for T2 in I2 ...]` is the list the
  // loops `for T1 in I1: if C1: for T2 in I2: ... append(E)` build, in a
  // scope of their own (the targets are not names of the enclosing scope;
  // I1 is evaluated in it). A set and a dict comprehension add to a set or
  // a dict; a generator expression is modelled as a list, as elsewhere.
  // The loops are converted as for statements, so every iterable and
  // target a for statement accepts is accepted here.
  const std::string kind = json_string(json_member(expr, "_type"));
  const jsont &generators = json_member(expr, "generators");
  // A class body: the comprehension's scope does not see the class's names,
  // which a rewrite into the class body would.
  if(current_function.empty() && !current_class.empty())
    return nil_exprt{};
  std::function<bool(const jsont &)> impure = [&](const jsont &n) -> bool
  {
    if(
      is_node_type(n, "Call") || is_node_type(n, "Await") ||
      is_node_type(n, "Yield") || is_node_type(n, "YieldFrom") ||
      is_node_type(n, "NamedExpr"))
      return true;
    if(n.is_array())
    {
      for(const auto &e : as_array(n))
        if(impure(e))
          return true;
      return false;
    }
    if(!n.is_object())
      return false;
    for(const auto &kv : to_json_object(n))
      if(kv.first != "_type" && impure(kv.second))
        return true;
    return false;
  };
  // A range() of a non-constant bound: the loop over it terminates only
  // under an unwinding bound, which a comprehension that was given some
  // value before must not need (a loop over a list or tuple ends at the
  // list model's capacity).
  for(const auto &gen : as_array(generators))
  {
    const jsont &it = json_member(gen, "iter");
    if(
      is_node_type(it, "Call") &&
      is_node_type(json_member(it, "func"), "Name") &&
      json_string(json_member(json_member(it, "func"), "id")) == "range")
      for(const auto &a : as_array(json_member(it, "args")))
        if(!is_node_type(a, "Constant"))
          return nil_exprt{};
  }
  std::set<std::string> names;
  std::function<void(const jsont &)> target_names = [&](const jsont &t)
  {
    if(is_node_type(t, "Name"))
      names.insert(json_string(json_member(t, "id")));
    else if(is_node_type(t, "Tuple") || is_node_type(t, "List"))
    {
      for(const auto &e : as_array(json_member(t, "elts")))
        target_names(e);
    }
    else if(is_node_type(t, "Starred"))
      target_names(json_member(t, "value"));
  };
  for(const auto &gen : as_array(generators))
  {
    if(json_member(gen, "is_async").is_true())
      return nil_exprt{};
    const jsont &t = json_member(gen, "target");
    if(
      !is_node_type(t, "Name") && !is_node_type(t, "Tuple") &&
      !is_node_type(t, "List"))
      return nil_exprt{};
    target_names(t);
    // A generator expression is consumed lazily (any, all and next stop
    // early): evaluated as a list, its element must not have effects.
    if(kind == "GeneratorExp" && impure(json_member(gen, "ifs")))
      return nil_exprt{};
  }
  if(kind == "GeneratorExp" && impure(json_member(expr, "elt")))
    return nil_exprt{};

  static unsigned comp_ctr = 0;
  const std::string prefix = "__comp" + std::to_string(comp_ctr++) + "_";
  const std::string result = prefix + "result";
  std::map<std::string, std::string> ren;
  for(const auto &n : names)
    ren[n] = prefix + n;
  auto located = [&](const char *type)
  {
    json_objectt o;
    for(const char *k :
        {"lineno", "col_offset", "end_lineno", "end_col_offset"})
      o[k] = json_member(expr, k);
    o["_type"] = json_stringt{type};
    return o;
  };
  auto name_node = [&](const std::string &id, const char *ctx_type)
  {
    json_objectt nm = located("Name");
    nm["id"] = json_stringt{id};
    json_objectt ctx;
    ctx["_type"] = json_stringt{ctx_type};
    nm["ctx"] = std::move(ctx);
    return nm;
  };
  std::function<jsont(const jsont &)> rename = [&](const jsont &n) -> jsont
  {
    if(n.is_array())
    {
      json_arrayt a;
      for(const auto &c : as_array(n))
        a.push_back(rename(c));
      return std::move(a);
    }
    if(!n.is_object())
      return n;
    json_objectt o;
    for(const auto &kv : to_json_object(n))
      o[kv.first] = rename(kv.second);
    if(is_node_type(n, "Name"))
    {
      auto r = ren.find(json_string(json_member(n, "id")));
      if(r != ren.end())
        o["id"] = json_stringt{r->second};
    }
    return std::move(o);
  };

  // The innermost statement: add the element to the result.
  json_objectt inner;
  if(kind == "DictComp")
  {
    inner = located("Assign");
    json_objectt sub = located("Subscript");
    sub["value"] = name_node(result, "Load");
    sub["slice"] = rename(json_member(expr, "key"));
    json_objectt ctx;
    ctx["_type"] = json_stringt{"Store"};
    sub["ctx"] = std::move(ctx);
    json_arrayt targets;
    targets.push_back(std::move(sub));
    inner["targets"] = std::move(targets);
    inner["value"] = rename(json_member(expr, "value"));
  }
  else
  {
    inner = located("Expr");
    json_objectt call = located("Call");
    json_objectt attr = located("Attribute");
    attr["value"] = name_node(result, "Load");
    attr["attr"] = json_stringt{kind == "SetComp" ? "add" : "append"};
    json_objectt actx;
    actx["_type"] = json_stringt{"Load"};
    attr["ctx"] = std::move(actx);
    call["func"] = std::move(attr);
    json_arrayt args;
    args.push_back(rename(json_member(expr, "elt")));
    call["args"] = std::move(args);
    call["keywords"] = json_arrayt{};
    inner["value"] = std::move(call);
  }
  jsont body = std::move(inner);
  std::vector<const jsont *> gens;
  for(const auto &g : as_array(generators))
    gens.push_back(&g);
  for(auto g = gens.rbegin(); g != gens.rend(); ++g)
  {
    const jsont &ifs = json_member(**g, "ifs");
    if(ifs.is_array())
    {
      std::vector<const jsont *> conds;
      for(const auto &c : as_array(ifs))
        conds.push_back(&c);
      for(auto c = conds.rbegin(); c != conds.rend(); ++c)
      {
        json_objectt iff = located("If");
        iff["test"] = rename(**c);
        json_arrayt b;
        b.push_back(std::move(body));
        iff["body"] = std::move(b);
        iff["orelse"] = json_arrayt{};
        body = std::move(iff);
      }
    }
    json_objectt loop = located("For");
    loop["target"] = rename(json_member(**g, "target"));
    // The first iterable is evaluated in the enclosing scope.
    loop["iter"] = std::next(g) == gens.rend()
                     ? json_member(**g, "iter")
                     : rename(json_member(**g, "iter"));
    json_arrayt b;
    b.push_back(std::move(body));
    loop["body"] = std::move(b);
    loop["orelse"] = json_arrayt{};
    body = std::move(loop);
  }
  json_objectt init = located("Assign");
  {
    json_arrayt targets;
    targets.push_back(name_node(result, "Store"));
    init["targets"] = std::move(targets);
    if(kind == "DictComp")
    {
      json_objectt d = located("Dict");
      d["keys"] = json_arrayt{};
      d["values"] = json_arrayt{};
      init["value"] = std::move(d);
    }
    else if(kind == "SetComp")
    {
      json_objectt call = located("Call");
      call["func"] = name_node("set", "Load");
      call["args"] = json_arrayt{};
      call["keywords"] = json_arrayt{};
      init["value"] = std::move(call);
    }
    else
    {
      json_objectt l = located("List");
      l["elts"] = json_arrayt{};
      json_objectt ctx;
      ctx["_type"] = json_stringt{"Load"};
      l["ctx"] = std::move(ctx);
      init["value"] = std::move(l);
    }
  }
  json_arrayt stmts;
  stmts.push_back(std::move(init));
  stmts.push_back(std::move(body));
  fused_asts.push_back(std::move(stmts));
  const jsont &synth = fused_asts.back();

  // The names are new: no tracked facts; the pre-scans see them.
  {
    std::set<std::string> fresh;
    for(const auto &[n, r] : ren)
      fresh.insert(r);
    fresh.insert(result);
    forget_tracked_values(fresh);
  }
  collect_escaped_mutables(synth);
  collect_empty_list_inferred_types(synth);
  collect_tagged_rebound_names(synth);

  // Converted as statements, before the expression the comprehension is
  // part of (its checks so far stay before them).
  std::vector<codet> saved;
  saved.swap(pending_checks);
  code_blockt block;
  for(const auto &st : as_array(synth))
    block.add(convert_statement(st));
  // In a function, the comprehension's names exist for its extent.
  if(!current_function.empty())
  {
    code_blockt decls;
    auto add_decl = [&](const std::string &base)
    {
      const symbolt *s = symbol_table.lookup(qualify_name(base));
      if(
        s != nullptr && !s->is_static_lifetime && !s->is_parameter &&
        s->type.id() != ID_code && s->type.id() != ID_empty)
        decls.add(code_frontend_declt{s->symbol_expr()});
    };
    for(const auto &[n, r] : ren)
      add_decl(r);
    auto &st = block.statements();
    st.insert(st.begin(), decls.statements().begin(), decls.statements().end());
  }
  for(auto &c : pending_checks)
    saved.push_back(std::move(c));
  pending_checks.swap(saved);
  block.add_source_location() = get_location(expr);
  pending_checks.push_back(std::move(block));
  fused_asts.push_back(name_node(result, "Load"));
  return convert_expression(fused_asts.back());
}
