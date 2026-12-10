/// \file
/// Python to GOTO converter — container-operation choke points.
///
/// P0 of doc/python-frontend-unbounded-containers-plan.md: the
/// bounded lowerings of container operations (dict key lookup,
/// element equality, boxed-dict access) are consolidated here so
/// every call site shares ONE spelling of each step. Before this
/// file, the per-slot key/element comparison was open-coded at
/// ten+ sites and had diverged: the read-side copies (get,
/// subscript read, In/NotIn) compared string keys by CONTENT via
/// the string solver, while the write/mutate-side copies
/// (setdefault, pop, del, subscript write, list index/count/
/// remove) still used raw struct equality — the refined-string
/// DATA POINTER — and falsely refuted any needle built at
/// runtime (loop-concatenated keys, values that crossed a call
/// boundary). PLR §6.4.6 / §6.10.1: dict lookup and sequence
/// membership compare by VALUE.
///
/// P1 re-targets these helpers to cprover_list_*/cprover_dict_*
/// function applications under --python-smt-containers; the
/// call-site contracts stay unchanged.

#include <util/arith_tools.h>
#include <util/bitvector_types.h>
#include <util/expr.h>
#include <util/expr_util.h>
#include <util/floatbv_expr.h>
#include <util/mathematical_expr.h>
#include <util/pointer_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/std_types.h>

#include <goto-programs/goto_instruction_code.h>

#include "python_converter.h"
#include "python_converter_helpers.h"
#include "python_types.h"
#include "python_value_type.h"

#include <limits>

exprt python_convertert::container_slot_equal(
  const exprt &a,
  const exprt &b,
  std::vector<codet> *sink)
{
  // Tagged unions: dispatch on the runtime tag (PLR §3.3). If only
  // one side is boxed, box the other — value_equal requires two
  // python_value operands and compares STR content, FLOAT/BOOL/INT
  // payloads under a tag guard.
  const bool a_pv = is_python_value_type(a.type());
  const bool b_pv = is_python_value_type(b.type());
  // A tagged value and a list or tuple: a list (tuple) of the same
  // elements, read through the list slot (box_tuple) -- boxing the list
  // to compare it would allocate a copy at each comparison.
  if(a_pv != b_pv)
  {
    const exprt &v = a_pv ? a : b;
    const exprt &c = a_pv ? b : a;
    if(is_python_list_type(c.type()) || is_python_tuple_type(c.type()))
    {
      const bool list = is_python_list_type(c.type());
      const exprt seq = list ? c : tuple_as_list(c);
      if(seq.is_not_nil())
        return and_exprt{
          python_value_is(
            v, list ? python_type_tagt::LIST : python_type_tagt::TUPLE),
          container_slot_equal(python_value_list(v), seq, sink)};
    }
    // A typed number or str: by the tagged value's tag, then its payload.
    exprt scalar = typed_scalar_equal_tagged(c, v);
    if(scalar.is_not_nil())
      return scalar;
  }
  if(a_pv || b_pv)
    return value_equal(a_pv ? a : wrap_value(a), b_pv ? b : wrap_value(b));

  // Strings: CONTENT equality via the string solver. Raw struct
  // equality compares the data pointer of the refined-string view
  // (or the raw handle bits on the native backend) and wrongly
  // refutes equal content with distinct storage.
  if(is_python_string_type(a.type()) && is_python_string_type(b.type()))
  {
    exprt eq = emit_string_bool_function(
      ID_cprover_string_equal_func,
      a,
      b,
      symbol_table,
      sink != nullptr ? *sink : pending_checks);
    if(eq.type() != bool_typet{})
      eq = typecast_exprt{std::move(eq), bool_typet{}};
    return eq;
  }

  // PLR 6.10.1: lists are equal when their lengths and their elements at
  // each index are; tuples when their elements are; dicts when they hold
  // the same keys with equal values. (Plain equality of the structs also
  // compared the slots of a list beyond its length, and the values of a
  // dict in storage order: a list that had shrunk, inside a tuple or a
  // dict, was unequal to its display.)
  const signedbv_typet i64{64};
  if(is_python_list_type(a.type()) && is_python_list_type(b.type()))
  {
    const auto &ad =
      to_array_type(to_struct_type(a.type()).components()[1].type());
    const auto &bd =
      to_array_type(to_struct_type(b.type()).components()[1].type());
    const member_exprt alen{a, "length", i64};
    const member_exprt blen{b, "length", i64};
    exprt::operandst all{equal_exprt{alen, blen}};
    for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
    {
      const exprt idx = from_integer(i, i64);
      all.push_back(or_exprt{
        binary_relation_exprt{idx, ID_ge, alen},
        list_element_equal(
          index_exprt{member_exprt{a, "data", ad}, idx},
          index_exprt{member_exprt{b, "data", bd}, idx})});
    }
    return conjunction(all);
  }
  if(is_python_tuple_type(a.type()) && is_python_tuple_type(b.type()))
  {
    const auto &ac = to_struct_type(a.type()).components();
    const auto &bc = to_struct_type(b.type()).components();
    if(ac.size() != bc.size())
      return false_exprt{};
    // Tuples of one type whose elements are ints or bools: equal structs.
    bool ints = a.type() == b.type();
    for(const auto &c : ac)
      ints = ints &&
             (c.type().id() == ID_signedbv || c.type().id() == ID_bool ||
              c.type().id() == ID_unsignedbv) &&
             !is_python_string_handle_type(c.type());
    if(ints)
      return equal_exprt{a, b};
    exprt::operandst all;
    for(std::size_t i = 0; i < ac.size(); i++)
      all.push_back(container_slot_equal(
        member_exprt{a, ac[i].get_name(), ac[i].type()},
        member_exprt{b, bc[i].get_name(), bc[i].type()},
        sink));
    return conjunction(all);
  }
  if(is_python_dict_type(a.type()) && is_python_dict_type(b.type()))
  {
    const auto &as = to_struct_type(a.type());
    const auto &bs = to_struct_type(b.type());
    const auto &akt = to_array_type(as.components()[1].type());
    const auto &avt = to_array_type(as.components()[2].type());
    const auto &bkt = to_array_type(bs.components()[1].type());
    const auto &bvt = to_array_type(bs.components()[2].type());
    const member_exprt alen{a, "length", i64};
    const member_exprt blen{b, "length", i64};
    // Every key of a is a key of b with an equal value (the keys of each
    // are distinct, so equal lengths make the converse hold). The value is
    // compared once per key, with b's value at the index of the matching
    // key (comparing it with every value of b built 256 comparisons).
    exprt::operandst all{equal_exprt{alen, blen}};
    for(std::size_t i = 0; i < PYTHON_MAX_DICT_SIZE; i++)
    {
      const exprt iv = from_integer(i, i64);
      const exprt ak =
        python_dict_unbox_key(index_exprt{member_exprt{a, "keys", akt}, iv});
      const exprt av = index_exprt{member_exprt{a, "values", avt}, iv};
      exprt::operandst found;
      exprt at = from_integer(0, i64);
      for(std::size_t j = PYTHON_MAX_DICT_SIZE; j-- > 0;)
      {
        const exprt jv = from_integer(j, i64);
        const exprt bk =
          python_dict_unbox_key(index_exprt{member_exprt{b, "keys", bkt}, jv});
        const exprt match = and_exprt{
          binary_relation_exprt{jv, ID_lt, blen}, list_element_equal(ak, bk)};
        found.push_back(match);
        at = if_exprt{match, jv, at};
      }
      // b's value for the key, read once into a temporary (the comparison
      // reads it at each of its elements).
      static unsigned dict_eq_ctr = 0;
      const std::string tn = "__dict_eq_v" + std::to_string(dict_eq_ctr++);
      const irep_idt tid{qualify_name(tn)};
      if(symbol_table.lookup(tid) == nullptr)
      {
        symbolt ts{tid, bvt.element_type(), "python"};
        ts.base_name = tn;
        ts.is_lvalue = true;
        ts.is_state_var = true;
        ts.is_static_lifetime = current_function.empty();
        symbol_table.add(ts);
      }
      const symbol_exprt bv = symbol_table.lookup_ref(tid).symbol_expr();
      (sink != nullptr ? *sink : pending_checks)
        .push_back(code_frontend_assignt{
          bv, index_exprt{member_exprt{b, "values", bvt}, at}});
      all.push_back(or_exprt{
        binary_relation_exprt{iv, ID_ge, alen},
        and_exprt{disjunction(found), list_element_equal(av, bv)}});
    }
    return conjunction(all);
  }
  // Containers of different kinds are unequal (a list and a tuple, say).
  auto container = [](const typet &t)
  {
    return is_python_list_type(t) || is_python_tuple_type(t) ||
           is_python_dict_type(t) || is_python_set_type(t);
  };
  if(
    (container(a.type()) || container(b.type())) &&
    !(is_python_set_type(a.type()) && is_python_set_type(b.type())))
    return false_exprt{};

  // PLR 6.10.1: numbers of different types compare by their exact values
  // (1 == 1.0 is True, 1 == 1.5 is False): casting the float to the int's
  // type truncated it.
  auto number = [](const typet &t)
  {
    return t.id() == ID_signedbv || t.id() == ID_unsignedbv ||
           t.id() == ID_integer || t.id() == ID_floatbv || t.id() == ID_bool;
  };
  if(
    a.type() != b.type() && number(a.type()) && number(b.type()) &&
    !is_python_string_handle_type(a.type()) &&
    !is_python_string_handle_type(b.type()))
  {
    const exprt ai = a.type().id() == ID_bool
                       ? exprt{typecast_exprt{a, python_int_type()}}
                       : a;
    const exprt bi = b.type().id() == ID_bool
                       ? exprt{typecast_exprt{b, python_int_type()}}
                       : b;
    if(auto e = python_order_equal(ai, bi))
      return *e;
  }
  // A str and a number are unequal (a cast of one to the other's type
  // compared representations).
  auto stringy = [](const typet &t)
  { return is_python_string_type(t) || is_python_string_handle_type(t); };
  if(
    (stringy(a.type()) && number(b.type()) && !stringy(b.type())) ||
    (stringy(b.type()) && number(a.type()) && !stringy(a.type())))
    return false_exprt{};
  // Scalars / identical layouts: plain equality, with a
  // value-preserving cast when the scalar types differ.
  exprt rhs = b;
  if(a.type() != rhs.type())
    rhs = safe_typecast(rhs, a.type());
  if(a.type().id() == ID_floatbv)
    return ieee_float_equal_exprt{a, rhs};
  return equal_exprt{a, rhs};
}

exprt python_convertert::list_element_equal(const exprt &a, const exprt &b)
{
  const exprt as =
    is_python_string_handle_type(a.type()) ? string_handle_to_string(a) : a;
  const exprt bs =
    is_python_string_handle_type(b.type()) ? string_handle_to_string(b) : b;
  return container_slot_equal(as, bs);
}

