/*******************************************************************\

Module: Go front-end: ownership

Author: Kiro

\*******************************************************************/

/// \file
/// Ownership (see go_ownership.h and the comments of rt.go): before each
/// instruction of the program that accesses memory that other goroutines
/// may access (package variables that functions other than the package
/// initialisers write, locals whose address is taken, and anything through
/// a pointer), rt.CheckAccess(&x, size, write, region) checks the owner of
/// the object of each such access x, in the ghost array go::$owners
/// (indexed by object: goto-symex's shadow memory has fields of at most 8
/// bits, too few for an owner). The fields that lock invariants protect
/// (go::$regions, from the converter) have owners of their own: the
/// region of an access is decided here, from its type and the offsets of
/// its fields, statically where its object's type is known, or by the
/// offset of a pointer to a part of such an object (such as a pointer to a
/// protected field). With --go-modular, the owners are fields of shadow
/// memory instead: the object's at its first byte, and the protected
/// fields' at their bytes (of the object, not of all objects of the
/// allocation, see rt.SetPartOwner). As for the data-race check with
/// shadow memory that
/// this front-end had before (go-data-races.md, sections 1 to 15), every
/// access becomes a read of ghost memory, which is slow.

#include "go_ownership.h"

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/cprover_prefix.h>
#include <util/expr_util.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/string_constant.h>

#include <goto-programs/goto_model.h>

#include "go_types.h"

#include <cctype>
#include <set>
#include <unordered_set>
#include <vector>

/// The local variables whose address is taken.
static std::unordered_set<irep_idt> address_taken;

static void find_address_taken(const exprt &expr)
{
  expr.visit_pre(
    [](const exprt &e)
    {
      if(e.id() != ID_address_of)
        return;
      const exprt *object = &to_address_of_expr(e).object();
      while(object->id() == ID_member || object->id() == ID_index)
        object = &object->operands().front();
      if(object->id() == ID_symbol)
        address_taken.insert(to_symbol_expr(*object).get_identifier());
    });
}

/// A field that a lock invariant protects (go::$regions): bytes lo to hi
/// of objects of type object, numbered (see rt.CheckAccess).
struct regiont
{
  typet object;
  mp_integer lo, hi;
  int number;
};

static std::vector<regiont> regions;

static const int region_none = -1, region_span = -2;

static const typet &follow(const namespacet &ns, const typet &type)
{
  if(type.id() == ID_struct_tag)
    return ns.follow_tag(to_struct_tag_type(type));
  return type;
}

/// The region of an access of bytes lo to hi of an object of type
/// \p object: 0 if it accesses no region (the rest of the object).
static int
classify(const typet &object, const mp_integer &lo, const mp_integer &hi)
{
  int result = 0;
  for(const auto &r : regions)
  {
    if(r.object != object || hi <= r.lo || r.hi <= lo)
      continue;
    if(r.lo <= lo && hi <= r.hi)
      return r.number;
    result = region_span;
  }
  return result;
}

/// Adds to \p positions the offsets at which \p type occurs in \p within,
/// at \p offset (through structs and arrays, at most 64).
static void positions_of(
  const namespacet &ns,
  const typet &type,
  const typet &within,
  const mp_integer &offset,
  std::vector<mp_integer> &positions)
{
  if(positions.size() > 64)
    return;
  if(within == type)
  {
    positions.push_back(offset);
    return;
  }
  const typet &w = follow(ns, within);
  if(w.id() == ID_struct)
  {
    for(const auto &c : to_struct_type(w).components())
    {
      const auto o = member_offset(to_struct_type(w), c.get_name(), ns);
      if(o.has_value())
        positions_of(ns, type, c.type(), offset + o->get(), positions);
    }
  }
  else if(w.id() == ID_array)
  {
    const auto &array = to_array_type(w);
    const auto n = numeric_cast<mp_integer>(array.size());
    const auto size = pointer_offset_size(array.element_type(), ns);
    if(!n.has_value() || !size.has_value())
      return;
    for(mp_integer i = 0; i < *n && positions.size() <= 64; ++i)
      positions_of(
        ns, type, array.element_type(), offset + i * size->get(), positions);
  }
}

