/*******************************************************************\

Module: ANSI-C Conversion / Type Checking

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

/// \file
/// ANSI-C Conversion / Type Checking

#include "c_typecheck_base.h"

#include <util/c_types.h>
#include <util/config.h>
#include <util/cprover_prefix.h>
#include <util/expr_util.h>
#include <util/mathematical_expr.h>
#include <util/std_types.h>
#include <util/symbol_table_base.h>

#include <goto-programs/name_mangler.h>

#include "ansi_c_declaration.h"
#include "c_qualifiers.h"
#include "c_storage_spec.h"
#include "c_typecast.h"
#include "expr2c.h"

std::string c_typecheck_baset::to_string(const exprt &expr)
{
  return expr2c(expr, *this);
}

std::string c_typecheck_baset::to_string(const typet &type)
{
  return type2c(type, *this);
}

void c_typecheck_baset::move_symbol(symbolt &symbol, symbolt *&new_symbol)
{
  symbol.mode=mode;
  symbol.module=module;

  if(symbol_table.move(symbol, new_symbol))
  {
    error().source_location=symbol.location;
    error() << "failed to move symbol '" << symbol.name << "' into symbol table"
            << eom;
    throw 0;
  }
}

void c_typecheck_baset::typecheck_symbol(symbolt &symbol)
{
  bool is_function=symbol.type.id()==ID_code;

  // set a few flags
  symbol.is_lvalue=!symbol.is_type && !symbol.is_macro;

  irep_idt root_name=symbol.base_name;
  irep_idt new_name=symbol.name;

  if(symbol.is_file_local)
  {
    // file-local stuff -- stays as is
    // collisions are resolved during linking
  }
  else if(symbol.is_extern && !is_function)
  {
    // variables marked as "extern" go into the global namespace
    // and have static lifetime
    new_name=root_name;
    symbol.is_static_lifetime=true;

    if(symbol.value.is_not_nil() && !symbol.is_macro)
    {
      // According to the C standard this should be an error, but at least some
      // versions of Visual Studio insist to use this in their C library, and
      // GCC just warns as well.
      warning().source_location = symbol.value.find_source_location();
      warning() << quote_begin << "extern" << quote_end << " symbol "
                << quote_begin << new_name << quote_end
                << " should not have an initializer" << eom;
    }
  }
  else if(!is_function && symbol.value.id()==ID_code)
  {
    error().source_location=symbol.value.find_source_location();
    error() << "only functions can have a function body" << eom;
    throw 0;
  }

  // set the pretty name
  if(symbol.is_type && symbol.type.id() == ID_struct)
  {
    symbol.pretty_name="struct "+id2string(symbol.base_name);
  }
  else if(symbol.is_type && symbol.type.id() == ID_union)
  {
    symbol.pretty_name="union "+id2string(symbol.base_name);
  }
  else if(symbol.is_type && symbol.type.id() == ID_c_enum)
  {
    symbol.pretty_name="enum "+id2string(symbol.base_name);
  }
  else
  {
    symbol.pretty_name=new_name;
  }

  if(!symbol.is_type && !symbol.is_extern && symbol.type.id() == ID_empty)
  {
    error().source_location = symbol.location;
    error() << "void-typed symbol not permitted" << eom;
    throw 0;
  }

  // see if we have it already
  symbol_table_baset::symbolst::const_iterator old_it =
    symbol_table.symbols.find(symbol.name);

  if(old_it==symbol_table.symbols.end())
  {
    // just put into symbol_table
    symbolt *new_symbol;
    move_symbol(symbol, new_symbol);

    typecheck_new_symbol(*new_symbol);
  }
  else
  {
    if(old_it->second.is_type!=symbol.is_type)
    {
      error().source_location=symbol.location;
      error() << "redeclaration of '" << symbol.display_name()
              << "' as a different kind of symbol" << eom;
      throw 0;
    }

    symbolt &existing_symbol = symbol_table.get_writeable_ref(symbol.name);
    if(symbol.is_type)
      typecheck_redefinition_type(existing_symbol, symbol);
    else
    {
      if(
        (!old_it->second.is_static_lifetime || !symbol.is_static_lifetime) &&
        symbol.type.id() != ID_code)
      {
        error().source_location = symbol.location;
        error() << "redeclaration of '" << symbol.display_name()
                << "' with no linkage" << eom;
        throw 0;
      }

      typecheck_redefinition_non_type(existing_symbol, symbol);
    }
  }
}

void c_typecheck_baset::typecheck_new_symbol(symbolt &symbol)
{
  if(symbol.is_parameter)
    adjust_function_parameter(symbol.type);

  // check initializer, if needed

  if(symbol.type.id()==ID_code)
  {
    if(symbol.value.is_not_nil() &&
       !symbol.is_macro)
    {
      typecheck_function_body(symbol);
    }
    else if(
      symbol.is_macro ||
      !to_code_with_contract_type(symbol.type).has_contract())
    {
      // we don't need the identifiers
      for(auto &parameter : to_code_type(symbol.type).parameters())
        parameter.set_identifier(irep_idt());
    }
  }
  else if(!symbol.is_macro)
  {
    // check the initializer
    do_initializer(symbol);
  }
}

void c_typecheck_baset::typecheck_redefinition_type(
  symbolt &old_symbol,
  symbolt &new_symbol)
{
  const typet &final_old = old_symbol.type;
  const typet &final_new = new_symbol.type;

  // see if we had something incomplete before
  if(
    (final_old.id() == ID_struct &&
     to_struct_type(final_old).is_incomplete()) ||
    (final_old.id() == ID_union && to_union_type(final_old).is_incomplete()) ||
    (final_old.id() == ID_c_enum && to_c_enum_type(final_old).is_incomplete()))
  {
    // is the new one complete?
    if(
      final_new.id() == final_old.id() &&
      ((final_new.id() == ID_struct &&
        !to_struct_type(final_new).is_incomplete()) ||
       (final_new.id() == ID_union &&
        !to_union_type(final_new).is_incomplete()) ||
       (final_new.id() == ID_c_enum &&
        !to_c_enum_type(final_new).is_incomplete())))
    {
      // overwrite location
      old_symbol.location=new_symbol.location;

      // move body
      old_symbol.type.swap(new_symbol.type);
    }
    else if(new_symbol.type.id()==old_symbol.type.id())
      return; // ignore
    else
    {
      error().source_location=new_symbol.location;
      error() << "conflicting definition of type symbol '"
              << new_symbol.display_name() << '\'' << eom;
      throw 0;
    }
  }
  else
  {
    // see if new one is just a tag
    if(
      (final_new.id() == ID_struct &&
       to_struct_type(final_new).is_incomplete()) ||
      (final_new.id() == ID_union &&
       to_union_type(final_new).is_incomplete()) ||
      (final_new.id() == ID_c_enum &&
       to_c_enum_type(final_new).is_incomplete()))
    {
      if(final_old.id() == final_new.id())
      {
        // just ignore silently
      }
      else
      {
        // arg! new tag type
        error().source_location=new_symbol.location;
        error() << "conflicting definition of tag symbol '"
                << new_symbol.display_name() << '\'' << eom;
        throw 0;
      }
    }
    else if(config.ansi_c.os==configt::ansi_ct::ost::OS_WIN &&
            final_new.id()==ID_c_enum && final_old.id()==ID_c_enum)
    {
      // under Windows, ignore this silently;
      // MSC doesn't think this is a problem, but GCC complains.
    }
    else if(
      config.ansi_c.os == configt::ansi_ct::ost::OS_WIN &&
      final_new.id() == ID_pointer && final_old.id() == ID_pointer &&
      to_pointer_type(final_new).base_type().id() == ID_c_enum &&
      to_pointer_type(final_old).base_type().id() == ID_c_enum)
    {
      // under Windows, ignore this silently;
      // MSC doesn't think this is a problem, but GCC complains.
    }
    else
    {
      // see if it changed
      if(new_symbol.type != old_symbol.type)
      {
        error().source_location=new_symbol.location;
        error() << "type symbol '" << new_symbol.display_name()
                << "' defined twice:\n"
                << "Original: " << to_string(old_symbol.type) << "\n"
                << "     New: " << to_string(new_symbol.type) << eom;
        throw 0;
      }
    }
  }
}

void c_typecheck_baset::typecheck_redefinition_non_type(
  symbolt &old_symbol,
  symbolt &new_symbol)
{
  const typet &final_old = old_symbol.type;
  const typet &initial_new = new_symbol.type;

  if(
    final_old.id() == ID_array &&
    to_array_type(final_old).size().is_not_nil() &&
    initial_new.id() == ID_array &&
    to_array_type(initial_new).size().is_nil() &&
    to_array_type(final_old).element_type() ==
      to_array_type(initial_new).element_type())
  {
    // this is ok, just use old type
    new_symbol.type=old_symbol.type;
  }
  else if(
    final_old.id() == ID_array && to_array_type(final_old).size().is_nil() &&
    initial_new.id() == ID_array &&
    to_array_type(initial_new).size().is_not_nil() &&
    to_array_type(final_old).element_type() ==
      to_array_type(initial_new).element_type())
  {
    // update the type to enable the use of sizeof(x) on the
    // right-hand side of a definition of x
    old_symbol.type=new_symbol.type;
  }

  // do initializer, this may change the type
  if(new_symbol.type.id() != ID_code && !new_symbol.is_macro)
    do_initializer(new_symbol);

  const typet &final_new = new_symbol.type;

  // K&R stuff?
  if(old_symbol.type.id()==ID_KnR)
  {
    // check the type
    if(final_new.id()==ID_code)
    {
      error().source_location=new_symbol.location;
      error() << "function type not allowed for K&R function parameter"
              << eom;
      throw 0;
    }

    // fix up old symbol -- we now got the type
    old_symbol.type=new_symbol.type;
    return;
  }

  if(final_new.id()==ID_code)
  {
    if(final_old.id()!=ID_code)
    {
      error().source_location=new_symbol.location;
      error() << "function symbol '" << new_symbol.display_name()
              << "' redefined with a different type:\n"
              << "Original: " << to_string(old_symbol.type) << "\n"
              << "     New: " << to_string(new_symbol.type) << eom;
      throw 0;
    }

    code_typet &old_ct=to_code_type(old_symbol.type);
    code_typet &new_ct=to_code_type(new_symbol.type);

    if(
      old_ct.return_type() != new_ct.return_type() &&
      !old_ct.get_bool(ID_C_incomplete) &&
      new_ct.return_type().id() != ID_constructor &&
      new_ct.return_type().id() != ID_destructor)
    {
      if(
        old_ct.return_type().id() == ID_constructor ||
        old_ct.return_type().id() == ID_destructor)
      {
        new_ct = old_ct;
      }
      else
      {
        throw invalid_source_file_exceptiont{
          "function symbol '" + id2string(new_symbol.display_name()) +
            "' redefined with a different type:\n" +
            "Original: " + to_string(old_symbol.type) + "\n" +
            "     New: " + to_string(new_symbol.type),
          new_symbol.location};
      }
    }
    const bool inlined = old_ct.get_inlined() || new_ct.get_inlined();

    if(old_ct.has_ellipsis() && !new_ct.has_ellipsis())
      old_ct=new_ct;
    else if(!old_ct.has_ellipsis() && new_ct.has_ellipsis())
    {
      if(to_code_with_contract_type(new_ct).has_contract())
      {
        error().source_location = new_symbol.location;
        error() << "code contract on incomplete function re-declaration" << eom;
        throw 0;
      }
      new_ct=old_ct;
    }

    if(inlined)
    {
      old_ct.set_inlined(true);
      new_ct.set_inlined(true);
    }

    // do body

    if(new_symbol.value.is_not_nil())
    {
      if(old_symbol.value.is_not_nil())
      {
        // gcc allows re-definition if the first
        // definition is marked as "extern inline"

        if(
          old_ct.get_inlined() &&
          (config.ansi_c.mode == configt::ansi_ct::flavourt::GCC ||
           config.ansi_c.mode == configt::ansi_ct::flavourt::CLANG ||
           config.ansi_c.mode == configt::ansi_ct::flavourt::ARM ||
           config.ansi_c.mode == configt::ansi_ct::flavourt::VISUAL_STUDIO))
        {
          // overwrite "extern inline" properties
          old_symbol.is_extern=new_symbol.is_extern;
          old_symbol.is_file_local=new_symbol.is_file_local;

          // remove parameter declarations to avoid conflicts
          for(const auto &old_parameter : old_ct.parameters())
          {
            const irep_idt &identifier = old_parameter.get_identifier();

            symbol_table_baset::symbolst::const_iterator p_s_it =
              symbol_table.symbols.find(identifier);
            if(p_s_it!=symbol_table.symbols.end())
              symbol_table.erase(p_s_it);
          }
        }
        else
        {
          error().source_location=new_symbol.location;
          error() << "function body '" << new_symbol.display_name()
                  << "' defined twice" << eom;
          throw 0;
        }
      }
      else if(inlined)
      {
        // preserve "extern inline" properties
        old_symbol.is_extern=new_symbol.is_extern;
        old_symbol.is_file_local=new_symbol.is_file_local;
      }
      else if(new_symbol.is_weak)
      {
        // weak symbols
        old_symbol.is_weak=true;
      }

      if(new_symbol.is_macro)
        old_symbol.is_macro=true;
      else
        typecheck_function_body(new_symbol);

      // overwrite location
      old_symbol.location=new_symbol.location;

      // move body
      old_symbol.value.swap(new_symbol.value);

      // overwrite type (because of parameter names)
      old_symbol.type=new_symbol.type;
    }
    else if(to_code_with_contract_type(new_ct).has_contract())
    {
      // overwrite type to add contract, but keep the old parameter identifiers
      // (if any)
      auto new_parameters_it = new_ct.parameters().begin();
      for(auto &p : old_ct.parameters())
      {
        if(new_parameters_it != new_ct.parameters().end())
        {
          new_parameters_it->set_identifier(p.get_identifier());
          ++new_parameters_it;
        }
      }

      old_symbol.type = new_symbol.type;
    }

    return;
  }

  if(final_old!=final_new)
  {
    if(
      final_old.id() == ID_array && to_array_type(final_old).size().is_nil() &&
      final_new.id() == ID_array &&
      to_array_type(final_new).size().is_not_nil() &&
      to_array_type(final_old).element_type() ==
        to_array_type(final_new).element_type())
    {
      old_symbol.type=new_symbol.type;
    }
    else if(
      final_old.id() == ID_pointer &&
      to_pointer_type(final_old).base_type().id() == ID_code &&
      to_code_type(to_pointer_type(final_old).base_type()).has_ellipsis() &&
      final_new.id() == ID_pointer &&
      to_pointer_type(final_new).base_type().id() == ID_code)
    {
      // to allow
      // int (*f) ();
      // int (*f) (int)=0;
      old_symbol.type=new_symbol.type;
    }
    else if(
      final_old.id() == ID_pointer &&
      to_pointer_type(final_old).base_type().id() == ID_code &&
      final_new.id() == ID_pointer &&
      to_pointer_type(final_new).base_type().id() == ID_code &&
      to_code_type(to_pointer_type(final_new).base_type()).has_ellipsis())
    {
      // to allow
      // int (*f) (int)=0;
      // int (*f) ();
    }
    else if(
      final_old.id() == ID_struct_tag && final_new.id() == ID_struct_tag &&
      is_instantiation_of_flexible_array(
        follow_tag(to_struct_tag_type(final_old)),
        follow_tag(to_struct_tag_type(final_new))))
    {
      old_symbol.type = new_symbol.type;
    }
    else
    {
      error().source_location=new_symbol.location;
      error() << "symbol '" << new_symbol.display_name()
              << "' redefined with a different type:\n"
              << "Original: " << to_string(old_symbol.type) << "\n"
              << "     New: " << to_string(new_symbol.type) << eom;
      throw 0;
    }
  }
  else // finals are equal
  {
  }

  // do value
  if(new_symbol.value.is_not_nil())
  {
    // see if we already have one
    if(old_symbol.value.is_not_nil())
    {
      if(
        new_symbol.is_macro && final_new.id() == ID_c_enum &&
        old_symbol.value.is_constant() && new_symbol.value.is_constant() &&
        old_symbol.value.get(ID_value) == new_symbol.value.get(ID_value))
      {
        // ignore
      }
      else
      {
        warning().source_location = new_symbol.value.find_source_location();
        warning() << "symbol '" << new_symbol.display_name()
                  << "' already has an initial value" << eom;
      }
    }
    else
    {
      old_symbol.value=new_symbol.value;
      old_symbol.type=new_symbol.type;
      old_symbol.is_macro=new_symbol.is_macro;
    }
  }

  // take care of some flags
  if(old_symbol.is_extern && !new_symbol.is_extern)
    old_symbol.location=new_symbol.location;

  old_symbol.is_extern=old_symbol.is_extern && new_symbol.is_extern;

  // We should likely check is_volatile and
  // is_thread_local for consistency. GCC complains if these
  // mismatch.
}

void c_typecheck_baset::typecheck_function_body(symbolt &symbol)
{
  if(symbol.value.id() != ID_code)
  {
    error().source_location = symbol.location;
    error() << "function '" << symbol.name << "' is initialized with "
            << symbol.value.id() << eom;
    throw 0;
  }

  code_typet &code_type = to_code_type(symbol.type);

  // A function body may contain nested function definitions (a GCC extension).
  // Each such nested function is type-checked by a recursive call to this
  // method while we are part-way through the enclosing function's body. That
  // recursion would otherwise clobber the enclosing function's per-function
  // state, so we save it here and restore it once the (possibly nested)
  // function body has been checked. In particular:
  //  * return_type, so that a `return` in the enclosing body after a nested
  //    function with a different return type is checked against the enclosing
  //    function's type (the C++ front-end does the same, see
  //    cpp_typecheckt::typecheck_function_body); and
  //  * labels_used/labels_defined, so that a label defined before a nested
  //    function definition is still visible to a `goto` after it.
  const typet old_return_type = return_type;
  const std::map<irep_idt, source_locationt> old_labels_used = labels_used;
  const std::map<irep_idt, source_locationt> old_labels_defined =
    labels_defined;

  // reset labels
  labels_used.clear();
  labels_defined.clear();

  // A function declaration int foo(); does not specify the parameter list, but
  // a function definition int foo() { ... } does fix the parameter list to be
  // empty.
  if(code_type.parameters().empty() && code_type.has_ellipsis())
    code_type.remove_ellipsis();

  // fix type
  symbol.value.type()=code_type;

  // set return type
  return_type=code_type.return_type();

  // Add the parameter declarations into the symbol table
  add_parameters_to_symbol_table(symbol);

  // typecheck the body code
  function_type = code_type;
  typecheck_code(to_code(symbol.value));
  function_type.reset();

  // check the labels
  for(const auto &label : labels_used)
  {
    if(labels_defined.find(label.first) == labels_defined.end())
    {
      error().source_location = label.second;
      error() << "branching label '" << label.first
              << "' is not defined in function" << eom;
      throw 0;
    }
  }

  // restore the enclosing function's state (see above); this is only relevant
  // when this body was a nested function definition, but is harmless otherwise
  return_type = old_return_type;
  labels_used = old_labels_used;
  labels_defined = old_labels_defined;
}

void c_typecheck_baset::apply_asm_label(
  const irep_idt &asm_label,
  symbolt &symbol)
{
  const irep_idt orig_name=symbol.name;

  // restrict renaming to functions and global variables;
  // procedure-local ones would require fixing the scope, as we
  // do for parameters below
  if(!asm_label.empty() &&
     !symbol.is_type &&
     (symbol.type.id()==ID_code || symbol.is_static_lifetime))
  {
    symbol.name=asm_label;
    symbol.base_name=asm_label;
    // asm renaming may be combined with varied return types - make sure the
    // actual definition sets the final type
    if(symbol.type.id() == ID_code)
      symbol.type.set(ID_C_incomplete, true);
  }

  if(symbol.name!=orig_name)
  {
    if(!asm_label_map.insert(
        std::make_pair(orig_name, asm_label)).second)
    {
      if(asm_label_map[orig_name]!=asm_label)
      {
        error().source_location=symbol.location;
        error() << "replacing asm renaming " << asm_label_map[orig_name]
                << " by " << asm_label << eom;
        throw 0;
      }
    }
  }
  else if(asm_label.empty())
  {
    asm_label_mapt::const_iterator entry=
      asm_label_map.find(symbol.name);
    if(entry!=asm_label_map.end())
    {
      symbol.name=entry->second;
      symbol.base_name=entry->second;
    }
  }

  if(symbol.name!=orig_name &&
     symbol.type.id()==ID_code &&
     symbol.value.is_not_nil() && !symbol.is_macro)
  {
    const code_typet &code_type=to_code_type(symbol.type);

    for(const auto &p : code_type.parameters())
    {
      const irep_idt &p_bn = p.get_base_name();
      if(p_bn.empty())
        continue;

      irep_idt p_id=id2string(orig_name)+"::"+id2string(p_bn);
      irep_idt p_new_id=id2string(symbol.name)+"::"+id2string(p_bn);

      if(!asm_label_map.insert(
          std::make_pair(p_id, p_new_id)).second)
      {
        CHECK_RETURN(asm_label_map[p_id] == p_new_id);
      }
    }
  }
}

void c_typecheck_baset::check_history_expr_return_value(
  const exprt &expr,
  std::string &clause_type)
{
  disallow_subexpr_by_id(
    expr, ID_old, CPROVER_PREFIX "old is not allowed in " + clause_type + ".");
  disallow_subexpr_by_id(
    expr,
    ID_loop_entry,
    CPROVER_PREFIX "loop_entry is not allowed in " + clause_type + ".");

  const irep_idt id = CPROVER_PREFIX "return_value";
  auto pred = [&](const exprt &expr) {
    if(!can_cast_expr<symbol_exprt>(expr))
      return false;

    return to_symbol_expr(expr).identifier() == id;
  };

  if(!has_subexpr(expr, pred))
    return;

  throw invalid_source_file_exceptiont(
    id2string(id) + " is not allowed in " + id2string(clause_type) + ".",
    expr.source_location());
}

void c_typecheck_baset::check_was_freed(
  const exprt &expr,
  std::string &clause_type)
{
  const irep_idt id = CPROVER_PREFIX "was_freed";

  auto pred = [&](const exprt &expr) {
    if(!can_cast_expr<symbol_exprt>(expr))
      return false;

    return to_symbol_expr(expr).identifier() == id;
  };

  if(has_subexpr(expr, pred))
  {
    throw invalid_source_file_exceptiont(
      id2string(id) + " is not allowed in " + clause_type + ".",
      expr.source_location());
  }
}

/// \return the `typeof` type that the parser created for a type to be
///   inferred from the initializer (see new_auto_type_declaration and
///   c23_auto_type_declaration in parser_static.inc), if \p type is or
///   contains one
static typet *find_auto_type(typet &type)
{
  if(type.id() == ID_typeof && !type.get(ID_C_auto_type).empty())
    return &type;
  else if(type.id() == ID_merged_type)
  {
    for(auto &subtype : to_type_with_subtypes(type).subtypes())
    {
      if(typet *auto_type = find_auto_type(subtype))
        return auto_type;
    }
  }

  return nullptr;
}

/// \return true if the type of a declarator, \p declarator_type, declares
///   more than a plain identifier with attributes: a pointer, an array or a
///   function
static bool has_declarator_type_constructor(const typet &declarator_type)
{
  if(declarator_type.id() == ID_merged_type)
  {
    for(const auto &subtype : to_type_with_subtypes(declarator_type).subtypes())
    {
      if(has_declarator_type_constructor(subtype))
        return true;
    }
    return false;
  }
  else
  {
    return declarator_type.id() == ID_frontend_pointer ||
           declarator_type.id() == ID_block_pointer ||
           declarator_type.id() == ID_array || declarator_type.id() == ID_code;
  }
}

void c_typecheck_baset::typecheck_inferred_type(
  ansi_c_declarationt &declaration,
  typet &auto_type)
{
  const irep_idt keyword = auto_type.get(ID_C_auto_type);
  const source_locationt source_location = auto_type.source_location();

  if(declaration.declarators().size() != 1)
  {
    throw errort().with_location(source_location)
      << "'" << keyword << "' may only be used with a single declarator";
  }

  ansi_c_declaratort &declarator = declaration.declarator();
  if(has_declarator_type_constructor(declarator.type()))
  {
    throw errort().with_location(source_location)
      << "'" << keyword << "' requires a plain identifier as declarator";
  }

  exprt &initializer = declarator.value();
  if(initializer.is_nil())
  {
    throw errort().with_location(source_location)
      << "'" << keyword << "' requires an initialized data declaration";
  }

  // C23 6.7.10p2 also permits "{ assignment-expression }", which GCC 15 and 16
  // and Clang 21 reject.
  if(initializer.id() == ID_initializer_list)
  {
    throw errort().with_location(initializer.source_location())
      << "'" << keyword << "' with a braced initializer is not supported";
  }

  // The initializer is type checked here, before the declared object, which
  // must not be used in its own initializer, and only once (it may contain
  // declarations, in statement expressions).
  typecheck_expr(initializer);

  // As in GCC, the inferred type is the type of the initializer after lvalue
  // conversion, which removes all qualifiers, and array to pointer conversion;
  // the type checker has already converted function designators to pointers.
  typet type = initializer.type();
  if(type.id() == ID_c_bit_field)
  {
    throw errort().with_location(source_location)
      << "'" << keyword << "' used with a bit-field initializer";
  }
  else if(type.id() == ID_array)
    type = pointer_type(to_array_type(type).element_type());
  else if(initializer.is_boolean() && !initializer.get_bool(ID_C_lvalue))
  {
    // relational, equality and logical operators have type int in C (C11
    // 6.5.8, 6.5.9, 6.5.13, 6.5.14), which the C front-end represents as
    // bool, as for typeof; an object declared as __CPROVER_bool keeps its
    // type
    type = signed_int_type();
  }
  else if(is_bitint_type(type))
  {
    // the value of an expression of bit-precise integer type may have the
    // type of the value (see bitint_value_type), objects have the type of
    // objects
    type = bitint_object_type(type);
  }

  c_qualifierst::clear(type);
  type.remove(ID_C_atomic);
  // an alignment that the declaration of the initializer (an object or a
  // member) requests is not part of its type, as for typeof
  remove_declaration_alignment(type);
  type.add_source_location() = source_location;

  already_typechecked_exprt::make_already_typechecked(initializer);

  auto_type = std::move(type);
  already_typechecked_typet::make_already_typechecked(auto_type);
}

/// Check whether \p type is a variable length array type (C11 6.7.6.2p4): an
/// array type whose size, or the size of one of whose element types, is not a
/// constant. \ref c_typecheck_baset::typecheck_array_type replaces such a size
/// by an auxiliary symbol, which is assigned the size when the declaration is
/// reached.
/// \param type: type to check, already type checked
/// \param ns: namespace to look up array size symbols
/// \return true if \p type is a variable length array type
static bool
is_variable_length_array_type(const typet &type, const namespacet &ns)
{
  if(type.id() != ID_array)
    return false;

  const array_typet &array_type = to_array_type(type);
  if(const auto size = expr_try_dynamic_cast<symbol_exprt>(array_type.size()))
  {
    const symbolt *size_symbol = nullptr;
    if(
      !ns.lookup(size->get_identifier(), size_symbol) &&
      size_symbol->is_auxiliary)
    {
      return true;
    }
  }

  return is_variable_length_array_type(array_type.element_type(), ns);
}

void c_typecheck_baset::typecheck_declaration(
  ansi_c_declarationt &declaration)
{
  if(declaration.get_is_static_assert())
  {
    codet code(ID_static_assert);
    code.add_source_location() = declaration.source_location();
    code.operands().swap(declaration.operands());
    typecheck_code(code);
  }
  else
  {
    if(typet *auto_type = find_auto_type(declaration.type()))
      typecheck_inferred_type(declaration, *auto_type);

    // get storage spec
    c_storage_spect c_storage_spec(declaration.type());

    // first typecheck the type of the declaration
    typecheck_type(declaration.type());

    // mark as 'already typechecked'
    already_typechecked_typet::make_already_typechecked(declaration.type());

    // Now do declarators, if any.
    for(auto &declarator : declaration.declarators())
    {
      c_storage_spect full_spec(declaration.full_type(declarator));
      full_spec|=c_storage_spec;

      if(full_spec.is_constexpr)
      {
        // C23 6.7.2p2: constexpr may appear with auto, register, or static
        const char *other = full_spec.is_typedef        ? "typedef"
                            : full_spec.is_extern       ? "extern"
                            : full_spec.is_thread_local ? "thread_local"
                                                        : nullptr;
        if(other != nullptr)
        {
          throw errort().with_location(declarator.source_location())
            << "'constexpr' used with '" << other << "'";
        }
      }

      declaration.set_is_inline(full_spec.is_inline);
      // C23 6.2.2p3: a constexpr object at file scope has internal linkage
      declaration.set_is_static(
        full_spec.is_static ||
        (full_spec.is_constexpr && declaration.get_is_global()));
      declaration.set_is_extern(full_spec.is_extern);
      declaration.set_is_thread_local(full_spec.is_thread_local);
      declaration.set_is_register(full_spec.is_register);
      declaration.set_is_typedef(full_spec.is_typedef);
      declaration.set_is_weak(full_spec.is_weak);

      symbolt symbol = declaration.to_symbol(declarator);
      current_symbol=symbol;

      // now check other half of type
      const std::size_t clean_code_size = clean_code.size();
      const bool old_vla_is_error = vla_of_static_symbol_is_error;
      vla_of_static_symbol_is_error = true;
      typecheck_type(symbol.type);
      vla_of_static_symbol_is_error = old_vla_is_error;
      apply_declaration_alignment(symbol.type, full_spec.is_typedef);

      // C11 6.7.6.2p2: an identifier with a variably modified type shall
      // have block scope or function prototype scope. At file scope, there
      // is no place for the code that computes the array sizes.
      if(
        declaration.get_is_global() && symbol.is_static_lifetime &&
        clean_code.size() != clean_code_size)
      {
        throw errort().with_location(symbol.location)
          << "variably modified type of '" << symbol.base_name
          << "' at file scope";
      }

      // C11 6.7.6.2p2: an object with static or thread storage duration
      // shall not have a variable length array type. typecheck_array_type
      // rejects array declarators of non-constant size for such an object,
      // but a typedef name or typeof can also denote a variable length array
      // type, which was type checked before.
      if(
        symbol.is_static_lifetime &&
        is_variable_length_array_type(symbol.type, *this))
      {
        throw errort().with_location(symbol.location)
          << "array size of static symbol '" << symbol.base_name
          << "' is not constant";
      }

      // The initializer of a C23 constexpr object is type checked once the
      // object has been declared, see typecheck_constexpr_object.
      exprt constexpr_initializer = nil_exprt{};
      if(full_spec.is_constexpr)
      {
        // C23 6.7.2p5: the declaration shall be a definition and shall have
        // an initializer
        if(symbol.type.id() == ID_code || symbol.value.is_nil())
        {
          throw errort().with_location(symbol.location)
            << "'constexpr' requires an initialized data declaration";
        }

        constexpr_initializer.swap(symbol.value);

        // C23 6.7.2p16: a const-qualification is implicitly added to the
        // object's type (and thus to the elements of an array)
        typet *element_type = &symbol.type;
        while(element_type->id() == ID_array)
          element_type = &to_array_type(*element_type).element_type();
        element_type->set(ID_C_constant, true);
      }

      if(!full_spec.alias.empty())
      {
        if(symbol.value.is_not_nil())
        {
          error().source_location=symbol.location;
          error() << "alias attribute cannot be used with a body"
                  << eom;
          throw 0;
        }

        // alias function need not have been declared yet, thus
        // can't lookup
        // also cater for renaming/placement in sections
        const auto &renaming_entry = asm_label_map.find(full_spec.alias);
        if(renaming_entry == asm_label_map.end())
          symbol.value = symbol_exprt::typeless(full_spec.alias);
        else
          symbol.value = symbol_exprt::typeless(renaming_entry->second);
        symbol.is_macro=true;
      }

      if(!full_spec.ifunc.empty())
      {
        if(symbol.type.id() != ID_code)
        {
          warning().source_location = symbol.location;
          warning() << "'ifunc' attribute ignored" << eom;
          full_spec.ifunc.clear();
        }
        else if(symbol.value.is_not_nil())
        {
          error().source_location = symbol.location;
          error() << "ifunc attribute cannot be used with a body" << eom;
          throw 0;
        }
      }

      // The resolver of a GNU indirect function that top-level assembler code
      // declares (`.type foo, %gnu_indirect_function`) is defined with the
      // assembler name of the indirect function, as in
      // `void *foo_resolver(void) __asm__("foo");`, while other declarations
      // of `foo` give the type of the indirect function. Keep the resolver's
      // C name, as it has no assembler name of its own.
      if(
        !full_spec.asm_label.empty() && symbol.type.id() == ID_code &&
        asm_indirect_functions.count(full_spec.asm_label) != 0)
      {
        indirect_functions.emplace(
          full_spec.asm_label,
          indirect_functiont{symbol.name, symbol.location});
        full_spec.asm_label.clear();
        symbol.is_file_local = true;
      }

      if(full_spec.is_used && symbol.is_file_local)
      {
        // GCC __attribute__((__used__)) - do not treat those as file-local, but
        // make sure the name is unique
        symbol.is_file_local = false;

        symbolt symbol_for_renaming = symbol;
        if(!full_spec.asm_label.empty())
          symbol_for_renaming.name = full_spec.asm_label;
        full_spec.asm_label = djb_manglert{}(
          symbol_for_renaming,
          id2string(symbol_for_renaming.location.get_file()));
      }

      if(full_spec.section.empty())
        apply_asm_label(full_spec.asm_label, symbol);
      else
      {
        // section name is not empty, do a bit of parsing
        std::string asm_name = id2string(full_spec.section);

        if(asm_name[0] == '.')
        {
          std::string::size_type primary_section = asm_name.find('.', 1);

          if(primary_section != std::string::npos)
            asm_name.resize(primary_section);
        }

        asm_name += "$$";

        if(!full_spec.asm_label.empty())
          asm_name+=id2string(full_spec.asm_label);
        else
          asm_name+=id2string(symbol.name);

        apply_asm_label(asm_name, symbol);
      }

      irep_idt identifier=symbol.name;
      declarator.set_name(identifier);

      // C23 6.7p12: GCC and Clang reject an underspecified declaration (such
      // as one with constexpr) of an identifier that is already declared in
      // the same scope
      if(full_spec.is_constexpr && symbol_table.has_symbol(identifier))
      {
        throw errort().with_location(symbol.location)
          << "redeclaration of '" << symbol.base_name
          << "' as a 'constexpr' object";
      }

      if(!full_spec.ifunc.empty())
      {
        indirect_functions[identifier] =
          indirect_functiont{full_spec.ifunc, symbol.location};
      }

      typecheck_symbol(symbol);

      // check the contract, if any
      symbolt &new_symbol = symbol_table.get_writeable_ref(identifier);

      if(full_spec.is_constexpr)
      {
        typecheck_constexpr_object(
          new_symbol, std::move(constexpr_initializer));
      }
      if(
        new_symbol.type.id() == ID_code &&
        to_code_with_contract_type(new_symbol.type).has_contract())
      {
        code_with_contract_typet code_type =
          to_code_with_contract_type(new_symbol.type);

        // ensure parameter declarations are available for type checking to
        // succeed
        binding_exprt::variablest temporary_parameter_symbols;

        const auto &return_type = code_type.return_type();
        if(return_type.id() != ID_empty)
        {
          parameter_map[CPROVER_PREFIX "return_value"] = return_type;
          temporary_parameter_symbols.emplace_back(
            CPROVER_PREFIX "return_value", return_type);
        }

        std::size_t anon_counter = 0;
        for(auto &p : code_type.parameters())
        {
          // may be anonymous
          if(p.get_base_name().empty())
            p.set_base_name("#anon" + std::to_string(anon_counter++));

          // produce identifier
          const irep_idt &base_name = p.get_base_name();
          irep_idt parameter_identifier =
            id2string(identifier) + "::" + id2string(base_name);

          p.set_identifier(parameter_identifier);

          PRECONDITION(
            parameter_map.find(parameter_identifier) == parameter_map.end());
          parameter_map[parameter_identifier] = p.type();
          temporary_parameter_symbols.emplace_back(
            parameter_identifier, p.type());
        }

        for(auto &c_requires : code_type.c_requires())
        {
          typecheck_expr(c_requires);
          implicit_typecast_bool(c_requires);
          std::string clause_type = "preconditions";
          check_history_expr_return_value(c_requires, clause_type);
          check_was_freed(c_requires, clause_type);
          lambda_exprt lambda{temporary_parameter_symbols, c_requires};
          lambda.add_source_location() = c_requires.source_location();
          c_requires.swap(lambda);
        }

        typecheck_spec_assigns(code_type.c_assigns());
        for(auto &assigns : code_type.c_assigns())
        {
          std::string clause_type = "assigns clauses";
          check_history_expr_return_value(assigns, clause_type);
          lambda_exprt lambda{temporary_parameter_symbols, assigns};
          lambda.add_source_location() = assigns.source_location();
          assigns.swap(lambda);
        }

        typecheck_spec_frees(code_type.c_frees());
        for(auto &frees : code_type.c_frees())
        {
          lambda_exprt lambda{temporary_parameter_symbols, frees};
          lambda.add_source_location() = frees.source_location();
          frees.swap(lambda);
        }

        for(auto &ensures : code_type.c_ensures())
        {
          typecheck_expr(ensures);
          implicit_typecast_bool(ensures);
          disallow_subexpr_by_id(
            ensures,
            ID_loop_entry,
            CPROVER_PREFIX "loop_entry is not allowed in postconditions.");
          lambda_exprt lambda{temporary_parameter_symbols, ensures};
          lambda.add_source_location() = ensures.source_location();
          ensures.swap(lambda);
        }

        for(const auto &parameter_sym : temporary_parameter_symbols)
          parameter_map.erase(parameter_sym.identifier());

        // create a contract symbol
        symbolt contract;
        contract.name = "contract::" + id2string(new_symbol.name);
        contract.base_name = new_symbol.base_name;
        contract.pretty_name = new_symbol.pretty_name;
        contract.is_property = true;
        contract.type = code_type;
        contract.mode = new_symbol.mode;
        contract.module = module;
        contract.location = new_symbol.location;

        auto entry = symbol_table.insert(std::move(contract));
        if(!entry.second)
        {
          error().source_location = new_symbol.location;
          error() << "contract '" << new_symbol.display_name()
                  << "' already set at " << entry.first.location.as_string()
                  << eom;
          throw 0;
        }

        // Remove the contract from the original symbol as we have created a
        // dedicated contract symbol.
        new_symbol.type.remove(ID_C_spec_assigns);
        new_symbol.type.remove(ID_C_spec_frees);
        new_symbol.type.remove(ID_C_spec_ensures);
        new_symbol.type.remove(ID_C_spec_requires);
      }
    }
  }
}

void c_typecheck_baset::add_parameters_to_symbol_table(symbolt &symbol)
{
  PRECONDITION(can_cast_type<code_typet>(symbol.type));

  code_typet &code_type = to_code_type(symbol.type);

  unsigned anon_counter = 0;

  // Add the parameter declarations into the symbol table.
  for(auto &p : code_type.parameters())
  {
    // may be anonymous
    if(p.get_base_name().empty())
    {
      irep_idt base_name = "#anon" + std::to_string(anon_counter++);
      p.set_base_name(base_name);
    }

    // produce identifier
    irep_idt base_name = p.get_base_name();
    irep_idt identifier = id2string(symbol.name) + "::" + id2string(base_name);

    p.set_identifier(identifier);

    parameter_symbolt p_symbol;

    p_symbol.type = p.type();
    p_symbol.name = identifier;
    p_symbol.base_name = base_name;
    p_symbol.location = p.source_location();

    symbolt *new_p_symbol;
    move_symbol(p_symbol, new_p_symbol);
  }
}

void c_typecheck_baset::typecheck_indirect_functions()
{
  // GCC's ifunc attribute and the STT_GNU_IFUNC symbol type: calls of an
  // indirect function go to the function that its resolver returns. The
  // dynamic loader (or, in a static executable, the start-up code) calls the
  // resolver once, when relocating the program, which is after loading its
  // static data and before running any constructor.
  for(const auto &entry : indirect_functions)
  {
    const irep_idt &name = entry.first;
    const indirect_functiont &indirect_function = entry.second;
    const source_locationt &source_location = indirect_function.source_location;

    // A symbol `name` that stems from declarations of the C identifier `name`
    // before an asm label gave that identifier another assembler name, as in
    // `int f(int); extern __typeof(f) f __asm__("g");`, does not declare
    // the symbol `name`.
    const auto relabelled = asm_label_map.find(name);
    symbolt *ifunc_symbol =
      relabelled != asm_label_map.end() && relabelled->second != name
        ? nullptr
        : symbol_table.get_writeable(name);
    if(ifunc_symbol == nullptr || ifunc_symbol->type.id() != ID_code)
    {
      // only top-level assembler code declares this indirect function
      warning().source_location = source_location;
      warning() << "the type of indirect function '" << name << "' (resolver '"
                << indirect_function.resolver
                << "') is not declared in this file: calls of '" << name
                << "' have no body" << eom;
      continue;
    }

    if(ifunc_symbol->value.is_not_nil())
    {
      error().source_location = ifunc_symbol->location;
      error() << "'" << name
              << "' is defined both normally and as an indirect function"
              << eom;
      throw 0;
    }

    const symbolt *resolver = symbol_table.lookup(indirect_function.resolver);
    if(resolver == nullptr)
    {
      const auto renamed = asm_label_map.find(indirect_function.resolver);
      if(renamed != asm_label_map.end())
        resolver = symbol_table.lookup(renamed->second);
    }

    if(
      resolver == nullptr || resolver->type.id() != ID_code ||
      resolver->value.is_nil())
    {
      error().source_location = source_location;
      error() << "resolver '" << indirect_function.resolver
              << "' of indirect function '" << name
              << "' is not defined in this file" << eom;
      throw 0;
    }

    const code_typet &resolver_type = to_code_type(resolver->type);
    if(resolver_type.return_type().id() != ID_pointer)
    {
      error().source_location = source_location;
      error() << "resolver '" << indirect_function.resolver
              << "' of indirect function '" << name << "' must return a pointer"
              << eom;
      throw 0;
    }

    code_typet &ifunc_type = to_code_type(ifunc_symbol->type);
    if(ifunc_type.has_ellipsis())
    {
      if(!ifunc_type.parameters().empty())
      {
        warning().source_location = source_location;
        warning() << "indirect function '" << name
                  << "' with a variable number of arguments is not "
                     "supported: calls of '"
                  << name << "' have no body" << eom;
        continue;
      }

      // `int f();` without parameters, as in a definition
      ifunc_type.remove_ellipsis();
    }

    add_parameters_to_symbol_table(*ifunc_symbol);

    // the address of the function that the resolver returns, set by
    // static_lifetime_init; resolvers that take arguments (such as the
    // hardware capabilities on some architectures) get nondeterministic ones
    const pointer_typet target_type = pointer_type(ifunc_type);
    exprt::operandst resolver_arguments;
    for(const auto &parameter : resolver_type.parameters())
    {
      resolver_arguments.push_back(
        side_effect_expr_nondett{parameter.type(), source_location});
    }

    symbolt target{
      CPROVER_PREFIX "ifunc_target_" + id2string(name), target_type, ID_C};
    target.base_name = target.name;
    target.location = source_location;
    target.module = module;
    target.is_static_lifetime = true;
    target.is_file_local = true;
    target.is_lvalue = true;
    target.value = typecast_exprt::conditional_cast(
      side_effect_expr_function_callt{
        resolver->symbol_expr(),
        std::move(resolver_arguments),
        resolver_type.return_type(),
        source_location},
      target_type);
    const symbol_exprt target_expr = target.symbol_expr();

    symbolt *new_target;
    if(symbol_table.move(target, new_target))
    {
      error().source_location = source_location;
      error() << "failed to add the target of indirect function '" << name
              << "'" << eom;
      throw 0;
    }

    exprt::operandst arguments;
    for(const auto &parameter : ifunc_type.parameters())
    {
      arguments.push_back(
        symbol_exprt{parameter.get_identifier(), parameter.type()});
    }

    side_effect_expr_function_callt call{
      dereference_exprt{target_expr},
      std::move(arguments),
      ifunc_type.return_type(),
      source_location};

    code_blockt body;
    if(ifunc_type.return_type().id() == ID_empty)
      body.add(code_expressiont{std::move(call)});
    else
      body.add(code_frontend_returnt{std::move(call)});
    body.add_source_location() = source_location;

    ifunc_symbol->value = std::move(body);
    ifunc_symbol->is_extern = false;
  }
}