exprt python_convertert::set_of_elements(
  const std::vector<exprt> &elems,
  const std::vector<std::optional<std::string>> &keys,
  const source_locationt &loc)
{
  PRECONDITION(elems.size() == keys.size());
  if(
    elems.empty() ||
    (!python_smt_containers_flag() && elems.size() > PYTHON_MAX_LIST_LENGTH))
    return nil_exprt{};

  // A common element type: the elements' own type when they agree, else a
  // python_value boxing each scalar.
  auto scalar = [](const typet &t)
  {
    return t.id() == ID_signedbv || t.id() == ID_unsignedbv ||
           t.id() == ID_floatbv || t.id() == ID_bool ||
           is_python_string_type(t) || is_python_value_type(t);
  };
  bool same_type = true;
  for(const exprt &e : elems)
  {
    if(!scalar(e.type()))
      return nil_exprt{};
    if(e.type() != elems.front().type())
      same_type = false;
  }
  const typet elem_t =
    same_type ? elems.front().type() : typet{python_value_type()};
  const struct_typet list_t = python_list_type(elem_t);
  const array_typet &data_t = to_array_type(list_t.components()[1].type());
  const typet &stored_t = data_t.element_type();

  static unsigned set_ctr = 0;
  auto fresh = [&](const std::string &prefix, const typet &t)
  {
    const irep_idt id{qualify_name(prefix + std::to_string(set_ctr++))};
    symbolt s{id, t, "python"};
    s.base_name = id2string(id);
    s.is_lvalue = true;
    s.is_state_var = true;
    s.is_static_lifetime = current_function.empty();
    symbol_table.add(s);
    return symbol_table.lookup_ref(id).symbol_expr();
  };

  // Evaluate each element once: it is both stored and compared.
  std::vector<exprt> stored;
  for(const exprt &e : elems)
  {
    exprt s = same_type ? e : wrap_value(e);
    s = coerce_element(s, stored_t);
    if(!s.is_constant() && s.id() != ID_symbol)
    {
      const symbol_exprt t = fresh("__set_elem_", s.type());
      pending_checks.push_back(code_frontend_assignt{t, std::move(s)});
      s = t;
    }
    stored.push_back(std::move(s));
  }

  const symbol_exprt result = fresh("__set_of_", list_t);
  pending_checks.push_back(
    code_frontend_assignt{result, side_effect_expr_nondett{list_t, loc}});
  const signedbv_typet i64{64};
  const member_exprt length{result, "length", i64};
  const member_exprt data{result, "data", data_t};
  pending_checks.push_back(code_frontend_assignt{length, from_integer(0, i64)});

  for(std::size_t i = 0; i < stored.size(); ++i)
  {
    // Keep the element unless an earlier element equals it.
    exprt::operandst distinct;
    bool duplicate = false;
    for(std::size_t j = 0; j < i && !duplicate; ++j)
    {
      if(keys[i].has_value() && keys[j].has_value())
        duplicate = *keys[i] == *keys[j];
      else
        distinct.push_back(not_exprt{list_element_equal(stored[j], stored[i])});
    }
    if(duplicate)
      continue;
    code_blockt add;
    add.add(code_frontend_assignt{index_exprt{data, length}, stored[i]});
    add.add(
      code_frontend_assignt{length, plus_exprt{length, from_integer(1, i64)}});
    if(distinct.empty())
      pending_checks.push_back(std::move(add));
    else
      pending_checks.push_back(
        code_ifthenelset{conjunction(std::move(distinct)), std::move(add)});
  }

  mark_set_temporary(result);
  // CPython orders a set by the hashes of its elements: any order.
  set_list_bound(result, stored.size());
  permute_list_set(result, loc);
  return result;
}

exprt python_convertert::set_of_list(
  const exprt &list,
  const source_locationt &loc)
{
  PRECONDITION(is_python_list_type(list.type()));
  const auto &list_st = to_struct_type(list.type());
  const auto &data_type = to_array_type(list_st.components()[1].type());
  const signedbv_typet i64{64};

  static unsigned set_ctr = 0;
  auto fresh = [&](const std::string &prefix, const typet &t)
  {
    const irep_idt id{qualify_name(prefix + std::to_string(set_ctr++))};
    symbolt s{id, t, "python"};
    s.base_name = id2string(id);
    s.is_lvalue = true;
    s.is_state_var = true;
    s.is_static_lifetime = current_function.empty();
    symbol_table.add(s);
    return symbol_table.lookup_ref(id).symbol_expr();
  };

  // The source is read many times: evaluate it once.
  exprt src = list;
  if(src.id() != ID_symbol)
  {
    const symbol_exprt t = fresh("__set_src_", list.type());
    pending_checks.push_back(code_frontend_assignt{t, list});
    src = t;
  }
  const member_exprt src_data{src, "data", data_type};
  const member_exprt src_len{src, "length", i64};
  // Only the first PYTHON_MAX_LIST_LENGTH elements are scanned.
  emit_scan_bound_guard(src_len, loc, -1);

  const symbol_exprt tmp = fresh("__set_", list.type());
  const member_exprt dst_data{tmp, "data", data_type};
  const member_exprt dst_len{tmp, "length", i64};
  pending_checks.push_back(
    code_frontend_assignt{dst_len, from_integer(0, i64)});

  // Add each element not equal to one already added.
  for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; i++)
  {
    const exprt idx = from_integer(i, i64);
    const exprt elem = index_exprt{src_data, idx};
    const symbol_exprt found = fresh("__set_found_", bool_typet{});
    pending_checks.push_back(code_frontend_assignt{found, false_exprt{}});
    for(std::size_t j = 0; j < i; j++)
    {
      const exprt jdx = from_integer(j, i64);
      const exprt j_in_result = binary_relation_exprt{jdx, ID_lt, dst_len};
      const exprt match = list_element_equal(index_exprt{dst_data, jdx}, elem);
      pending_checks.push_back(code_ifthenelset{
        and_exprt{j_in_result, match},
        code_frontend_assignt{found, true_exprt{}}});
    }
    code_blockt add_block;
    add_block.add(code_frontend_assignt{index_exprt{dst_data, dst_len}, elem});
    add_block.add(code_frontend_assignt{
      dst_len, plus_exprt{dst_len, from_integer(1, i64)}});
    pending_checks.push_back(code_ifthenelset{
      and_exprt{binary_relation_exprt{idx, ID_lt, src_len}, not_exprt{found}},
      std::move(add_block)});
  }

  // PLR §3.2: equality treats the result as a multiset.
  mark_set_temporary(tmp);
  // CPython orders a set by the hashes of its elements: any order.
  // The result is no longer than a list display it is made of.
  std::size_t max_length = std::numeric_limits<std::size_t>::max();
  mp_integer list_length;
  if(
    list.id() == ID_struct && !list.operands().empty() &&
    list.operands()[0].is_constant() &&
    !to_integer(to_constant_expr(list.operands()[0]), list_length))
    max_length = numeric_cast_v<std::size_t>(list_length);
  if(max_length != std::numeric_limits<std::size_t>::max())
    set_list_bound(tmp, max_length);
  permute_list_set(tmp, loc);
  return tmp;
}

exprt python_convertert::dict_slot_match(
  const exprt &keys_array,
  const exprt &length,
  std::size_t i,
  const exprt &key_probe,
  std::vector<codet> *sink)
{
  // P2 fail-closed scan bound, emitted ONCE per scan (at slot 0):
  // under --python-smt-containers the dict's arrays are infinite, but
  // every key lookup visits only the first PYTHON_MAX_DICT_SIZE slots
  // — a longer dict must be reported (python-model-bound) and cut,
  // never silently mis-looked-up (PLR §6.4.6: lookup is total over
  // the dict's keys). Placing the guard in the ONE lookup step every
  // routed scan shares covers get/setdefault/pop/del/subscript/
  // membership/update in one edit.
  if(i == 0)
  {
    emit_scan_bound_guard(
      length,
      source_locationt{},
      static_cast<long>(PYTHON_MAX_DICT_SIZE),
      sink);
  }
  const exprt idx = from_integer(i, signedbv_typet{64});
  const exprt in_range = binary_relation_exprt{idx, ID_lt, length};
  exprt key_at = python_dict_unbox_key(index_exprt{keys_array, idx});
  exprt probe = python_dict_unbox_key(key_probe);
  return and_exprt{in_range, container_slot_equal(key_at, probe, sink)};
}

/// SPIKE structure-of-arrays provenance recorder: at a single-Name
/// binding, remember (a) `resp = f()` where f returns a TypedDict
/// (var -> TD name), and (b) `apps = resp['field']` where resp's TD
/// declares field as List[TD-SoA-eligible] (var -> element TD). The
/// comprehension-iterable hook derefs such a variable's pv box to
/// the SoA type. Reassignment to any other shape CLEARS the entries
/// (stale provenance would re-type a rebound variable).
void python_convertert::record_soa_provenance(
  const irep_idt &target_id,
  const jsont &value)
{
  var_typeddict.erase(target_id);
  var_soa_elem.erase(target_id);
  name_list_ast.erase(target_id);
  if(is_node_type(value, "List"))
    name_list_ast[target_id] = &value;
  if(!python_smt_containers_flag())
    return;
  if(is_node_type(value, "Call"))
  {
    const jsont &fn = json_member(value, "func");
    if(is_node_type(fn, "Name"))
    {
      auto it =
        function_return_typeddict.find(json_string(json_member(fn, "id")));
      if(it != function_return_typeddict.end())
        var_typeddict[target_id] = it->second;
    }
    return;
  }
  if(is_node_type(value, "Subscript"))
  {
    const jsont &sv = json_member(value, "value");
    const jsont &sl = json_member(value, "slice");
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
            var_soa_elem[target_id] = fe->second;
        }
      }
    }
  }
}