/// The object at the root of \p lvalue (a dereference or a symbol), and the
/// bytes of it that \p lvalue accesses (an over-approximation for indices
/// that are not constant), or nullptr.
static const exprt *access_range(
  const namespacet &ns,
  const exprt &lvalue,
  mp_integer &lo,
  mp_integer &hi)
{
  const auto size = pointer_offset_size(lvalue.type(), ns);
  if(lvalue.id() == ID_dereference || lvalue.id() == ID_symbol)
  {
    if(!size.has_value())
      return nullptr;
    lo = 0;
    hi = size->get();
    return &lvalue;
  }
  if(lvalue.id() == ID_member)
  {
    const auto &member = to_member_expr(lvalue);
    const exprt *root = access_range(ns, member.compound(), lo, hi);
    const typet &compound = follow(ns, member.compound().type());
    if(root == nullptr || compound.id() != ID_struct || !size.has_value())
      return nullptr;
    const auto o =
      member_offset(to_struct_type(compound), member.get_component_name(), ns);
    if(!o.has_value())
      return nullptr;
    lo += o->get();
    hi = lo + size->get();
    return root;
  }
  if(lvalue.id() == ID_index)
  {
    const auto &index = to_index_expr(lvalue);
    const exprt *root = access_range(ns, index.array(), lo, hi);
    const auto i = numeric_cast<mp_integer>(index.index());
    if(root == nullptr || !size.has_value())
      return nullptr;
    if(i.has_value())
    {
      lo += *i * size->get();
      hi = lo + size->get();
    }
    return root;
  }
  return nullptr;
}

/// The region (an expression, see rt.CheckAccess) of the access
/// \p lvalue if its object is split.
static exprt
region_of(const namespacet &ns, const exprt &lvalue, const typet &type)
{
  if(regions.empty())
    return from_integer(region_none, type);
  mp_integer lo, hi;
  const exprt *root = access_range(ns, lvalue, lo, hi);
  if(root == nullptr)
    return from_integer(region_span, type);
  const typet &root_type = root->type();
  for(const auto &r : regions)
  {
    if(r.object == root_type)
      return from_integer(classify(root_type, lo, hi), type);
  }
  // Through a pointer to a part of a split object (such as a field): by the
  // offset of the root in its object.
  exprt result = from_integer(region_none, type);
  std::vector<regiont> objects;
  for(const auto &r : regions)
  {
    bool seen = false;
    for(const auto &o : objects)
      seen = seen || o.object == r.object;
    if(seen)
      continue;
    objects.push_back(r);
    std::vector<mp_integer> positions;
    positions_of(ns, root_type, r.object, 0, positions);
    if(positions.size() > 64)
      return from_integer(region_span, type);
    for(const auto &q : positions)
    {
      result = if_exprt{
        equal_exprt{
          pointer_offset_exprt{address_of_exprt{*root}, signed_size_type()},
          from_integer(q, signed_size_type())},
        from_integer(classify(r.object, q + lo, q + hi), type),
        result};
    }
  }
  return result;
}

/// The package variables that functions other than the package
/// initialisers write.
static std::unordered_set<irep_idt> written_after_init;

static void find_written(const exprt &lhs)
{
  const exprt *object = &lhs;
  while(object->id() == ID_member || object->id() == ID_index)
    object = &object->operands().front();
  if(object->id() == ID_symbol)
    written_after_init.insert(to_symbol_expr(*object).get_identifier());
}

