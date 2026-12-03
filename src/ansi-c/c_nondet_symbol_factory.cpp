/*******************************************************************\

Module: C Nondet Symbol Factory

Author: Diffblue Ltd.

\*******************************************************************/

/// \file
/// C Nondet Symbol Factory

#include "c_nondet_symbol_factory.h"

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/config.h>
#include <util/cprover_prefix.h>
#include <util/exception_utils.h>
#include <util/fresh_symbol.h>
#include <util/namespace.h>
#include <util/nondet_bool.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/symbol.h>
#include <util/symbol_table_base.h>

#include <goto-programs/goto_functions.h>

#include "allocate_objects.h"
#include "c_object_factory_parameters.h"
#include "expr2c.h"

/// Returns true if objects of type \p type have no known size: incomplete
/// struct and union types and arrays whose size is not a constant, such as
/// `int[]` or a variable-length array type.
/// \param type: a type
/// \param ns: namespace to follow struct and union tags
/// \return true if the size of \p type is not known
static bool has_unknown_size(const typet &type, const namespacet &ns)
{
  if(type.id() == ID_array)
    return !to_array_type(type).size().is_constant();
  else if(type.id() == ID_struct_tag)
    return ns.follow_tag(to_struct_tag_type(type)).is_incomplete();
  else if(type.id() == ID_union_tag)
    return ns.follow_tag(to_union_tag_type(type)).is_incomplete();
  else
    return false;
}

void symbol_factoryt::allocate_unknown_size_object(
  code_blockt &assignments,
  const exprt &expr,
  const typet &base_type)
{
  // A caller may pass an object of any size: allocate an array with a nondet
  // number of elements, of the element type of an array of unknown size, or
  // of char for an incomplete struct or union (whose objects C code can only
  // access after a cast).
  const typet element_type = base_type.id() == ID_array
                               ? to_array_type(base_type).element_type()
                               : char_type();
  const auto element_size = pointer_offset_size(element_type, ns);
  if(!element_size.has_value() || element_size->get() <= 0)
  {
    throw invalid_input_exceptiont{
      "cannot create an object for '" + expr2c(expr, ns) +
      "' to point to: the size of the elements of '" + type2c(base_type, ns) +
      "' is not known; write a harness function that passes a suitable "
      "object and use it as entry point"};
  }

  // The number of elements is declared, but never assigned, so its value is
  // nondet, and it is the value that the type of the array declared below
  // uses. It is at least 1 (C11 6.2.6.1p2, 6.7.6.2p5), and the object must
  // fit in the address space.
  const symbol_exprt size =
    allocate_objects.allocate_automatic_local_object(size_type(), "size");
  const symbolt *max_malloc_size =
    symbol_table.lookup(CPROVER_PREFIX "max_malloc_size");
  const exprt max_size =
    max_malloc_size ? typecast_exprt::conditional_cast(
                        max_malloc_size->symbol_expr(), size_type())
                    : from_integer(config.max_malloc_size(), size_type());

  code_assumet assume_size{and_exprt{
    binary_relation_exprt{size, ID_ge, from_integer(1, size_type())},
    binary_relation_exprt{
      size,
      ID_le,
      div_exprt{max_size, from_integer(element_size->get(), size_type())}}}};
  assume_size.add_source_location() = loc;
  assignments.add(std::move(assume_size));

  // The array is not assigned: declared and dynamically allocated objects
  // have nondet contents. (Elements that are pointers or _Bool are thus
  // unconstrained, unlike those of arrays of known size.)
  if(lifetime == lifetimet::AUTOMATIC_LOCAL)
  {
    allocate_objects.allocate_object(
      assignments, expr, array_typet{element_type, size}, lifetime);
  }
  else
  {
    // Allocate the array dynamically (objects of static lifetime cannot have
    // a variable size), through a pointer to its first element rather than
    // a pointer of variably modified type.
    const symbol_exprt malloc_site =
      allocate_objects.allocate_automatic_local_object(
        pointer_type(element_type), "malloc_site");
    assignments.add(make_allocate_code(
      malloc_site,
      mult_exprt{size, from_integer(element_size->get(), size_type())}));
    code_frontend_assignt assign_pointer{
      expr, typecast_exprt::conditional_cast(malloc_site, expr.type())};
    assign_pointer.add_source_location() = loc;
    assignments.add(std::move(assign_pointer));
  }
}