exprt python_convertert::td_field_read_memo(
  const jsont &subscript_node,
  const typet &soa_type)
{
  const jsont &sv = json_member(subscript_node, "value");
  const jsont &sl = json_member(subscript_node, "slice");
  if(
    !is_node_type(sv, "Name") || !is_node_type(sl, "Constant") ||
    !json_member(sl, "value").is_string())
    return nil_exprt{};
  const std::string key = qualify_name(json_string(json_member(sv, "id"))) +
                          "." + json_member(sl, "value").value;
  auto it = td_field_read_cache.find(key);
  if(it != td_field_read_cache.end())
    return it->second;
  exprt read = convert_expression(subscript_node);
  if(read.is_nil() || !is_python_value_type(read.type()))
    return nil_exprt{};
  // Materialise the DEREFERENCED SoA value ONCE (a whole-struct
  // copy, like any dict-struct assignment). The pointer travelled
  // through the dict's INFINITE values array, where value-set
  // precision cannot resolve it uniquely -- two derefs of the
  // SYNTACTICALLY IDENTICAL expression produced fresh failure
  // objects, so even len(resp['f']) == len(resp['f']) was
  // unprovable. One copy shared by every read makes them equal by
  // construction. SOUND for the READ-ONLY consumers wired to this
  // memo (comprehension iterables, len); the cache is cleared on
  // dict stores. In-place MUTATION of the field through other paths
  // (resp['f'].append) must not use the memo -- those paths do not.
  dereference_exprt soa_obj{
    typecast_exprt{python_value_class_ptr(read), pointer_typet{soa_type, 64}}};
  static unsigned tdr_ctr = 0;
  const std::string tn = "__td_soa_" + std::to_string(tdr_ctr++);
  const irep_idt tid{qualify_name(tn)};
  if(symbol_table.lookup(tid) == nullptr)
  {
    symbolt ts{tid, soa_type, "python"};
    ts.base_name = tn;
    ts.is_lvalue = true;
    ts.is_state_var = true;
    ts.is_static_lifetime = current_function.empty();
    symbol_table.add(ts);
  }
  symbol_exprt tsym = symbol_table.lookup_ref(tid).symbol_expr();
  pending_checks.push_back(code_frontend_assignt{tsym, std::move(soa_obj)});
  // The copy's length inherits the representation invariant.
  pending_checks.push_back(code_assumet{binary_relation_exprt{
    member_exprt{tsym, "length", signedbv_typet{64}},
    ID_ge,
    from_integer(0, signedbv_typet{64})}});
  td_field_read_cache.emplace(key, tsym);
  return tsym;
}

/// Memoized SoA materialisation for a NAME bound to a boxed SoA
/// value (`apps = resp['f']`): every consumer (comprehension
/// iterable, len) must read ONE dereferenced copy -- independent
/// derefs of even the same pv expression yield unrelated failure
/// objects through the infinite-array value set (see
/// td_field_read_memo).
exprt python_convertert::soa_value_of_name(
  const irep_idt &name_id,
  const typet &soa_type)
{
  const std::string key = "name:" + id2string(name_id);
  auto it = td_field_read_cache.find(key);
  if(it != td_field_read_cache.end())
    return it->second;
  const symbolt *vs = symbol_table.lookup(name_id);
  if(vs == nullptr || !is_python_value_type(vs->type))
    return nil_exprt{};
  dereference_exprt soa_obj{typecast_exprt{
    python_value_class_ptr(vs->symbol_expr()), pointer_typet{soa_type, 64}}};
  static unsigned soan_ctr = 0;
  const std::string tn = "__soa_of_" + std::to_string(soan_ctr++);
  const irep_idt tid{qualify_name(tn)};
  if(symbol_table.lookup(tid) == nullptr)
  {
    symbolt ts{tid, soa_type, "python"};
    ts.base_name = tn;
    ts.is_lvalue = true;
    ts.is_state_var = true;
    ts.is_static_lifetime = current_function.empty();
    symbol_table.add(ts);
  }
  symbol_exprt tsym = symbol_table.lookup_ref(tid).symbol_expr();
  pending_checks.push_back(code_frontend_assignt{tsym, std::move(soa_obj)});
  pending_checks.push_back(code_assumet{binary_relation_exprt{
    member_exprt{tsym, "length", signedbv_typet{64}},
    ID_ge,
    from_integer(0, signedbv_typet{64})}});
  // Nested list fields: every row's inner length is non-negative
  // (representation invariant of the per-field matrix, mirroring
  // the whole-list assume above).
  soa_assume_nested_lens(tsym);
  td_field_read_cache.emplace(key, tsym);
  return tsym;
}

/// For each `<f>_len` component of an SoA value, assume
/// `forall r in [0, length): 0 <= f_len[r]`. Emitted as a
/// STATEMENT into the caller's block (the witness-assume rule:
/// it reads current state).
void python_convertert::soa_assume_nested_lens(const exprt &soa_val)
{
  const auto &st = to_struct_type(soa_val.type());
  const typet len_t = signedbv_typet{64};
  for(const auto &c : st.components())
  {
    const std::string cn = id2string(c.get_name());
    if(cn.size() <= 4 || cn.substr(cn.size() - 4) != "_len")
      continue;
    static unsigned nl_ctr = 0;
    const std::string qn = "__soa_nl_" + std::to_string(nl_ctr++);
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
    const symbol_exprt r = symbol_table.lookup_ref(qid).symbol_expr();
    member_exprt lens{soa_val, cn, c.type()};
    exprt body = binary_relation_exprt{
      from_integer(0, len_t), ID_le, index_exprt{lens, r}};
    pending_checks.push_back(code_assumet{forall_in_range(
      r, member_exprt{soa_val, "length", len_t}, std::move(body))});
  }
}

exprt python_convertert::build_dict_value_user_eq(
  std::vector<std::pair<exprt, exprt>> pairs,
  const std::string &key_cls,
  const source_locationt &loc)
{
  // Heterogeneous values wrap; keys keep the class struct type.
  const typet key_t = pairs.front().first.type();
  typet val_t = pairs.front().second.type();
  for(std::size_t i = 1; i < pairs.size(); i++)
    if(pairs[i].second.type() != val_t)
    {
      val_t = python_value_type();
      break;
    }
  struct_typet dict_t = python_dict_type(key_t, val_t);
  const auto &keys_at = to_array_type(dict_t.components()[1].type());
  const auto &vals_at = to_array_type(dict_t.components()[2].type());
  static unsigned ue_ctr = 0;
  const std::string dn = "__ue_dict_" + std::to_string(ue_ctr++);
  const irep_idt did{qualify_name(dn)};
  if(symbol_table.lookup(did) == nullptr)
  {
    symbolt ds{did, dict_t, "python"};
    ds.base_name = dn;
    ds.is_lvalue = true;
    ds.is_state_var = true;
    ds.is_static_lifetime = current_function.empty();
    symbol_table.add(ds);
  }
  symbol_exprt d = symbol_table.lookup_ref(did).symbol_expr();
  pending_checks.push_back(code_frontend_assignt{d, safe_zero(dict_t)});
  member_exprt dlen{d, "length", signedbv_typet{64}};
  member_exprt dkeys{d, "keys", keys_at};
  member_exprt dvals{d, "values", vals_at};
  const std::size_t n = pairs.size();
  for(std::size_t i = 0; i < n; i++)
  {
    exprt k = pairs[i].first;
    exprt v = pairs[i].second;
    if(v.type() != vals_at.element_type())
      v = is_python_value_type(vals_at.element_type())
            ? wrap_value(v)
            : coerce_element(v, vals_at.element_type());
    // Materialise the probe key once (it is both compared and
    // possibly stored).
    static unsigned uek_ctr = 0;
    const std::string kn = "__ue_key_" + std::to_string(uek_ctr++);
    const irep_idt kid{qualify_name(kn)};
    if(symbol_table.lookup(kid) == nullptr)
    {
      symbolt ks{kid, key_t, "python"};
      ks.base_name = kn;
      ks.is_lvalue = true;
      ks.is_state_var = true;
      ks.is_static_lifetime = current_function.empty();
      symbol_table.add(ks);
    }
    symbol_exprt ksym = symbol_table.lookup_ref(kid).symbol_expr();
    pending_checks.push_back(code_frontend_assignt{ksym, k});
    // found flag
    static unsigned uef_ctr = 0;
    const std::string fn2 = "__ue_fnd_" + std::to_string(uef_ctr++);
    const irep_idt fid{qualify_name(fn2)};
    if(symbol_table.lookup(fid) == nullptr)
    {
      symbolt fs{fid, bool_typet{}, "python"};
      fs.base_name = fn2;
      fs.is_lvalue = true;
      fs.is_state_var = true;
      fs.is_static_lifetime = current_function.empty();
      symbol_table.add(fs);
    }
    symbol_exprt fnd = symbol_table.lookup_ref(fid).symbol_expr();
    pending_checks.push_back(code_frontend_assignt{fnd, false_exprt{}});
    // Per-slot __eq__ scan over slots that can be occupied at this
    // point (< i). CPython invocation-count/order under hashing is
    // unspecified; the store dedup uses only the RESULTS. The probe
    // is a FRESH object display element only when it is a
    // constructor call; the materialised copy is fresh here by
    // construction of the display/comprehension enumeration, so the
    // identity disjunct is off.
    for(std::size_t s2 = 0; s2 < i; s2++)
    {
      const exprt idx = from_integer(s2, signedbv_typet{64});
      exprt in_range = binary_relation_exprt{idx, ID_lt, dlen};
      std::vector<codet> eq_stmts;
      exprt m = emit_user_eq_match(
        key_cls, index_exprt{dkeys, idx}, ksym, true, eq_stmts, loc);
      if(m.is_nil())
        return safe_zero(dict_t); // no __eq__ symbol: bail safe
      // The call must only run for occupied slots (its own body may
      // have obligations): guard the WHOLE per-slot block.
      code_blockt slotb;
      for(auto &st : eq_stmts)
        slotb.add(std::move(st));
      code_blockt upd;
      upd.add(code_frontend_assignt{index_exprt{dvals, idx}, v});
      upd.add(code_frontend_assignt{fnd, true_exprt{}});
      slotb.add(code_ifthenelset{and_exprt{not_exprt{fnd}, m}, std::move(upd)});
      pending_checks.push_back(
        code_ifthenelset{std::move(in_range), std::move(slotb)});
    }
    code_blockt app;
    app.add(code_frontend_assignt{index_exprt{dkeys, dlen}, ksym});
    app.add(code_frontend_assignt{index_exprt{dvals, dlen}, v});
    app.add(code_frontend_assignt{
      dlen, plus_exprt{dlen, from_integer(1, signedbv_typet{64})}});
    pending_checks.push_back(code_ifthenelset{not_exprt{fnd}, std::move(app)});
  }
  return std::move(d);
}

std::string python_convertert::receiver_name_of_def(const jsont &funcdef) const
{
  // @staticmethod has NO receiver.
  const jsont &decos = json_member(funcdef, "decorator_list");
  if(decos.is_array())
    for(const auto &d : as_array(decos))
    {
      if(
        is_node_type(d, "Name") &&
        json_string(json_member(d, "id")) == "staticmethod")
        return std::string{};
    }
  const jsont &args = json_member(funcdef, "args");
  const jsont &pos = json_member(args, "args");
  if(!pos.is_array() || as_array(pos).empty())
    return std::string{};
  return json_string(json_member(*as_array(pos).begin(), "arg"));
}