/// The shadow-memory field that the call of __CPROVER_get_field or
/// __CPROVER_set_field \p instruction names, or the empty string.
static irep_idt shadow_field_of(const goto_programt::instructiont &instruction)
{
  if(
    !instruction.is_function_call() ||
    instruction.call_function().id() != ID_symbol ||
    instruction.call_arguments().size() < 2)
  {
    return irep_idt{};
  }
  const irep_idt &callee =
    to_symbol_expr(instruction.call_function()).get_identifier();
  const irep_idt get{CPROVER_PREFIX "get_field"};
  const irep_idt set{CPROVER_PREFIX "set_field"};
  if(callee != get && callee != set)
    return irep_idt{};
  const exprt *name = &instruction.call_arguments()[1];
  while(name->id() == ID_typecast)
    name = &to_typecast_expr(*name).op();
  if(name->id() == ID_address_of)
    name = &to_address_of_expr(*name).object();
  if(name->id() == ID_index)
    name = &to_index_expr(*name).array();
  if(name->id() != ID_string_constant)
    return irep_idt{};
  return to_string_constant(*name).value();
}

/// Without parts of objects (no lock invariant protects a field), the
/// shadow-memory fields "part" and "split" of rt.CheckAccess and the other
/// functions of the runtime are not declared: their reads are 0, and there
/// are no writes.
static void remove_part_fields(goto_modelt &goto_model)
{
  for(auto &f : goto_model.goto_functions.function_map)
  {
    for(auto &instruction : f.second.body.instructions)
    {
      const irep_idt field = shadow_field_of(instruction);
      if(field != "part" && field != "split")
        continue;
      if(instruction.call_lhs().is_nil())
      {
        instruction.turn_into_skip();
        continue;
      }
      const exprt lhs = instruction.call_lhs();
      instruction = goto_programt::make_assignment(
        lhs, from_integer(0, lhs.type()), instruction.source_location());
    }
  }
}

/// Whether the package initialisers (or functions they call) start
/// goroutines, which may then read variables that are not initialised yet.
static bool initialisers_start_goroutines = false;

/// Whether \p function initialises a package (or the program's statics).
static bool is_initialiser(const irep_idt &function)
{
  const std::string id = id2string(function);
  return id == "go::$init" || id == CPROVER_PREFIX "initialize" ||
         (id.size() >= 6 && id.compare(id.size() - 6, 6, ".$init") == 0);
}

/// Whether \p symbol may be accessed by more than one goroutine.
static bool is_shared_symbol(const namespacet &ns, const symbol_exprt &symbol)
{
  const irep_idt &id = symbol.get_identifier();
  const std::string name = id2string(id);
  if(
    name.rfind("go::$", 0) == 0 || name.rfind("__CPROVER", 0) == 0 ||
    name.rfind("go::cprover/", 0) == 0)
  {
    return false;
  }
  const symbolt *s;
  if(ns.lookup(id, s))
    return false;
  if(s->is_type || s->type.id() == ID_code)
    return false;
  if(address_taken.count(id) != 0)
    return true;
  // A package variable that only the initialisers write (such as
  // var ErrX = errors.New(...)) is immutable after initialisation, which
  // runs before the goroutines of the program (but those that the
  // initialisers start).
  return s->is_static_lifetime && !s->is_thread_local &&
         (initialisers_start_goroutines || written_after_init.count(id) != 0);
}

/// Whether \p expr is an lvalue in memory that other goroutines may
/// access (not the converter's accesses of the runtime's objects, such as
/// a channel's header: ID_C_go_runtime_access).
static bool is_shared_lvalue(const namespacet &ns, const exprt &expr)
{
  if(expr.get_bool(ID_C_go_runtime_access))
    return false;
  if(expr.id() == ID_dereference)
  {
    // The copy that an interface value holds (go_convertert::box), which
    // is immutable: *(T *)i.data.
    const exprt *pointer = &to_dereference_expr(expr).pointer();
    while(pointer->id() == ID_typecast)
      pointer = &to_typecast_expr(*pointer).op();
    if(
      pointer->id() == ID_member &&
      to_member_expr(*pointer).get_component_name() == "data" &&
      is_go_interface(to_member_expr(*pointer).compound().type()))
    {
      return false;
    }
    return true;
  }
  if(expr.id() == ID_symbol)
    return is_shared_symbol(ns, to_symbol_expr(expr));
  if(expr.id() == ID_member)
    return is_shared_lvalue(ns, to_member_expr(expr).compound());
  if(expr.id() == ID_index)
    return is_shared_lvalue(ns, to_index_expr(expr).array());
  return false;
}