/// Creates a nondet for expr, including calling itself recursively to make
/// appropriate symbols to point to if expr is a pointer.
/// \param assignments: The code block to add code to
/// \param expr: The expression which we are generating a non-determinate value
///   for
/// \param depth number of pointers followed so far during initialisation
/// \param recursion_set names of structs seen so far on current pointer chain
/// \param assign_const Indicates whether const objects should be nondet
///   initialized
void symbol_factoryt::gen_nondet_init(
  code_blockt &assignments,
  const exprt &expr,
  const std::size_t depth,
  recursion_sett recursion_set,
  const bool assign_const)
{
  const typet &type = expr.type();

  if(!assign_const && expr.type().get_bool(ID_C_constant))
  {
    return;
  }

  if(type.id()==ID_pointer)
  {
    // dereferenced type
    const pointer_typet &pointer_type=to_pointer_type(type);
    const typet &base_type = pointer_type.base_type();

    if(base_type.id() == ID_code)
    {
      // Handle the pointer-to-code case separately:
      // leave as nondet_ptr to allow `remove_function_pointers`
      // to replace the pointer.
      assignments.add(code_frontend_assignt{
        expr, side_effect_expr_nondett{pointer_type, loc}});
      return;
    }

    if(base_type.id() == ID_struct_tag)
    {
      const irep_idt struct_tag =
        to_struct_tag_type(base_type).get_identifier();

      if(
        recursion_set.find(struct_tag) != recursion_set.end() &&
        depth >= object_factory_params.max_nondet_tree_depth)
      {
        assignments.add(
          code_frontend_assignt{expr, null_pointer_exprt{pointer_type}, loc});

        return;
      }
    }

    code_blockt non_null_inst;

    if(has_unknown_size(base_type, ns))
    {
      allocate_unknown_size_object(non_null_inst, expr, base_type);
    }
    else
    {
      typet object_type = base_type;
      if(object_type.id() == ID_empty)
        object_type = char_type();

      exprt init_expr = allocate_objects.allocate_object(
        non_null_inst, expr, object_type, lifetime);

      gen_nondet_init(non_null_inst, init_expr, depth + 1, recursion_set, true);
    }

    if(depth < object_factory_params.min_null_tree_depth)
    {
      // Add the following code to assignments:
      // <expr> = <aoe>;
      assignments.append(non_null_inst);
    }
    else
    {
      // Add the following code to assignments:
      //           IF !NONDET(_Bool) THEN GOTO <label1>
      //           <expr> = <null pointer>
      //           GOTO <label2>
      // <label1>: <expr> = &tmp$<temporary_counter>;
      //           <code from recursive call to gen_nondet_init() with
      //             tmp$<temporary_counter>>
      // And the next line is labelled label2
      const code_frontend_assignt set_null_inst{
        expr, null_pointer_exprt{pointer_type}, loc};

      code_ifthenelset null_check(
        side_effect_expr_nondett(bool_typet(), loc),
        std::move(set_null_inst),
        std::move(non_null_inst));

      assignments.add(std::move(null_check));
    }
  }
  else if(type.id() == ID_struct_tag)
  {
    const auto &struct_tag_type = to_struct_tag_type(type);

    const irep_idt struct_tag = struct_tag_type.get_identifier();

    recursion_set.insert(struct_tag);

    const auto &struct_type = to_struct_type(ns.follow_tag(struct_tag_type));

    for(const auto &component : struct_type.components())
    {
      const typet &component_type = component.type();

      if(!assign_const && component_type.get_bool(ID_C_constant))
      {
        continue;
      }

      const irep_idt name = component.get_name();

      member_exprt me(expr, name, component_type);
      me.add_source_location() = loc;

      gen_nondet_init(assignments, me, depth, recursion_set, assign_const);
    }
  }
  else if(type.id() == ID_array)
  {
    gen_nondet_array_init(assignments, expr, depth, recursion_set);
  }
  else
  {
    // If type is a ID_c_bool then add the following code to assignments:
    //   <expr> = NONDET(_BOOL);
    // Else add the following code to assignments:
    //   <expr> = NONDET(type);
    exprt rhs = type.id() == ID_c_bool ? get_nondet_bool(type, loc)
                                       : side_effect_expr_nondett(type, loc);
    code_frontend_assignt assign(expr, rhs);
    assign.add_source_location()=loc;

    assignments.add(std::move(assign));
  }
}

void symbol_factoryt::gen_nondet_array_init(
  code_blockt &assignments,
  const exprt &expr,
  std::size_t depth,
  const recursion_sett &recursion_set)
{
  auto const &array_type = to_array_type(expr.type());
  const auto &size = array_type.size();
  PRECONDITION(size.is_constant());
  auto const array_size = numeric_cast<mp_integer>(to_constant_expr(size));
  DATA_INVARIANT(
    array_size.has_value() && *array_size >= 0,
    "Arrays should have positive size");
  for(mp_integer index = 0; index < *array_size; ++index)
  {
    gen_nondet_init(
      assignments,
      index_exprt(expr, from_integer(index, size_type())),
      depth,
      recursion_set);
  }
}

/// Creates a symbol and generates code so that it can vary over all possible
/// values for its type. For pointers this involves allocating symbols which it
/// can point to.
/// \param init_code: The code block to add generated code to
/// \param symbol_table: The symbol table
/// \param base_name: The name to use for the symbol created
/// \param type: The type for the symbol created
/// \param loc: The location to assign to generated code
/// \param object_factory_parameters: configuration parameters for the object
///   factory
/// \param lifetime: Lifetime of the allocated object (AUTOMATIC_LOCAL,
///   STATIC_GLOBAL, or DYNAMIC)
/// \return Returns the symbol_exprt for the symbol created
symbol_exprt c_nondet_symbol_factory(
  code_blockt &init_code,
  symbol_table_baset &symbol_table,
  const irep_idt base_name,
  const typet &type,
  const source_locationt &loc,
  const c_object_factory_parameterst &object_factory_parameters,
  const lifetimet lifetime)
{
  const symbolt &main_symbol = get_fresh_aux_symbol(
    type,
    id2string(goto_functionst::entry_point()),
    id2string(base_name),
    loc,
    ID_C,
    symbol_table);
  symbol_exprt main_symbol_expr=main_symbol.symbol_expr();

  symbol_factoryt state(
    symbol_table,
    loc,
    goto_functionst::entry_point(),
    object_factory_parameters,
    lifetime);

  code_blockt assignments;
  state.gen_nondet_init(assignments, main_symbol_expr);

  state.add_created_symbol(main_symbol);
  state.declare_created_symbols(init_code);

  init_code.append(assignments);

  state.mark_created_symbols_as_input(init_code);

  return main_symbol_expr;
}