std::string python_convertert::class_name_of_type(const typet &t) const
{
  std::string tag;
  if(t.id() == ID_struct)
    tag = id2string(to_struct_type(t).get_tag());
  else if(t.id() == ID_struct_tag)
    tag = id2string(to_struct_tag_type(t).get_identifier());
  if(tag.rfind("tag-", 0) == 0)
    tag = tag.substr(4);
  if(tag.rfind("python_class_", 0) == 0)
    return tag.substr(13);
  return std::string{};
}

bool python_convertert::class_defines_eq(const std::string &cls)
{
  return class_mro_defines(cls, "__eq__");
}

bool python_convertert::class_defines_hash(const std::string &cls)
{
  return class_mro_defines(cls, "__hash__");
}

exprt python_convertert::emit_user_eq_match(
  const std::string &cls,
  const exprt &stored,
  const exprt &probe,
  bool probe_is_fresh_object,
  std::vector<codet> &sink,
  const source_locationt &loc)
{
  const symbolt *eq_sym = nullptr;
  for(const std::string &cand :
      {"python::" + cls + "::__eq__",
       "python::python_class_" + cls + "::__eq__"})
  {
    eq_sym = symbol_table.lookup(irep_idt{cand});
    if(eq_sym != nullptr)
      break;
  }
  if(eq_sym == nullptr || eq_sym->type.id() != ID_code)
    return nil_exprt{};
  const code_typet &ct = to_code_type(eq_sym->type);
  // ALWAYS materialise the stored key into a temp and pass its
  // address: a pointer INTO an infinite-array element (address_of
  // keys[i]) has no representable offset in the pointer encoding
  // (pointer_logic abort). A copy suffices for __eq__'s READS;
  // an __eq__ that mutates self is pathological and its effect on
  // the stored key is not modeled (documented).
  exprt self_arg = stored;
  {
    static unsigned eqs_ctr = 0;
    const std::string sn = "__eq_self_" + std::to_string(eqs_ctr++);
    const irep_idt sid{qualify_name(sn)};
    if(symbol_table.lookup(sid) == nullptr)
    {
      symbolt ss{sid, self_arg.type(), "python"};
      ss.base_name = sn;
      ss.is_lvalue = true;
      ss.is_state_var = true;
      ss.is_static_lifetime = current_function.empty();
      symbol_table.add(ss);
    }
    symbol_exprt ssym = symbol_table.lookup_ref(sid).symbol_expr();
    sink.push_back(code_frontend_assignt{ssym, self_arg});
    self_arg = ssym;
  }
  exprt::operandst eq_args{address_of_exprt{self_arg}, probe};
  coerce_call_args(eq_sym->type, eq_args);
  // Materialise the call result (calls cannot sit in expressions).
  static unsigned eqr_ctr = 0;
  const std::string rn = "__eq_res_" + std::to_string(eqr_ctr++);
  const irep_idt rid{qualify_name(rn)};
  const typet rt = ct.return_type().id() == ID_empty ? typet{python_int_type()}
                                                     : ct.return_type();
  if(symbol_table.lookup(rid) == nullptr)
  {
    symbolt rs{rid, rt, "python"};
    rs.base_name = rn;
    rs.is_lvalue = true;
    rs.is_state_var = true;
    rs.is_static_lifetime = current_function.empty();
    symbol_table.add(rs);
  }
  symbol_exprt rsym = symbol_table.lookup_ref(rid).symbol_expr();
  code_function_callt call{
    rsym,
    eq_sym->symbol_expr(),
    code_function_callt::argumentst{eq_args.begin(), eq_args.end()}};
  call.add_source_location() = loc;
  sink.push_back(std::move(call));
  exprt match = python_truthiness(rsym);
  if(match.type() != bool_typet{})
    match = typecast_exprt{std::move(match), bool_typet{}};
  // CPython's identity short-circuit (`stored is probe or eq`): with
  // BY-VALUE key storage object identity is unrepresentable, so a
  // probe that could alias a stored key contributes a sound NONDET
  // disjunct (both outcomes explored). A FRESH object (a constructor
  // call at the probe site) can alias nothing.
  if(!probe_is_fresh_object)
  {
    static unsigned eqi_ctr = 0;
    const std::string in_ = "__eq_id_" + std::to_string(eqi_ctr++);
    const irep_idt iid{qualify_name(in_)};
    if(symbol_table.lookup(iid) == nullptr)
    {
      symbolt is_{iid, bool_typet{}, "python"};
      is_.base_name = in_;
      is_.is_lvalue = true;
      is_.is_state_var = true;
      is_.is_static_lifetime = current_function.empty();
      symbol_table.add(is_);
    }
    symbol_exprt isym = symbol_table.lookup_ref(iid).symbol_expr();
    sink.push_back(
      code_frontend_assignt{isym, side_effect_expr_nondett{bool_typet{}, loc}});
    match = or_exprt{std::move(match), isym};
  }
  return match;
}

bool python_convertert::python_eq_is_structural(
  const typet &t,
  bool tagged_compared) const
{
  if(tagged_compared && is_python_value_type(t))
    return true;
  const irep_idt &tid = t.id();
  if(
    tid == ID_signedbv || tid == ID_unsignedbv || tid == ID_integer ||
    tid == ID_floatbv || tid == ID_bool || tid == ID_string)
    return true;
  if(is_python_string_type(t) || is_python_string_handle_type(t))
    return true;
  // --python-ref-instances identity keys: a pointer to a class
  // instance IS the object's identity token -- bit equality is
  // exactly Python's `is`, which IS the key equality for
  // default-equality classes (PLR 6.10.1).
  if(
    t.id() == ID_pointer &&
    !class_name_of_type(to_pointer_type(t).base_type()).empty())
    return true;
  // Tuples: structural iff every component is.
  if(is_python_tuple_type(t))
  {
    for(const auto &c : to_struct_type(t).components())
      if(!python_eq_is_structural(c.type(), tagged_compared))
        return false;
    return true;
  }
  // Lists: element by element up to the length (container_slot_equal),
  // structural iff the elements are.
  if(is_python_list_type(t))
    return python_eq_is_structural(
      to_array_type(to_struct_type(t).components()[1].type()).element_type(),
      tagged_compared);
  // Class instances (identity / user __eq__), python_value (may hold
  // one), lists/dicts/sets (may contain one; also Python compares
  // them element-wise through the same rules): NOT structural.
  return false;
}

void python_convertert::emit_eq_semantics_guard(
  const source_locationt &loc,
  const std::string &context)
{
  source_locationt aloc = loc;
  aloc.set_property_class("python-model-limitation");
  aloc.set_comment(
    context +
    " equality uses Python object semantics (identity / user __eq__), "
    "which this model compares structurally: rejected (fail-closed)");
  code_assertt guard{false_exprt{}};
  guard.add_source_location() = aloc;
  pending_checks.push_back(std::move(guard));
  code_assumet cut{false_exprt{}};
  cut.add_source_location() = loc;
  pending_checks.push_back(std::move(cut));
}

bool python_convertert::soa_eligible_td(const std::string &td_name) const
{
  auto tdb = class_bases.find(td_name);
  const bool is_td =
    tdb != class_bases.end() &&
    std::find(tdb->second.begin(), tdb->second.end(), "TypedDict") !=
      tdb->second.end();
  if(!is_td)
    return false;
  auto tff = typeddict_class_fields.find(td_name);
  auto tft = typed_dict_field_types.find(td_name);
  if(
    tff == typeddict_class_fields.end() || tff->second.empty() ||
    tft == typed_dict_field_types.end())
    return false;
  for(const auto &f : tff->second)
  {
    auto ft = tft->second.find(f);
    if(ft == tft->second.end())
      return false;
    if(
      ft->second == "str" || ft->second == "int" || ft->second == "bool" ||
      ft->second == "float")
      continue;
    // A list-of-SCALAR field is SoA-eligible as a per-field MATRIX
    // (rows x elements) plus a per-row length array; the recorded
    // element annotation must be a scalar (a nested TypedDict /
    // list-of-list field would re-introduce boxing -- reject, the
    // caller falls back loudly).
    if(ft->second == "list")
    {
      auto fle = typed_dict_field_list_elem.find(td_name);
      if(fle == typed_dict_field_list_elem.end())
        return false;
      auto fe = fle->second.find(f);
      if(fe == fle->second.end())
        return false;
      if(
        fe->second == "int" || fe->second == "str" || fe->second == "bool" ||
        fe->second == "float")
        continue;
      // ONE nesting level of TypedDict: List[InnerTD] where every
      // InnerTD field is a SCALAR flattens to per-nested-field
      // matrices (f_<g>_data[i][j]) + one per-row length f_len[i]
      // (recursive SoA, depth 1 -- deeper nesting or a nested
      // list/dict field still rejects).
      {
        const std::string &etd = fe->second;
        auto etdb = class_bases.find(etd);
        const bool e_is_td =
          etdb != class_bases.end() &&
          std::find(etdb->second.begin(), etdb->second.end(), "TypedDict") !=
            etdb->second.end();
        if(!e_is_td)
          return false;
        auto etff = typeddict_class_fields.find(etd);
        auto etft = typed_dict_field_types.find(etd);
        if(
          etff == typeddict_class_fields.end() || etff->second.empty() ||
          etft == typed_dict_field_types.end())
          return false;
        bool all_scalar = true;
        for(const auto &g : etff->second)
        {
          auto gt = etft->second.find(g);
          if(
            gt == etft->second.end() ||
            (gt->second != "int" && gt->second != "str" &&
             gt->second != "bool" && gt->second != "float"))
          {
            all_scalar = false;
            break;
          }
        }
        if(all_scalar)
          continue;
      }
      return false;
    }
    return false;
  }
  // Optional fields are supported via per-row presence arrays.
  return true;
}