/// An access: the lvalue, and whether it is written.
struct accesst
{
  exprt lvalue;
  bool write;
};

static void collect(
  const namespacet &ns,
  const exprt &expr,
  std::vector<accesst> &dest,
  bool write = false);

/// The reads that evaluating the lvalue \p lvalue makes (of pointers and
/// indices), not of lvalue itself.
static void reads_within_lvalue(
  const namespacet &ns,
  const exprt &lvalue,
  std::vector<accesst> &dest)
{
  if(lvalue.id() == ID_member)
    reads_within_lvalue(ns, to_member_expr(lvalue).compound(), dest);
  else if(lvalue.id() == ID_index)
  {
    reads_within_lvalue(ns, to_index_expr(lvalue).array(), dest);
    collect(ns, to_index_expr(lvalue).index(), dest);
  }
  else if(lvalue.id() == ID_dereference)
    collect(ns, to_dereference_expr(lvalue).pointer(), dest);
  else if(lvalue.id() != ID_symbol)
  {
    for(const auto &op : lvalue.operands())
      collect(ns, op, dest);
  }
}

/// The objects that evaluating \p expr accesses and that other goroutines
/// may access (\p expr itself is written if \p write is true).
static void collect(
  const namespacet &ns,
  const exprt &expr,
  std::vector<accesst> &dest,
  bool write)
{
  if(expr.id() == ID_address_of)
  {
    reads_within_lvalue(ns, to_address_of_expr(expr).object(), dest);
    return;
  }
  const bool lvalue = expr.id() == ID_symbol || expr.id() == ID_member ||
                      expr.id() == ID_index || expr.id() == ID_dereference;
  if(lvalue)
  {
    // The bytes of strings, which are immutable, are no shared state.
    if(expr.id() == ID_dereference)
    {
      const exprt *pointer = &to_dereference_expr(expr).pointer();
      while(pointer->id() == ID_typecast || pointer->id() == ID_plus)
        pointer = &pointer->operands().front();
      if(
        pointer->id() == ID_member &&
        is_go_string(to_member_expr(*pointer).compound().type()))
      {
        reads_within_lvalue(ns, expr, dest);
        return;
      }
    }
    if(
      is_shared_lvalue(ns, expr) && expr.type().id() != ID_code &&
      expr.type().id() != ID_empty)
    {
      dest.push_back({expr, write});
    }
    reads_within_lvalue(ns, expr, dest);
    return;
  }
  for(const auto &op : expr.operands())
    collect(ns, op, dest);
}

/// Whether the function \p symbol is the program's (not of the models of
/// the standard library, of the runtime, or generated).
static bool is_program_function(const symbolt &symbol)
{
  const std::string id = id2string(symbol.name);
  if(symbol.mode != "go" || id.rfind("go::", 0) != 0)
    return false;
  if(id.rfind("go::$", 0) == 0 || id.rfind("go::cprover/", 0) == 0)
    return false;
  const std::string file = id2string(symbol.location.get_file());
  // nor the publication functions that cbmc-go-helper -infer generates,
  // whose invariants read only the fields they protect or freeze
  const std::string generated = "cbmc_inferred.go";
  if(
    file.size() >= generated.size() &&
    file.compare(file.size() - generated.size(), generated.size(), generated) ==
      0)
  {
    return false;
  }
  return file.rfind("cprover/", 0) != 0;
}

/// Whether values of \p type may hold pointers.
static bool has_pointers(const namespacet &ns, const typet &type)
{
  if(type.id() == ID_pointer)
    return true;
  if(type.id() == ID_struct_tag)
    return has_pointers(ns, ns.follow_tag(to_struct_tag_type(type)));
  if(type.id() == ID_union_tag)
    return has_pointers(ns, ns.follow_tag(to_union_tag_type(type)));
  if(type.id() == ID_struct || type.id() == ID_union)
  {
    for(const auto &c : to_struct_union_type(type).components())
    {
      if(has_pointers(ns, c.type()))
        return true;
    }
    return false;
  }
  if(type.id() == ID_array)
    return has_pointers(ns, to_array_type(type).element_type());
  return false;
}