typet python_convertert::soa_list_type(const std::string &td_name)
{
  // Field CATEGORIES come from the same map the TypedDict stub
  // synthesis uses; only known scalar categories qualify (a nested
  // container field would re-introduce boxing -- the caller gates).
  struct_typet::componentst comps;
  comps.push_back(struct_typet::componentt{"length", signedbv_typet{64}});
  const auto &fields = typeddict_class_fields.at(td_name);
  const auto &ftypes = typed_dict_field_types.at(td_name);
  const std::set<std::string> *opt_fields = nullptr;
  {
    auto oit = typeddict_optional_fields.find(td_name);
    if(oit != typeddict_optional_fields.end())
      opt_fields = &oit->second;
  }
  for(const auto &f : fields)
  {
    const std::string &cat = ftypes.at(f);
    typet et;
    if(cat == "str")
      et = python_smt_string_native_flag() ? typet{python_string_handle_type()}
                                           : typet{python_string_type()};
    else if(cat == "int")
      et = python_int_type();
    else if(cat == "bool")
      et = bool_typet{};
    else if(cat == "float")
      et = double_type();
    else if(cat == "list")
    {
      // Per-field MATRIX: rows x elements of the recorded scalar
      // element type, plus a per-row length array. The consuming
      // shapes (len(xs[i]['f']), xs[i]['f'][j]) are intercepted at
      // the subscript/len sites; any OTHER use of the nested list
      // value stays loud (the row-view escape discipline).
      typet elem_t = python_int_type();
      const std::string &ecat = typed_dict_field_list_elem.at(td_name).at(f);
      // Recursive SoA (depth 1): List[InnerTD] flattens to one
      // matrix PER nested scalar field (f_<g>_data) sharing one
      // per-row length (f_len).
      if(ecat != "int" && ecat != "str" && ecat != "bool" && ecat != "float")
      {
        const auto &efields = typeddict_class_fields.at(ecat);
        const auto &etypes = typed_dict_field_types.at(ecat);
        for(const auto &g : efields)
        {
          typet get = python_int_type();
          const std::string &gcat = etypes.at(g);
          if(gcat == "str")
            get = python_smt_string_native_flag()
                    ? typet{python_string_handle_type()}
                    : typet{python_string_type()};
          else if(gcat == "bool")
            get = bool_typet{};
          else if(gcat == "float")
            get = double_type();
          const array_typet ginner{
            get, exprt{infinity_exprt{signedbv_typet{64}}}};
          comps.push_back(struct_typet::componentt{
            f + "_" + g + "_data",
            array_typet{ginner, exprt{infinity_exprt{signedbv_typet{64}}}}});
        }
        comps.push_back(struct_typet::componentt{
          f + "_len",
          array_typet{
            signedbv_typet{64}, exprt{infinity_exprt{signedbv_typet{64}}}}});
        if(opt_fields != nullptr && opt_fields->count(f) > 0)
          comps.push_back(struct_typet::componentt{
            f + "_present",
            array_typet{
              bool_typet{}, exprt{infinity_exprt{signedbv_typet{64}}}}});
        continue;
      }
      if(ecat == "str")
        elem_t = python_smt_string_native_flag()
                   ? typet{python_string_handle_type()}
                   : typet{python_string_type()};
      else if(ecat == "bool")
        elem_t = bool_typet{};
      else if(ecat == "float")
        elem_t = double_type();
      const array_typet inner{
        elem_t, exprt{infinity_exprt{signedbv_typet{64}}}};
      comps.push_back(struct_typet::componentt{
        f + "_data",
        array_typet{inner, exprt{infinity_exprt{signedbv_typet{64}}}}});
      comps.push_back(struct_typet::componentt{
        f + "_len",
        array_typet{
          signedbv_typet{64}, exprt{infinity_exprt{signedbv_typet{64}}}}});
      if(opt_fields != nullptr && opt_fields->count(f) > 0)
        comps.push_back(struct_typet::componentt{
          f + "_present",
          array_typet{
            bool_typet{}, exprt{infinity_exprt{signedbv_typet{64}}}}});
      continue;
    }
    else
      et = python_value_type();
    comps.push_back(struct_typet::componentt{
      f + "_data", array_typet{et, exprt{infinity_exprt{signedbv_typet{64}}}}});
    // PEP 589 requiredness: an OPTIONAL field (NotRequired /
    // total=False) gets a parallel per-row PRESENCE array; reads
    // carry a KeyError obligation guarded by it.
    if(opt_fields != nullptr && opt_fields->count(f) > 0)
      comps.push_back(struct_typet::componentt{
        f + "_present",
        array_typet{bool_typet{}, exprt{infinity_exprt{signedbv_typet{64}}}}});
  }
  struct_typet result{comps};
  result.set_tag("python_soa_list_" + td_name);
  return std::move(result);
}

bool python_convertert::is_soa_list_type(const typet &t) const
{
  return t.id() == ID_struct &&
         id2string(to_struct_type(t).get_tag()).rfind("python_soa_list_", 0) ==
           0;
}

/// Nested list-field length: recognizes `xs[i]['f']` (xs an SoA
/// list, f a list field -> matrix) and the row-view form `r['f']`
/// (r in soa_row_bindings), returning `f_len[<row>]` with the row
/// IndexError obligation. Nil when the shape does not apply.
/// PLR 6.2.7 / stdtypes dict: iterating a dict yields its KEYS in insertion
/// order -- and the dict struct's keys[] array IS insertion-ordered
/// with build-time canonical dedup, so a dict iterable is exactly a
/// list view {length, keys}. Materialized into a temp (member reads
/// of an rvalue struct display don't lower everywhere); the view is
/// a SNAPSHOT, correct for the iteration entry (mutation during
/// iteration raises RuntimeError in CPython -- not modeled, matching
/// the existing for-loop latitude). Nil when not a dict.
exprt python_convertert::dict_keys_view(
  const exprt &dict_val,
  const source_locationt &loc)
{
  if(!is_python_dict_type(dict_val.type()))
    return nil_exprt{};
  const auto &dst = to_struct_type(dict_val.type());
  if(!dst.has_component("keys") || !dst.has_component("length"))
    return nil_exprt{};
  const array_typet &keys_at = to_array_type(dst.get_component("keys").type());
  struct_typet view_t = python_list_type(keys_at.element_type());
  const auto &view_at = to_array_type(view_t.components()[1].type());
  static unsigned dkv_ctr = 0;
  const std::string vn = "__dict_keys_view_" + std::to_string(dkv_ctr++);
  const irep_idt vid{qualify_name(vn)};
  if(symbol_table.lookup(vid) == nullptr)
  {
    symbolt vs{vid, view_t, "python"};
    vs.base_name = vn;
    vs.is_lvalue = true;
    vs.is_state_var = true;
    vs.is_static_lifetime = current_function.empty();
    symbol_table.add(vs);
  }
  symbol_exprt v = symbol_table.lookup_ref(vid).symbol_expr();
  code_frontend_assignt asg_len{
    member_exprt{v, "length", signedbv_typet{64}},
    member_exprt{dict_val, "length", signedbv_typet{64}}};
  asg_len.add_source_location() = loc;
  exprt keys_m = member_exprt{dict_val, "keys", keys_at};
  exprt data_src = std::move(keys_m);
  if(view_at != keys_at)
    data_src = typecast_exprt{std::move(data_src), view_at};
  code_frontend_assignt asg_data{
    member_exprt{v, "data", view_at}, std::move(data_src)};
  asg_data.add_source_location() = loc;
  pending_checks.push_back(std::move(asg_len));
  pending_checks.push_back(std::move(asg_data));
  return std::move(v);
}

/// Witness-core helpers shared by the comprehension witness family
/// (filtered list map, dictcomp, nested map): mint an infinite
/// i64 witness array, and emit the strict-monotonicity assume that
/// gives order + injectivity (PLR: comprehension outputs preserve
/// source order; strictly increasing witnesses also bound out_len
/// by construction).
symbol_exprt python_convertert::mint_witness_array(const std::string &base)
{
  const typet len_t = signedbv_typet{64};
  const array_typet at{len_t, exprt{infinity_exprt{signedbv_typet{64}}}};
  const irep_idt aid{qualify_name(base)};
  if(symbol_table.lookup(aid) == nullptr)
  {
    symbolt as{aid, at, "python"};
    as.base_name = base;
    as.is_lvalue = true;
    as.is_state_var = true;
    as.is_static_lifetime = current_function.empty();
    symbol_table.add(as);
  }
  return symbol_table.lookup_ref(aid).symbol_expr();
}

void python_convertert::assume_strictly_increasing(
  const exprt &w,
  const symbol_exprt &binder,
  const exprt &out_len)
{
  const typet len_t = signedbv_typet{64};
  exprt prev = index_exprt{w, minus_exprt{binder, from_integer(1, len_t)}};
  exprt cur = index_exprt{w, binder};
  pending_checks.push_back(code_assumet{forall_exprt{
    binder,
    implies_exprt{
      and_exprt{
        binary_relation_exprt{from_integer(1, len_t), ID_le, binder},
        binary_relation_exprt{binder, ID_lt, out_len}},
      binary_relation_exprt{std::move(prev), ID_lt, std::move(cur)}}}});
}

exprt python_convertert::try_soa_nested_len(const jsont &sub)
{
  if(!is_node_type(sub, "Subscript"))
    return nil_exprt{};
  const jsont &sl = json_member(sub, "slice");
  if(!is_node_type(sl, "Constant") || !json_member(sl, "value").is_string())
    return nil_exprt{};
  const std::string fld = json_member(sl, "value").value;
  const jsont &base = json_member(sub, "value");
  const typet len_t = signedbv_typet{64};
  // Row-view form: r['f'].
  if(is_node_type(base, "Name"))
  {
    const irep_idt vid{qualify_name(json_string(json_member(base, "id")))};
    auto rb = soa_row_bindings.find(vid);
    if(rb == soa_row_bindings.end())
      return nil_exprt{};
    const auto &ost = to_struct_type(rb->second.type());
    const std::string lcomp = fld + "_len";
    if(!ost.has_component(lcomp))
      return nil_exprt{};
    const symbolt *vs = symbol_table.lookup(vid);
    if(vs == nullptr)
      return nil_exprt{};
    return index_exprt{
      member_exprt{rb->second, lcomp, ost.get_component(lcomp).type()},
      vs->symbol_expr()};
  }
  // Chained form: xs[i]['f'].
  if(
    !is_node_type(base, "Subscript") ||
    !is_node_type(json_member(base, "value"), "Name"))
    return nil_exprt{};
  const irep_idt base_id{
    qualify_name(json_string(json_member(json_member(base, "value"), "id")))};
  const symbolt *base_sym = symbol_table.lookup(base_id);
  if(base_sym == nullptr || !is_soa_list_type(base_sym->type))
    return nil_exprt{};
  const auto &bst = to_struct_type(base_sym->type);
  const std::string lcomp = fld + "_len";
  if(!bst.has_component(lcomp))
    return nil_exprt{};
  exprt idx = convert_expression(json_member(base, "slice"));
  if(idx.is_nil())
    return nil_exprt{};
  if(idx.type() != len_t)
    idx = safe_typecast(std::move(idx), len_t);
  member_exprt blen{base_sym->symbol_expr(), "length", len_t};
  // PLR 6.3.2 (Subscriptions): a negative row index counts
  // from the end.
  if_exprt nidx{
    binary_relation_exprt{idx, ID_lt, from_integer(0, len_t)},
    plus_exprt{idx, blen},
    idx};
  emit_conditional_exception(
    not_exprt{and_exprt{
      binary_relation_exprt{from_integer(0, len_t), ID_le, nidx},
      binary_relation_exprt{nidx, ID_lt, blen}}},
    "IndexError");
  return index_exprt{
    member_exprt{
      base_sym->symbol_expr(), lcomp, bst.get_component(lcomp).type()},
    std::move(nidx)};
}