/// Whether \p expr may yield a pointer derived from a symbol of
/// \p symbols (not through values without pointers, such as a slice's
/// length).
static bool carries(
  const namespacet &ns,
  const exprt &expr,
  const std::set<irep_idt> &symbols)
{
  if(!has_pointers(ns, expr.type()) && expr.type().id() != ID_code)
    return false;
  if(expr.id() == ID_symbol)
    return symbols.count(to_symbol_expr(expr).get_identifier()) != 0;
  for(const auto &op : expr.operands())
  {
    if(carries(ns, op, symbols))
      return true;
  }
  return false;
}

/// Whether a subexpression of \p expr carries such a pointer.
static bool mentions(
  const namespacet &ns,
  const exprt &expr,
  const std::set<irep_idt> &symbols)
{
  bool found = false;
  expr.visit_pre(
    [&](const exprt &e)
    {
      if(!found && carries(ns, e, symbols))
        found = true;
    });
  return found;
}

/// Whether \p expr (an lvalue) writes through a pointer that has a symbol
/// of \p symbols.
static bool writes_through(
  const namespacet &ns,
  const exprt &lvalue,
  const std::set<irep_idt> &symbols)
{
  bool found = false;
  lvalue.visit_pre(
    [&](const exprt &e)
    {
      if(
        e.id() == ID_dereference &&
        carries(ns, to_dereference_expr(e).pointer(), symbols))
      {
        found = true;
      }
    });
  return found;
}

/// The local variable at the root of \p lvalue, or nullptr if it is not
/// one (a dereference, a static variable).
static const symbol_exprt *local_root(const namespacet &ns, const exprt &lvalue)
{
  const exprt *root = &lvalue;
  while(root->id() == ID_member || root->id() == ID_index ||
        root->id() == ID_typecast)
  {
    root = &root->operands().front();
  }
  const symbolt *symbol;
  if(
    root->id() != ID_symbol ||
    ns.lookup(to_symbol_expr(*root).get_identifier(), symbol) ||
    symbol->is_static_lifetime)
  {
    return nullptr;
  }
  return &to_symbol_expr(*root);
}

/// Whether the function \p function may write the objects that its
/// parameter \p index points to (or, for a slice, whose array it refers
/// to): flow-insensitively, the values derived from the parameter are
/// those of the locals that are assigned from them (also call results
/// with them as arguments); a write through one of them, storing one in
/// memory other than a local, passing one to a function that may write
/// through it (or that is called through a pointer, or has no body), and
/// other instructions with one, may write. Recursion is assumed to write.
static bool may_write_through(
  const goto_modelt &goto_model,
  const irep_idt &function,
  std::size_t index,
  std::map<std::pair<irep_idt, std::size_t>, bool> &cache)
{
  const auto key = std::make_pair(function, index);
  const auto cached = cache.find(key);
  if(cached != cache.end())
    return cached->second;
  cache[key] = true; // (while it is analysed: recursion writes)
  const auto f = goto_model.goto_functions.function_map.find(function);
  if(
    f == goto_model.goto_functions.function_map.end() ||
    !f->second.body_available() ||
    index >= f->second.parameter_identifiers.size())
  {
    return true;
  }
  const namespacet ns{goto_model.symbol_table};
  std::set<irep_idt> derived{f->second.parameter_identifiers[index]};
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &instruction : f->second.body.instructions)
    {
      if(instruction.is_assign())
      {
        const exprt &lhs = instruction.assign_lhs();
        if(writes_through(ns, lhs, derived))
          return true;
        if(!carries(ns, instruction.assign_rhs(), derived))
          continue;
        const symbol_exprt *root = local_root(ns, lhs);
        if(root == nullptr)
          return true; // stored in memory
        changed |= derived.insert(root->get_identifier()).second;
      }
      else if(instruction.is_function_call())
      {
        const exprt &lhs = instruction.call_lhs();
        if(lhs.is_not_nil() && writes_through(ns, lhs, derived))
          return true;
        bool passed = false;
        const auto &arguments = instruction.call_arguments();
        for(std::size_t i = 0; i < arguments.size(); ++i)
        {
          if(!carries(ns, arguments[i], derived))
            continue;
          passed = true;
          const exprt &callee = instruction.call_function();
          if(callee.id() != ID_symbol)
            return true;
          const irep_idt &id = to_symbol_expr(callee).get_identifier();
          if(id == CPROVER_PREFIX "get_field")
            continue;
          if(may_write_through(goto_model, id, i, cache))
            return true;
        }
        if(passed && lhs.is_not_nil())
        {
          const symbol_exprt *root = local_root(ns, lhs);
          if(root == nullptr)
            return true;
          changed |= derived.insert(root->get_identifier()).second;
        }
      }
      else if(
        instruction.is_other() && mentions(ns, instruction.code(), derived))
      {
        // the array operations write their first operand only
        const codet &code = instruction.code();
        const irep_idt &statement = code.get_statement();
        const bool array_operation = statement == ID_array_copy ||
                                     statement == ID_array_replace ||
                                     statement == ID_array_set;
        if(
          !array_operation || code.operands().empty() ||
          carries(ns, code.op0(), derived))
        {
          return true;
        }
      }
    }
  }
  cache[key] = false;
  return false;
}