exprt python_convertert::soa_field_data(
  const exprt &soa_value,
  const std::string &field)
{
  const auto &st = to_struct_type(soa_value.type());
  const std::string comp = field + "_data";
  if(!st.has_component(comp))
    return nil_exprt{};
  return member_exprt{soa_value, comp, st.get_component(comp).type()};
}

typet python_convertert::canonical_str_dict_type() const
{
  return python_dict_type(python_string_type(), python_value_type());
}

dereference_exprt python_convertert::boxed_dict_deref(const exprt &boxed) const
{
  return dereference_exprt{typecast_exprt{
    python_value_class_ptr(boxed),
    pointer_typet{canonical_str_dict_type(), 64}}};
}

exprt python_convertert::build_list_data(
  exprt::operandst elements,
  const array_typet &data_array) const
{
  const typet &slot_type = data_array.element_type();
  if(python_smt_containers_flag())
  {
    exprt data = array_of_exprt{safe_zero(slot_type), data_array};
    for(std::size_t i = 0; i < elements.size(); i++)
    {
      data = with_exprt{
        std::move(data),
        from_integer(i, signedbv_typet{64}),
        std::move(elements[i])};
    }
    return data;
  }
  // Pad/trim to the array type's OWN declared size (a literal larger
  // than PYTHON_MAX_LIST_LENGTH gets a grown array type — e.g.
  // stdlib __all__ lists; see convert_list).
  std::size_t cap = PYTHON_MAX_LIST_LENGTH;
  mp_integer size_val;
  if(
    data_array.size().is_constant() &&
    !to_integer(to_constant_expr(data_array.size()), size_val))
    cap = static_cast<std::size_t>(size_val.to_ulong());
  while(elements.size() < cap)
    elements.push_back(safe_zero(slot_type));
  if(elements.size() > cap)
    elements.resize(cap);
  return array_exprt{std::move(elements), data_array};
}

exprt python_convertert::build_list_data(
  exprt::operandst elements,
  const typet &element_type) const
{
  const typet list_type = python_list_type(element_type);
  // python_list_type may rewrite the element type (str -> handle on
  // the native string backend); honor the SLOT type it chose.
  const auto &data_array =
    to_array_type(to_struct_type(list_type).components()[1].type());
  const typet &slot_type = data_array.element_type();

  (void)slot_type;
  return build_list_data(std::move(elements), data_array);
}

exprt python_convertert::build_list_value(
  exprt::operandst elements,
  const typet &element_type) const
{
  const std::size_t n = elements.size();
  const typet list_type = python_list_type(element_type);
  exprt data = build_list_data(std::move(elements), element_type);
  return struct_exprt{
    {from_integer(n, signedbv_typet{64}), std::move(data)}, list_type};
}

std::optional<exprt>
python_convertert::list_literal_element(const exprt &data, std::size_t i) const
{
  if(data.id() == ID_array)
  {
    if(i < data.operands().size())
      return data.operands()[i];
    return {};
  }
  // Store chain: newest store wins — walk outside-in.
  const exprt *e = &data;
  while(e->id() == ID_with)
  {
    const auto &w = to_with_expr(*e);
    // with_exprt supports multi-update (where/value pairs); ours are
    // built pairwise, but decode the general form.
    for(std::size_t k = 1; k + 1 < e->operands().size(); k += 2)
    {
      const exprt &where = e->operands()[k];
      mp_integer idx_val;
      if(where.is_constant() && !to_integer(to_constant_expr(where), idx_val))
      {
        if(idx_val == static_cast<long long>(i))
          return e->operands()[k + 1];
      }
      else
        return {}; // symbolic store index — cannot decode statically
    }
    e = &w.old();
  }
  if(e->id() == ID_array_of)
    return to_array_of_expr(*e).what();
  return {};
}

std::optional<std::size_t>
python_convertert::list_literal_data_size(const exprt &data) const
{
  if(data.id() == ID_array)
    return data.operands().size();
  std::size_t max_idx = 0;
  bool any = false;
  const exprt *e = &data;
  while(e->id() == ID_with)
  {
    const auto &w = to_with_expr(*e);
    for(std::size_t k = 1; k + 1 < e->operands().size(); k += 2)
    {
      const exprt &where = e->operands()[k];
      mp_integer idx_val;
      if(!where.is_constant() || to_integer(to_constant_expr(where), idx_val))
        return {};
      const std::size_t iv = static_cast<std::size_t>(idx_val.to_ulong());
      max_idx = std::max(max_idx, iv + 1);
      any = true;
    }
    e = &w.old();
  }
  if(e->id() == ID_array_of)
    return any ? std::optional<std::size_t>{max_idx}
               : std::optional<std::size_t>{0};
  return {};
}

void python_convertert::emit_scan_bound_guard(
  const exprt &length,
  const source_locationt &loc,
  long cap,
  std::vector<codet> *sink)
{
  if(!python_smt_containers_flag())
    return;
  if(cap < 0)
    cap = static_cast<long>(PYTHON_MAX_LIST_LENGTH);
  std::vector<codet> &out = sink != nullptr ? *sink : pending_checks;
  binary_relation_exprt in_bounds{
    length, ID_le, from_integer(cap, length.type())};
  source_locationt aloc = loc;
  aloc.set_property_class("python-model-bound");
  aloc.set_comment(
    "operation scans a bounded prefix (verifier model bound; "
    "--python-smt-containers exact ops: list index/append/len/slice, "
    "dict insertion order/len)");
  code_assertt bound_assert{in_bounds};
  bound_assert.add_source_location() = aloc;
  out.push_back(std::move(bound_assert));
  code_assumet bound_assume{in_bounds};
  bound_assume.add_source_location() = loc;
  out.push_back(std::move(bound_assume));
}

std::optional<exprt::operandst>
python_convertert::list_literal_leading(const exprt &list_value) const
{
  if(list_value.id() != ID_struct || list_value.operands().size() < 2)
    return {};
  const exprt &len = list_value.operands()[0];
  mp_integer len_val;
  if(!len.is_constant() || to_integer(to_constant_expr(len), len_val))
    return {};
  const exprt &data = list_value.operands()[1];
  exprt::operandst out;
  const std::size_t n = static_cast<std::size_t>(len_val.to_ulong());
  for(std::size_t i = 0; i < n; i++)
  {
    auto el = list_literal_element(data, i);
    if(!el.has_value())
      return {};
    out.push_back(std::move(*el));
  }
  return out;
}

std::optional<std::vector<std::pair<exprt, exprt>>>
python_convertert::dict_literal_leading(const exprt &dict_value) const
{
  if(dict_value.id() != ID_struct || dict_value.operands().size() < 3)
    return {};
  const exprt &len = dict_value.operands()[0];
  mp_integer len_val;
  if(!len.is_constant() || to_integer(to_constant_expr(len), len_val))
    return {};
  const exprt &keys = dict_value.operands()[1];
  const exprt &vals = dict_value.operands()[2];
  std::vector<std::pair<exprt, exprt>> out;
  const std::size_t n = static_cast<std::size_t>(len_val.to_ulong());
  for(std::size_t i = 0; i < n; i++)
  {
    auto k = list_literal_element(keys, i);
    auto v = list_literal_element(vals, i);
    if(!k.has_value() || !v.has_value())
      return {};
    out.emplace_back(std::move(*k), std::move(*v));
  }
  return out;
}

exprt python_convertert::dict_key_for_slot(
  const exprt &key_elem,
  const typet &slot_type) const
{
  if(
    is_python_string_handle_type(key_elem.type()) &&
    is_python_string_handle_type(slot_type))
    return key_elem;
  exprt unboxed = python_dict_unbox_key(key_elem);
  if(unboxed.type() != slot_type && slot_type.id() != ID_empty)
  {
    // Value-preserving adaptation for remaining mismatches (e.g. a
    // refined-string key into a python_value slot) — never a raw pun.
    return const_cast<python_convertert *>(this)->coerce_element(
      unboxed, slot_type);
  }
  return unboxed;
}

// --- Closed-form iteration (comprehension-closedform plan, Tier 2+) ---
//
// ONE seam for every construct that consumes "each element of an
// iterable" in a boolean/aggregate position: genexp all()/any(),
// sequence membership, list equality. Each was (or would be) a
// separate bounded scan with a fail-closed python-model-bound guard
// under --python-smt-containers; a quantifier over the index range
// is EXACT at any symbolic length, and empty ranges give the PLR
// vacuous values for free (all([]) is True = vacuous forall,
// any([]) is False = vacuous exists, x in [] is False).

std::optional<python_convertert::iteration_viewt>
python_convertert::make_iteration_view(const exprt &iterable)
{
  if(!python_smt_containers_flag())
    return {};
  exprt cont = iterable;
  // A boxed list (python_value with a LIST payload): read the slot.
  if(is_python_value_type(cont.type()))
  {
    exprt lv = python_value_list(cont);
    if(!is_python_list_type(lv.type()))
      return {};
    cont = std::move(lv);
  }
  if(!is_python_list_type(cont.type()))
    return {};
  const auto &st = to_struct_type(cont.type());
  const auto &data_t = to_array_type(st.components()[1].type());
  iteration_viewt view;
  view.length = member_exprt{cont, "length", signedbv_typet{64}};
  view.data = member_exprt{cont, "data", data_t};
  view.element_type = data_t.element_type();
  return view;
}

symbol_exprt python_convertert::fresh_bound_index(const std::string &stem)
{
  static unsigned bound_ctr = 0;
  const std::string nm = stem + std::to_string(bound_ctr++);
  const irep_idt id{qualify_name(nm)};
  if(symbol_table.lookup(id) == nullptr)
  {
    // Symex L0 renaming requires bound variables to be registered
    // symbols (binder and body rename consistently -- the same route
    // C-frontend quantifiers and the Tier-1 comprehension take).
    symbolt s{id, signedbv_typet{64}, "python"};
    s.base_name = nm;
    s.is_lvalue = true;
    s.is_state_var = true;
    s.is_static_lifetime = current_function.empty();
    symbol_table.add(s);
  }
  return symbol_table.lookup_ref(id).symbol_expr();
}

exprt python_convertert::forall_in_range(
  const symbol_exprt &j,
  const exprt &length,
  exprt pred)
{
  const exprt lo = from_integer(0, j.type());
  and_exprt range{
    binary_relation_exprt{lo, ID_le, j},
    binary_relation_exprt{j, ID_lt, length}};
  return forall_exprt{j, implies_exprt{std::move(range), std::move(pred)}};
}

exprt python_convertert::exists_in_range(
  const symbol_exprt &j,
  const exprt &length,
  exprt pred)
{
  const exprt lo = from_integer(0, j.type());
  and_exprt range{
    binary_relation_exprt{lo, ID_le, j},
    binary_relation_exprt{j, ID_lt, length}};
  return exists_exprt{j, and_exprt{std::move(range), std::move(pred)}};
}

std::function<exprt(const exprt &)>
python_convertert::dict_key_matcher(const exprt &keys, const exprt &key)
{
  const auto &keys_arr = to_array_type(keys.type());
  // --python-ref-instances identity keys: pointer-typed key slots
  // compare by POINTER equality (identity); a probe converted as
  // *ptr strips to the pointer. Pure terms -- the witness composes.
  if(keys_arr.element_type().id() == ID_pointer)
  {
    exprt probe = key;
    if(
      probe.id() == ID_dereference &&
      probe.operands()[0].type() == keys_arr.element_type())
      probe = probe.operands()[0];
    return [probe, keys](const exprt &idx_e) -> exprt
    {
      exprt key_i = index_exprt{keys, idx_e};
      if(key_i.type() != probe.type())
        return false_exprt{}; // type mismatch: never identical
      return equal_exprt{std::move(key_i), probe};
    };
  }
  const bool keys_are_strings = is_python_string_type(
    python_dict_logical_key_type(keys_arr.element_type()));
  const bool keys_are_values = is_python_value_type(keys_arr.element_type());
  const bool slots_are_handles =
    is_python_string_handle_type(keys_arr.element_type());
  // Wrap the query once (not per slot): value_equal compares it
  // against each value-typed key in the value domain.
  const exprt wrapped_key = keys_are_values ? wrap_value(key) : key;
  // A probe of another type than the slots (membership passes it
  // unconverted): by value (a tagged probe by its tag, a number of
  // another type numerically).
  const bool probe_by_value = !keys_are_values &&
                              key.type() != keys_arr.element_type() &&
                              (is_python_value_type(key.type()) ||
                               ((key.type().id() == ID_floatbv) !=
                                (keys_arr.element_type().id() == ID_floatbv)));
  return [this,
          keys,
          key,
          wrapped_key,
          keys_are_strings,
          keys_are_values,
          slots_are_handles,
          probe_by_value](const exprt &idx_e) -> exprt
  {
    exprt key_i = python_dict_unbox_key(index_exprt{keys, idx_e});
    if(keys_are_values)
      return value_equal(key_i, wrapped_key);
    if(probe_by_value)
      return container_slot_equal(key_i, key, nullptr);
    // HANDLE probe against handle slots: compare by strtab DENOTATION
    // (String equality), never by handle identity -- string_to_handle
    // mints a FRESH handle per allocation, so two handles for equal
    // strings need not be bit-equal, and the fallback String->bv64
    // typecast severed the value entirely (a nondet under the binder,
    // which the quantifier-safety gate then rejected -- observed at
    // the d.get() site, which pre-coerces its probe to a handle).
    if(slots_are_handles && is_python_string_handle_type(key.type()))
      return equal_exprt{key_i, python_dict_unbox_key(key)};
    if(keys_are_strings && is_python_string_type(key.type()))
    {
      if(key_i.type() != key.type())
        key_i = safe_typecast(key_i, key.type());
      return string_equal(key_i, key);
    }
    if(key_i.type() != key.type())
      key_i = safe_typecast(key_i, key.type());
    // Float keys compare IEEE-wise (parity with container_slot_equal,
    // the bounded scans' comparator).
    if(key_i.type().id() == ID_floatbv)
      return exprt{ieee_float_equal_exprt{key_i, key}};
    return equal_exprt{key_i, key};
  };
}

python_convertert::dict_witness_resultt python_convertert::dict_lookup_witness(
  const exprt &dict_value,
  const exprt &key)
{
  // Demand-driven D5: a presence-consuming read of a witness-built
  // dictcomp result flushes its completeness axiom (once) plus a
  // per-key bridge instance for THIS key.
  flush_d5_for(dict_value, key);

  const auto &dict_st = to_struct_type(dict_value.type());
  const auto &keys_type = to_array_type(dict_st.components()[1].type());
  member_exprt length{dict_value, "length", signedbv_typet{64}};
  member_exprt keys{dict_value, "keys", keys_type};
  return dict_lookup_witness_members(keys, length, key);
}

python_convertert::dict_witness_resultt
python_convertert::dict_lookup_witness_members(
  const exprt &keys,
  const exprt &length,
  const exprt &key,
  std::function<exprt(const exprt &)> matcher)
{
  // Demand-driven D5: a presence-consuming read of a witness-built
  // dictcomp result flushes its completeness axiom (once) plus a
  // per-key bridge instance for THIS key. Here the dict arrives as
  // its keys MEMBER -- look through to the owner.
  if(keys.id() == ID_member)
    flush_d5_for(to_member_expr(keys).compound(), key);

  dict_witness_resultt r;
  if(!python_smt_containers_flag())
    return r;
  // Materialise an effectful key (embedded nondet / call result /
  // string-op side effect) into a temp: the match term is replicated
  // under a forall binder, where side effects are forbidden
  // (goto-convert aborts) and re-evaluation would be wrong anyway.
  exprt key_v = key;
  if(has_subexpr(key_v, ID_side_effect))
  {
    symbol_exprt tmp = mint_witness_symbol("__dk_key_", key_v.type());
    pending_checks.push_back(code_frontend_assignt{tmp, key_v});
    key_v = tmp;
  }
  auto match_at = matcher ? std::move(matcher) : dict_key_matcher(keys, key_v);

  // Eligibility: the match term must be quantifier-safe and its
  // construction side-effect-free (same gates as the list.index lift).
  const std::size_t pc_before = pending_checks.size();
  symbol_exprt qj = fresh_bound_index("__dk_j_");
  exprt qmatch = match_at(qj);
  if(
    pending_checks.size() != pc_before || qmatch.is_nil() ||
    !quantifier_safe_term(qmatch))
  {
    pending_checks.erase(
      pending_checks.begin() + pc_before, pending_checks.end());
    return r;
  }

  const typet w_t = signedbv_typet{64};
  symbol_exprt w = mint_witness_symbol("__dk_w_", w_t);
  symbol_exprt pj = fresh_bound_index("__dk_p_");
  exprt w_min = forall_in_range(pj, w, not_exprt{match_at(pj)});
  exprt in_len = binary_relation_exprt{w, ID_lt, length};
  pending_checks.push_back(code_assumet{and_exprt{
    binary_relation_exprt{from_integer(0, w_t), ID_le, w},
    binary_relation_exprt{w, ID_le, length},
    std::move(w_min),
    implies_exprt{in_len, match_at(w)}}});
  r.found = std::move(in_len);
  r.index = std::move(w);
  return r;
}

void python_convertert::emit_dict_store(
  code_blockt &block,
  const exprt &keys_arr,
  const exprt &vals_arr,
  const exprt &length,
  const exprt &typed_key,
  const exprt &typed_val,
  const source_locationt &loc)
{
  // Any dict store invalidates the TypedDict-field read memo
  // (conservative: the memo only serves the SoA provenance hooks).
  td_field_read_cache.clear();
  // Row-view bindings freeze an index into the owner's arrays;
  // the same mutations that stale the memo stale the views.
  // Erase the BINDING only: the NAME stays in the guard set, so
  // ANY later use of the dead view stays loud (erasing the name
  // too would let a bare use pun the index into a value -- e.g.
  // as a call argument converted after this entry-invalidation).
  for(const auto &rv : soa_row_view_names)
    soa_row_bindings.erase(rv);

  const typet len_t = signedbv_typet{64};
  // Fresh found flag (shared by both encodings).
  static unsigned ds_ctr = 0;
  const std::string fn = "__dstore_fnd_" + std::to_string(ds_ctr++);
  const irep_idt fi{qualify_name(fn)};
  if(symbol_table.lookup(fi) == nullptr)
  {
    symbolt fs{fi, bool_typet{}, "python"};
    fs.base_name = fn;
    fs.is_lvalue = true;
    fs.is_state_var = true;
    fs.is_static_lifetime = current_function.empty();
    symbol_table.add(fs);
  }
  symbol_exprt found = symbol_table.lookup_ref(fi).symbol_expr();

  bool lifted_ok = false;
  if(python_smt_containers_flag())
  {
    // The witness's defining assume must be a STATEMENT in `block`
    // (not a pending check hoisted before the enclosing statement):
    // the constraint refers to the CURRENT keys/length, which earlier
    // statements in this very block may have just written.
    const std::size_t pc_before = pending_checks.size();
    auto lifted = dict_lookup_witness_members(keys_arr, length, typed_key);
    if(lifted.found.is_not_nil())
    {
      for(std::size_t k = pc_before; k < pending_checks.size(); ++k)
        block.add(std::move(pending_checks[k]));
      pending_checks.erase(
        pending_checks.begin() + pc_before, pending_checks.end());
      block.add(code_frontend_assignt{found, lifted.found});
      code_blockt replace;
      replace.add(
        code_frontend_assignt{index_exprt{vals_arr, lifted.index}, typed_val});
      block.add(code_ifthenelset{lifted.found, std::move(replace)});
      lifted_ok = true;
    }
    else
      pending_checks.erase(
        pending_checks.begin() + pc_before, pending_checks.end());
  }
  if(!lifted_ok)
  {
    block.add(code_frontend_assignt{found, false_exprt{}});
    for(std::size_t i = 0; i < static_cast<std::size_t>(PYTHON_MAX_DICT_SIZE);
        i++)
    {
      exprt idx = from_integer(i, len_t);
      std::vector<codet> eq_seq;
      exprt match = dict_slot_match(keys_arr, length, i, typed_key, &eq_seq);
      for(auto &c : eq_seq)
        block.add(std::move(c));
      code_blockt update;
      update.add(code_frontend_assignt{index_exprt{vals_arr, idx}, typed_val});
      update.add(code_frontend_assignt{found, true_exprt{}});
      block.add(code_ifthenelset{std::move(match), std::move(update)});
    }
  }
  // INSERT arm. With the witness encoding the length-indexed store
  // into the INFINITE arrays needs no capacity guard; the bounded
  // fallback keeps the fail-closed cut.
  code_blockt append;
  if(!lifted_ok)
    emit_capacity_guard(append, length, PYTHON_MAX_DICT_SIZE, loc);
  append.add(code_frontend_assignt{
    index_exprt{keys_arr, length},
    coerce_element(typed_key, to_array_type(keys_arr.type()).element_type())});
  append.add(code_frontend_assignt{index_exprt{vals_arr, length}, typed_val});
  append.add(
    code_frontend_assignt{length, plus_exprt{length, from_integer(1, len_t)}});
  block.add(code_ifthenelset{not_exprt{found}, std::move(append)});
}