void go_ownership(goto_modelt &goto_model)
{
  if(
    !goto_model.symbol_table.has_symbol("go::$ownership") ||
    !goto_model.symbol_table.has_symbol("go::cprover/rt.CheckAccess"))
  {
    return;
  }
  const namespacet ns{goto_model.symbol_table};

  address_taken.clear();
  written_after_init.clear();
  initialisers_start_goroutines = false;
  {
    // the functions that the initialisers call, transitively: a go
    // statement there starts a thread or (with --go-modular) calls a thunk
    // $go<n>
    std::vector<irep_idt> todo;
    std::set<irep_idt> seen;
    for(const auto &f : goto_model.goto_functions.function_map)
    {
      if(is_initialiser(f.first) && seen.insert(f.first).second)
        todo.push_back(f.first);
    }
    while(!todo.empty() && !initialisers_start_goroutines)
    {
      const auto it = goto_model.goto_functions.function_map.find(todo.back());
      todo.pop_back();
      if(it == goto_model.goto_functions.function_map.end())
        continue;
      for(const auto &instruction : it->second.body.instructions)
      {
        if(instruction.is_start_thread())
          initialisers_start_goroutines = true;
        if(
          !instruction.is_function_call() ||
          instruction.call_function().id() != ID_symbol)
        {
          continue;
        }
        const std::string callee = id2string(
          to_symbol_expr(instruction.call_function()).get_identifier());
        const auto go = callee.rfind("$go");
        if(
          go != std::string::npos && go + 3 < callee.size() &&
          isdigit(callee[go + 3]))
        {
          initialisers_start_goroutines = true;
        }
        if(seen.insert(callee).second)
          todo.push_back(callee);
      }
    }
  }
  regions.clear();
  if(goto_model.symbol_table.has_symbol("go::$regions"))
  {
    int number = 0;
    for(const auto &op : ns.lookup("go::$regions").value.operands())
    {
      regions.push_back(
        {op.type(),
         string2integer(op.get_string("lo")),
         string2integer(op.get_string("hi")),
         ++number});
    }
  }
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    const bool initialiser = is_initialiser(f.first);
    for(const auto &instruction : f.second.body.instructions)
    {
      instruction.apply([](const exprt &e) { find_address_taken(e); });
      if(initialiser)
        continue;
      if(instruction.is_assign())
        find_written(instruction.assign_lhs());
      else if(
        instruction.is_function_call() && instruction.call_lhs().is_not_nil())
      {
        find_written(instruction.call_lhs());
      }
    }
  }

  const symbolt &check = ns.lookup("go::cprover/rt.CheckAccess");
  const typet &void_pointer =
    to_code_type(check.type).parameters().front().type();
  const typet &size_type = to_code_type(check.type).parameters()[1].type();
  const typet &write_type = to_code_type(check.type).parameters()[2].type();
  const typet &region_type = to_code_type(check.type).parameters()[3].type();
  std::map<std::pair<irep_idt, std::size_t>, bool> write_through;
  for(auto &f : goto_model.goto_functions.function_map)
  {
    const symbolt *function;
    if(ns.lookup(f.first, function) || !is_program_function(*function))
      continue;
    goto_programt &body = f.second.body;
    // Not in atomic sections (of the conversion of channel operations, ...),
    // which synchronise, and in which a goroutine that blocks must not have
    // written shared objects.
    std::size_t atomic = 0;
    for(auto it = body.instructions.begin(); it != body.instructions.end();
        ++it)
    {
      if(it->is_atomic_begin())
        ++atomic;
      else if(it->is_atomic_end() && atomic > 0)
        --atomic;
      if(atomic > 0 || it->is_decl() || it->is_dead() || it->is_end_function())
      {
        continue;
      }
      // The checks of the array operations of copy (go_builtins.cpp), and
      // of the arguments of the standard library's functions, whose region
      // is that of the first element; the latter are reads if the function
      // cannot write through the parameter.
      if(
        it->is_function_call() && it->call_function() == check.symbol_expr() &&
        it->call_arguments().size() == 4 &&
        it->call_arguments()[3] == from_integer(-1, region_type))
      {
        const exprt *write = &it->call_arguments()[2];
        while(write->id() == ID_typecast &&
              write->get(ID_C_go_model_function).empty())
          write = &to_typecast_expr(*write).op();
        const irep_idt &callee = write->get(ID_C_go_model_function);
        if(
          !callee.empty() &&
          !may_write_through(
            goto_model,
            callee,
            std::stoul(id2string(write->get(ID_C_go_model_parameter))),
            write_through))
        {
          it->call_arguments()[2] =
            typecast_exprt::conditional_cast(false_exprt{}, write_type);
        }
        const exprt *pointer = &it->call_arguments()[0];
        while(pointer->id() == ID_typecast)
          pointer = &to_typecast_expr(*pointer).op();
        if(
          pointer->type().id() == ID_pointer &&
          to_pointer_type(pointer->type()).base_type().id() != ID_empty)
        {
          it->call_arguments()[3] =
            region_of(ns, dereference_exprt{*pointer}, region_type);
        }
        continue;
      }
      std::vector<accesst> accesses;
      if(it->is_assign())
      {
        collect(ns, it->assign_lhs(), accesses, true);
        collect(ns, it->assign_rhs(), accesses);
      }
      else if(it->is_function_call())
      {
        if(it->call_lhs().is_not_nil())
          collect(ns, it->call_lhs(), accesses, true);
        for(const auto &argument : it->call_arguments())
          collect(ns, argument, accesses);
      }
      else if(it->has_condition())
        collect(ns, it->condition(), accesses);
      else if(it->is_set_return_value())
        collect(ns, it->return_value(), accesses);
      // Before the instruction, also for jumps to it.
      for(const accesst &access : accesses)
      {
        auto size = size_of_expr(access.lvalue.type(), ns);
        if(!size.has_value())
          continue;
        code_function_callt call{
          check.symbol_expr(),
          {typecast_exprt::conditional_cast(
             address_of_exprt{access.lvalue}, void_pointer),
           typecast_exprt::conditional_cast(*size, size_type),
           typecast_exprt::conditional_cast(
             make_boolean_expr(access.write), write_type),
           region_of(ns, access.lvalue, region_type)}};
        goto_programt::instructiont instruction =
          goto_programt::make_function_call(call, it->source_location());
        body.insert_before_swap(it, instruction);
        ++it;
      }
    }
  }
  // With --go-modular, the owners are a field of shadow memory (see
  // go_convertert::shadow_owner_address), which goto-symex declares from a
  // call of __CPROVER_field_decl_global in a function that is never called.
  if(goto_model.symbol_table.has_symbol("go::$modular"))
  {
    const irep_idt decl_id = CPROVER_PREFIX "field_decl_global";
    code_typet decl_type{{}, empty_typet{}};
    decl_type.make_ellipsis();
    if(!goto_model.symbol_table.has_symbol(decl_id))
    {
      symbolt symbol{decl_id, decl_type, ID_C};
      symbol.base_name = decl_id;
      goto_model.symbol_table.add(symbol);
    }
    for(const char *builtin :
        {CPROVER_PREFIX "get_field", CPROVER_PREFIX "set_field"})
    {
      if(goto_model.symbol_table.has_symbol(builtin))
        goto_model.goto_functions.function_map[builtin];
    }
    goto_model.goto_functions.function_map[decl_id];
    // The parts of objects (the fields that lock invariants protect) have
    // owners per byte, and the objects with parts a mark (rt.SetPartOwner):
    // two more fields, only if there are parts.
    const bool parts =
      !regions.empty() || goto_model.symbol_table.has_symbol("go::$parts");
    if(!parts)
      remove_part_fields(goto_model);
    goto_programt body;
    for(const char *field : {"owner", "part", "split"})
    {
      if(!parts && std::string{field} != "owner")
        continue;
      const string_constantt name{field};
      body.add(goto_programt::make_function_call(code_function_callt{
        symbol_exprt{decl_id, decl_type},
        {typecast_exprt{
           address_of_exprt{index_exprt{name, from_integer(0, c_index_type())}},
           pointer_type(empty_typet{})},
         from_integer(0, unsigned_char_type())}}));
    }
    body.add(goto_programt::make_end_function());
    const irep_idt fields_id = "go::$owner_fields";
    if(!goto_model.symbol_table.has_symbol(fields_id))
    {
      symbolt symbol{fields_id, code_typet{{}, empty_typet{}}, "go"};
      symbol.base_name = "$owner_fields";
      goto_model.symbol_table.add(symbol);
    }
    goto_model.goto_functions.function_map[fields_id].body.swap(body);
  }
  // With --go-modular, a goroutine owns the objects it allocates (in the
  // program and in the models, not in the runtime, whose rt.self
  // allocates the goroutine's identity).
  if(goto_model.symbol_table.has_symbol("go::$modular"))
  {
    const symbolt &own_fresh = ns.lookup("go::cprover/rt.OwnFresh");
    const symbolt &havoc_received = ns.lookup("go::cprover/rt.HavocReceived");
    for(auto &f : goto_model.goto_functions.function_map)
    {
      const std::string id = id2string(f.first);
      if(
        id.rfind("go::", 0) != 0 || id.rfind("go::cprover/rt.", 0) == 0 ||
        id.rfind("go::$", 0) == 0)
      {
        continue;
      }
      goto_programt &body = f.second.body;
      for(auto it = body.instructions.begin(); it != body.instructions.end();
          ++it)
      {
        if(!it->is_assign())
          continue;
        const exprt *rhs = &it->assign_rhs();
        while(rhs->id() == ID_typecast)
          rhs = &to_typecast_expr(*rhs).op();
        if(
          rhs->id() != ID_side_effect ||
          to_side_effect_expr(*rhs).get_statement() != ID_allocate ||
          rhs->get_bool(ID_C_go_runtime_access))
        {
          continue;
        }
        // (the objects of a received value: another goroutine's)
        code_function_callt call{
          rhs->get_bool(ID_C_go_received) ? havoc_received.symbol_expr()
                                          : own_fresh.symbol_expr(),
          {typecast_exprt::conditional_cast(it->assign_lhs(), void_pointer)}};
        it = body.insert_after(
          it, goto_programt::make_function_call(call, it->source_location()));
      }
    }
  }
  goto_model.goto_functions.update();
}