bool python_convertert::quantifier_safe_term(const exprt &e) const
{
  // A term placed under a forall/exists binder must be a pure SMT
  // term. Refined-string function applications (cprover_string_*)
  // are NOT: the string-refinement solver instantiates their axioms
  // outside any binder scope and is not quantifier-aware -- a bound
  // index inside such an application risks wrong axiom
  // instantiation, not just slowness. Under the native SMT-strings
  // backend string equalities lower to String-sort terms and strtab
  // UF applications, which quantify soundly.
  // Side effects (nondet, function calls, allocations) can never
  // appear under a binder: goto-convert's clean_expr enforces
  // "quantifier must not contain side effects" with an invariant
  // abort. Callers materialise effectful operands into temps first
  // (see dict_lookup_witness_members); this is the backstop.
  if(has_subexpr(e, ID_side_effect))
    return false;
  if(python_smt_string_native_flag())
    return true;
  return !has_subexpr(e, ID_function_application);
}

symbol_exprt python_convertert::mint_witness_symbol(
  const std::string &stem,
  const typet &result_type)
{
  // The witness pattern shared by list.index (first-occurrence
  // minimality) and min/max (extremum): mint a fresh nondet-
  // initialized result symbol; the caller then ASSUMEs its defining
  // constraints, GUARDED (assume(guard => constraints)) so an
  // empty/absent case -- which per PLR raises instead of producing
  // a value -- cannot over-constrain the path. Callers must ensure
  // the constraints are SATISFIABLE whenever the guard holds (the
  // first occurrence exists whenever some occurrence does; an
  // extremum exists whenever the sequence is non-empty), so the
  // assume never prunes feasible paths.
  static unsigned witness_ctr = 0;
  const std::string nm = stem + std::to_string(witness_ctr++);
  const irep_idt id{qualify_name(nm)};
  if(symbol_table.lookup(id) == nullptr)
  {
    symbolt s{id, result_type, "python"};
    s.base_name = nm;
    s.is_lvalue = true;
    s.is_state_var = true;
    s.is_static_lifetime = current_function.empty();
    symbol_table.add(s);
  }
  const symbol_exprt w = symbol_table.lookup_ref(id).symbol_expr();
  pending_checks.push_back(code_frontend_assignt{
    w, side_effect_expr_nondett{result_type, source_locationt{}}});
  return w;
}

exprt python_convertert::list_of_characters(
  const exprt &s_in,
  bool reversed,
  const source_locationt &loc)
{
  PRECONDITION(is_python_string_type(s_in.type()));
  const signedbv_typet i64{64};
  const exprt s = evaluate_once(s_in);
  const bool native = s.type().id() == ID_string;

  // the number of characters, and whether they are the bytes
  const exprt count =
    native
      ? typecast_exprt::conditional_cast(native_or_member_string_length(s), i64)
      : refined_code_point_count(s, loc);
  const exprt ascii = native ? exprt{true_exprt{}} : refined_is_ascii(s);

  const struct_typet list_type = python_list_type(python_string_type());
  const array_typet &data_type =
    to_array_type(list_type.components()[1].type());
  static unsigned ctr = 0;
  const irep_idt id{qualify_name("__str_chars_" + std::to_string(ctr++))};
  symbolt sy{id, list_type, "python"};
  sy.base_name = id2string(id);
  sy.is_lvalue = true;
  sy.is_state_var = true;
  sy.is_static_lifetime = current_function.empty();
  symbol_table.add(sy);
  const symbol_exprt result = symbol_table.lookup_ref(id).symbol_expr();

  const long cap = static_cast<long>(PYTHON_MAX_LIST_LENGTH);
  emit_count_capacity_guard(pending_checks, count, cap, loc);
  pending_checks.push_back(
    code_frontend_assignt{result, side_effect_expr_nondett{list_type, loc}});
  pending_checks.push_back(
    code_frontend_assignt{member_exprt{result, "length", i64}, count});
  const member_exprt data{result, "data", data_type};
  for(long i = 0; i < cap; ++i)
  {
    const exprt idx = from_integer(i, i64);
    const exprt position =
      reversed
        ? exprt{minus_exprt{minus_exprt{count, from_integer(1, i64)}, idx}}
        : idx;
    code_blockt store;
    // The checks of the character are made only for an element that exists.
    std::vector<codet> saved;
    saved.swap(pending_checks);
    exprt character = string_substr(s, position, from_integer(1, i64));
    if(!ascii.is_true())
    {
      const exprt any = bounded_nondet_string(loc);
      character = any.type() == character.type()
                    ? exprt{if_exprt{ascii, character, any}}
                    : any;
    }
    const exprt stored = coerce_element(character, data_type.element_type());
    for(auto &c : pending_checks)
      store.add(std::move(c));
    saved.swap(pending_checks);
    store.add(code_frontend_assignt{index_exprt{data, idx}, stored});
    pending_checks.push_back(code_ifthenelset{
      binary_relation_exprt{idx, ID_lt, count}, std::move(store)});
  }
  return result;
}

exprt python_convertert::join_list(
  const exprt &sep,
  const exprt &list_in,
  const source_locationt &loc)
{
  PRECONDITION(is_python_list_type(list_in.type()));
  const signedbv_typet i64{64};
  const exprt list = evaluate_once(list_in);
  const auto &data_type =
    to_array_type(to_struct_type(list.type()).components()[1].type());
  const member_exprt length{list, "length", i64};
  const member_exprt data{list, "data", data_type};
  emit_scan_bound_guard(length, loc, -1);

  static unsigned ctr = 0;
  const irep_idt id{qualify_name("__joined_" + std::to_string(ctr++))};
  symbolt sy{id, python_string_type(), "python"};
  sy.base_name = id2string(id);
  sy.is_lvalue = true;
  sy.is_state_var = true;
  symbol_table.add(sy);
  const symbol_exprt joined = symbol_table.lookup_ref(id).symbol_expr();
  pending_checks.push_back(
    code_frontend_assignt{joined, python_string_literal("")});

  for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; ++i)
  {
    const exprt idx = from_integer(i, i64);
    std::vector<codet> saved;
    saved.swap(pending_checks);
    exprt element = index_exprt{data, idx};
    if(is_python_string_handle_type(element.type()))
      element = string_handle_to_string(element);
    const exprt value =
      i == 0 ? element : string_concat(string_concat(joined, sep), element);
    code_blockt append;
    for(auto &c : pending_checks)
      append.add(std::move(c));
    saved.swap(pending_checks);
    append.add(code_frontend_assignt{joined, value});
    pending_checks.push_back(code_ifthenelset{
      binary_relation_exprt{idx, ID_lt, length}, std::move(append)});
  }
  return joined;
}

exprt python_convertert::dict_of_pairs(
  const exprt &list_in,
  const source_locationt &loc)
{
  PRECONDITION(is_python_list_type(list_in.type()));
  const signedbv_typet i64{64};
  const auto &data_type =
    to_array_type(to_struct_type(list_in.type()).components()[1].type());
  const typet &pair_type = data_type.element_type();
  if(
    !is_python_tuple_type(pair_type) || pair_type.id() != ID_struct ||
    to_struct_type(pair_type).components().size() != 2)
    return nil_exprt{};
  const auto &comps = to_struct_type(pair_type).components();
  const typet &key_type = comps[0].type();
  const typet &value_type = comps[1].type();
  if(is_unhashable_type(key_type))
  {
    emit_conditional_exception(true_exprt{}, "TypeError");
    return side_effect_expr_nondett{
      python_dict_type(python_value_type(), value_type), loc};
  }
  auto key_of = [&](const exprt &pair) {
    return member_exprt{pair, comps[0].get_name(), key_type};
  };
  auto value_of = [&](const exprt &pair) {
    return member_exprt{pair, comps[1].get_name(), value_type};
  };

  // known elements
  if(auto elements = list_literal_leading(list_in))
  {
    std::vector<std::pair<exprt, exprt>> pairs;
    for(const exprt &e : *elements)
    {
      if(e.id() == ID_struct && e.operands().size() == 2)
        pairs.emplace_back(e.operands()[0], e.operands()[1]);
      else
        pairs.emplace_back(key_of(e), value_of(e));
      // PLR 3.2: a key of an unhashable runtime type raises TypeError
      raise_if_unhashable(pairs.back().first);
    }
    return build_dict_value(std::move(pairs), loc);
  }

  // the pairs one by one
  const exprt list = evaluate_once(list_in);
  const member_exprt src_len{list, "length", i64};
  const member_exprt src_data{list, "data", data_type};
  const struct_typet dict_type = python_dict_type(key_type, value_type);
  const auto &keys_type = to_array_type(dict_type.components()[1].type());
  const auto &values_type = to_array_type(dict_type.components()[2].type());
  static unsigned ctr = 0;
  const irep_idt id{qualify_name("__dict_of_pairs_" + std::to_string(ctr++))};
  symbolt sy{id, dict_type, "python"};
  sy.base_name = id2string(id);
  sy.is_lvalue = true;
  sy.is_state_var = true;
  sy.is_static_lifetime = current_function.empty();
  symbol_table.add(sy);
  const symbol_exprt result = symbol_table.lookup_ref(id).symbol_expr();
  const member_exprt length{result, "length", i64};
  const member_exprt keys{result, "keys", keys_type};
  const member_exprt values{result, "values", values_type};

  emit_scan_bound_guard(src_len, loc, -1);
  code_blockt block;
  block.add(code_frontend_assignt{result, safe_zero(dict_type)});
  for(std::size_t i = 0; i < PYTHON_MAX_LIST_LENGTH; ++i)
  {
    const exprt idx = from_integer(i, i64);
    const index_exprt pair{src_data, idx};
    exprt key = key_of(pair);
    exprt value = value_of(pair);
    // PLR 3.2: a key of an unhashable runtime type raises TypeError
    const exprt key_unhashable = unhashable_condition(key);
    if(key.type() != keys_type.element_type())
      key = coerce_element(key, keys_type.element_type());
    if(value.type() != values_type.element_type())
      value = coerce_element(value, values_type.element_type());
    code_blockt store;
    if(!key_unhashable.is_false())
      store.add(raise_if(key_unhashable, "TypeError"));
    emit_dict_store(store, keys, values, length, key, value, loc);
    block.add(code_ifthenelset{
      binary_relation_exprt{idx, ID_lt, src_len}, std::move(store)});
  }
  pending_checks.push_back(std::move(block));
  return result;
}

exprt python_convertert::search_value_for(
  const typet &element_type,
  const exprt &v)
{
  // The value searched for in a list (index, count, remove) is compared
  // with each element (list_element_equal), not converted to the elements'
  // type: a float searched in a list of ints was converted to an int (a
  // model bound), a str in a list of ints likewise. Only a str searched
  // in a list of string-id handles is read the same way the elements are.
  if(
    is_python_string_handle_type(element_type) &&
    is_python_string_type(v.type()))
    return coerce_element(v, element_type);
  return v;
}
