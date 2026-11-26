#include <util/c_types.h>
#include <util/std_code.h>
#include <util/string2int.h>

#include "merged_type.h"

#define YYSTYPE unsigned
#define YYSTYPE_IS_TRIVIAL 1

#define mto(x, y) parser_stack(x).add_to_operands(std::move(parser_stack(y)))
#define mts(x, y) (to_type_with_subtypes(stack_type(x)).move_to_subtypes(stack_type(y)))
#define binary(x, y, l, id, z) { init(x, id); \
  parser_stack(x).add_source_location()=parser_stack(l).source_location(); \
  parser_stack(x).add_to_operands(std::move(parser_stack(y)), std::move(parser_stack(z))); }

/*******************************************************************\

Function: init

  Inputs:

 Outputs:

 Purpose:

\*******************************************************************/

static void init(YYSTYPE &expr)
{
  newstack(expr);
}

/*******************************************************************\

Function: init

  Inputs:

 Outputs:

 Purpose:

\*******************************************************************/

inline static void init(YYSTYPE &expr, const irep_idt &id)
{
  newstack(expr);
  parser_stack(expr).id(id);
}

/*******************************************************************\

Function: set

  Inputs:

 Outputs:

 Purpose:

\*******************************************************************/

inline static void set(YYSTYPE expr, const irep_idt &id)
{
  parser_stack(expr).id(id);
}

/*******************************************************************\

Function: statement

  Inputs:

 Outputs:

 Purpose:

\*******************************************************************/

static void statement(YYSTYPE &expr, const irep_idt &id)
{
  set(expr, ID_code);
  parser_stack(expr).set(ID_statement, id);
}

/*******************************************************************\

Function: merge_types

  Inputs:

 Outputs:

 Purpose:

\*******************************************************************/

static void merge_types(irept &dest, irept &src)
{
  #if 0
  std::cout << "D: " << dest.pretty() << '\n';
  std::cout << "S: " << src.pretty() << '\n';
  #endif

  if(src.is_nil())
    return;

  if(dest.is_nil())
  {
    dest=src;
    return;
  }

  if(dest.id()!=ID_merged_type)
  {
    source_locationt location=static_cast<const exprt &>(dest).source_location();
    merged_typet new_type;
    new_type.move_to_subtypes((typet &)(dest));
    dest.swap(new_type);
    static_cast<exprt &>(dest).add_source_location()=location;
  }

  to_type_with_subtypes(static_cast<typet &>(dest)).move_to_subtypes(static_cast<typet &>(src));
}

/*******************************************************************\

Function: merge_types

  Inputs:

 Outputs:

 Purpose:

\*******************************************************************/

#if 0
static void merge_types(const YYSTYPE dest, const YYSTYPE src)
{
  merge_types(parser_stack(dest), parser_stack(src));
}
#endif

/*******************************************************************\

Function: merge

  Inputs:

 Outputs:

 Purpose:

\*******************************************************************/

static YYSTYPE merge(const YYSTYPE src1, const YYSTYPE src2)
{
  merge_types(parser_stack(src1), parser_stack(src2));
  return src1;
}

/*******************************************************************\

Function: move_enum_mode_attribute

  Inputs: an enumerated type with an enumerator list, and attributes of
          its enum specifier

 Outputs:

 Purpose: GCC applies a mode attribute in an enum specifier with an
          enumerator list (between "enum" and the tag, or after the
          closing brace) to the enumerated type itself. Record the mode
          on the type, and remove it from the attributes, which become
          part of the declaration.

\*******************************************************************/

static void move_enum_mode_attribute(irept &enum_type, irept &attributes)
{
  if(attributes.id() == ID_gcc_attribute_mode)
  {
    enum_type.set(ID_gcc_attribute_mode, attributes.get(ID_size));
    attributes.make_nil();
  }
  else if(attributes.id() == ID_merged_type)
  {
    auto &subtypes =
      to_type_with_subtypes(static_cast<typet &>(attributes)).subtypes();
    for(auto it = subtypes.begin(); it != subtypes.end();)
    {
      if(it->id() == ID_gcc_attribute_mode)
      {
        enum_type.set(ID_gcc_attribute_mode, it->get(ID_size));
        it = subtypes.erase(it);
      }
      else
        ++it;
    }
  }
}

/*******************************************************************\

Function: mark_type_attributes

  Inputs:

 Outputs:

 Purpose: Mark the `packed` and `aligned` attributes and Visual Studio
          declspecs in \p irep as attributes of the struct/union type
          being defined or declared. These are the ones between
          `struct`/`union` and the opening brace and those directly
          following the closing brace of a definition, and those between
          `struct`/`union` and the tag of a declaration without body.
          Attributes in any other position of a declaration (e.g.,
          `__attribute__((aligned(16))) struct S { char c; } s;`) apply to
          the declared entity (here: `s`) instead.

\*******************************************************************/

static void mark_type_attributes(irept &irep)
{
  if(
    irep.id() == ID_packed || irep.id() == ID_aligned ||
    irep.id() == ID_msc_declspec)
  {
    irep.set(ID_C_type_attribute, true);
  }
  else if(irep.id() == ID_merged_type)
  {
    for(auto &s : irep.get_sub())
      mark_type_attributes(s);
  }
}

/*******************************************************************\

Function: make_subtype

  Inputs:

 Outputs:

 Purpose:

\*******************************************************************/

static void make_subtype(typet &dest, typet &src)
{
  // inserts "src" into "dest"
  // e.g., src is a pointer or array,
  // dest is a symbol or type

  // find spot in 'dest' where to insert 'src'

  #if 0
  std::cout << "D: " << dest.pretty() << '\n';
  std::cout << "S: " << src.pretty() << '\n';
  #endif

  PRECONDITION(src.id()==ID_array ||
         src.id()==ID_frontend_pointer ||
         src.id()==ID_code ||
         src.id()==ID_merged_type ||
         src.id()==ID_abstract ||
         src.id()==ID_c_bit_field);

  typet *p=&dest;

  while(true)
  {
    // see if we need to walk down
    typet *sub=p;

    if(p->id()==ID_merged_type)
    {
      // do last one
      auto &merged_type = to_merged_type(*p);
      sub = &merged_type.last_type();
    }

    if(sub->id()==ID_frontend_pointer ||
       sub->id()==ID_array ||
       sub->id()==ID_code)
    {
      // walk down
      p=&sub->add_subtype();
    }
    else
    {
      if(p->id()==ID_abstract)
      {
        p->swap(src);
        break;
      }
      else if(p->is_nil())
        UNREACHABLE;
      else if(p->id().empty())
        UNREACHABLE;
      else
      {
        // *p is now type or symbol

        // save symbol
        typet symbol=*p;
        p->swap(src);

        // find spot where to put symbol
        while(true)
        {
          if(p->id()==ID_abstract)
          {
            p->swap(symbol);
            break;
          }
          else if(p->id()==ID_merged_type)
          {
            auto &merged_type = to_merged_type(*p);
            p=&merged_type.last_type();
          }
          else if(p->id().empty())
            UNREACHABLE;
          else if(p->is_nil())
            UNREACHABLE;
          else
            p=&p->add_subtype();
        }
        break;
      }
    }
  }
}

/*******************************************************************\

Function: make_subtype

  Inputs:

 Outputs:

 Purpose:

\*******************************************************************/

static void make_subtype(YYSTYPE dest, YYSTYPE src)
{
  make_subtype(stack_type(dest), stack_type(src));
}

/*******************************************************************\

Function: make_pointer

  Inputs:

 Outputs:

 Purpose:

\*******************************************************************/

static void make_pointer(const YYSTYPE dest)
{
  // The below deliberately avoids pointer_type().
  // The width is set during conversion.
  stack_type(dest).id(ID_frontend_pointer);
  stack_type(dest).add_subtype()=typet(ID_abstract);
}

/*******************************************************************\

Function: do_pointer

  Inputs:

 Outputs:

 Purpose:

\*******************************************************************/

static void do_pointer(const YYSTYPE ptr, const YYSTYPE dest)
{
  make_pointer(ptr);
  make_subtype(dest, ptr);
}

/*******************************************************************\

Function: create_function_scope

  Inputs:

 Outputs:

 Purpose:

\*******************************************************************/

static void create_function_scope(const YYSTYPE d)
{
  ansi_c_declarationt &declaration=to_ansi_c_declaration(parser_stack(d));
  ansi_c_declaratort &declarator=declaration.declarator();

  irep_idt function_name=declarator.get_base_name();

  // record which function we are in
  PARSER.set_function(function_name);

  std::string prefix=PARSER.current_scope().prefix+
                     id2string(function_name)+"::";
  PARSER.new_scope(prefix);

  // We look at the last type in case of a merged declarator type.
  typet *declarator_type = &declarator.type();
  if(declarator_type->id()==ID_merged_type)
  {
    // we want the last one
    auto &merged_type = to_merged_type(*declarator_type);
    declarator_type = &merged_type.last_type();
  }

  // The grammar doesn't actually enforce that a function type
  // is used to define a function body. We will complain in the
  // type checker about it.
  if(declarator_type->id()==ID_code)
  {
    code_typet &code_type=to_code_type(*declarator_type);

    code_typet::parameterst &parameters=code_type.parameters();

    // Add the parameter declarations to the scope.
    for(auto &param : parameters)
    {
      if(param.id()==ID_declaration)
      {
        ansi_c_declarationt &param_decl=to_ansi_c_declaration(param);

        // we record the function name in the location
        param_decl.add_source_location().set_function(function_name);

        if(!param_decl.declarators().empty())
        {
          // add to scope
          irep_idt base_name=param_decl.declarator().get_base_name();
          ansi_c_identifiert &identifier=
            PARSER.current_scope().name_map[base_name];
          identifier.id_class=ansi_c_id_classt::ANSI_C_SYMBOL;
          identifier.base_name=base_name;
          identifier.prefixed_name=param_decl.declarator().get_name();
        }
      }
    }
  }
}

/*******************************************************************\

Function: adjust_KnR_parameters

  Inputs:

 Outputs:

 Purpose: this patches the KnR parameter types into the
          function type

\*******************************************************************/

static void adjust_KnR_parameters(
  irept &parameters,
  exprt &declarations)
{
  // the below is probably better done in the type checker

  Forall_operands(d_it, declarations)
  {
    DATA_INVARIANT(d_it->id()==ID_declaration, "expected declaration");
    ansi_c_declarationt &declaration=
      to_ansi_c_declaration(static_cast<exprt &>(*d_it));

    // Go over declarators
    ansi_c_declarationt::declaratorst &declarators=
      declaration.declarators();

    for(const auto &decl : declarators)
    {
      irep_idt base_name=decl.get_base_name();

      // we just do a linear search over the parameters
      // this could be improved with a hash map
      for(auto &parameter : parameters.get_sub())
      {
        ansi_c_declarationt &p_decl=
          to_ansi_c_declaration(static_cast<exprt &>(parameter));

        if(p_decl.declarator().get_base_name()==base_name)
        {
          // match
          // This copies the declaration type, which can be a
          // problem if there are compound bodies in there.
          p_decl.type()=declaration.type();
          p_decl.declarator().type()=decl.type();
          break;
        }
      }
    }
  }
}

/*******************************************************************\

Function: has_auto_storage_class

  Inputs: declaration specifiers

 Outputs: true if they include the storage-class specifier "auto"

 Purpose:

\*******************************************************************/

static bool has_auto_storage_class(const typet &type)
{
  if(type.id() == ID_auto)
    return true;
  else if(type.id() == ID_merged_type)
  {
    for(const auto &subtype : to_type_with_subtypes(type).subtypes())
    {
      if(has_auto_storage_class(subtype))
        return true;
    }
  }

  return false;
}

/*******************************************************************\

Function: c23_auto_type_declaration

  Inputs: a declaration whose declaration specifiers have no type
          specifier, with its first declarator

 Outputs:

 Purpose: In C23 (6.7.10), the type of an object declared with the
          storage-class specifier "auto" and without type specifier is
          inferred from its initializer. As for GCC's __auto_type (see
          new_auto_type_declaration), the declaration's type becomes
          typeof(initializer), marked as a type to be inferred. Before
          C23, the type of such a declaration is int.

\*******************************************************************/

static void c23_auto_type_declaration(ansi_c_declarationt &declaration)
{
  typet &type = declaration.type();
  if(!has_auto_storage_class(type))
    return;

  typet auto_type{ID_typeof};
  auto_type.set(ID_C_auto_type, ID_auto);
  auto_type.add_source_location() = type.source_location();
  const exprt &initializer = declaration.declarator().value();
  if(initializer.is_not_nil())
    static_cast<exprt &>(static_cast<irept &>(auto_type))
      .copy_to_operands(initializer);

  merge_types(type, auto_type);
}

/*******************************************************************\

Function: new_auto_type_declaration

  Inputs:

 Outputs:

 Purpose: Build a declaration for a GCC `__auto_type` declarator.

   `[<qualifiers>] __auto_type <declarator> <attributes> = <initializer>;`

 is handled as

   `[<qualifiers>] typeof(<initializer>) <declarator> = <initializer>;`

 Shared by the unqualified and qualified `TOK_GCC_AUTO_TYPE` productions
 in parser.y; keep those two productions in sync via this helper.

\*******************************************************************/

static void new_auto_type_declaration(
  YYSTYPE &result,
  YYSTYPE auto_type_node,
  YYSTYPE declarator,
  YYSTYPE attributes,
  YYSTYPE initializer,
  const YYSTYPE *qualifier_list)
{
  // turn the __auto_type node into typeof(initializer), marked as a type
  // to be inferred (see c_typecheck_baset::typecheck_inferred_type)
  parser_stack(auto_type_node).id(ID_typeof);
  parser_stack(auto_type_node).set(ID_C_auto_type, "__auto_type");
  parser_stack(auto_type_node).copy_to_operands(parser_stack(initializer));

  // merge any qualifier list (const/volatile/...) into the typeof type
  const YYSTYPE type_node = qualifier_list != nullptr
                              ? merge(*qualifier_list, auto_type_node)
                              : auto_type_node;

  declarator = merge(attributes, declarator);

  // the symbol has to be visible during initialization
  init(result, ID_declaration);
  parser_stack(result).type().swap(parser_stack(type_node));
  PARSER.add_declarator(parser_stack(result), parser_stack(declarator));
  // add the initializer
  to_ansi_c_declaration(parser_stack(result))
    .add_initializer(parser_stack(initializer));
}

/*******************************************************************\

Function: nested_function_setup

  Inputs: d - the YYSTYPE of a `declaration` node already initialised
              with the merged type and declarator for a nested
              function definition.

 Outputs: A small POD aggregating the bookkeeping needed to undo the
          parser-side effects of `add_declarator` for a nested
          function. Pass it back to `nested_function_teardown` after
          parsing the function body.

 Purpose: Prepare the parser state for a GCC nested function
          definition. `add_declarator` always treats functions as
          living in the root scope: it sets the declarator's name to
          the bare base name and writes an entry into
          `root_scope().name_map[base]`. For a nested function we
          want the symbol to live in the *enclosing* function's scope
          instead, and we must not damage any pre-existing global
          mapping for the same base name.

          This helper rewrites the declarator's name to the
          enclosing-scope-prefixed form, fixes up the current scope's
          name_map entry to match, and restores any prior root-scope
          entry (or removes the one freshly written by `add_declarator`
          if there was no prior entry). It also records the parser's
          current function name so that `nested_function_teardown`
          can restore it after the nested body has been parsed,
          rather than clearing it (which would lose the outer
          function context for subsequent statements in the
          enclosing body).

\*******************************************************************/

static ansi_c_parsert::nested_function_contextt
nested_function_setup(const YYSTYPE d)
{
  ansi_c_declaratort &declarator =
    to_ansi_c_declaration(parser_stack(d)).declarator();
  const irep_idt base = declarator.get_base_name();

  ansi_c_parsert::nested_function_contextt ctx;
  ctx.base_name = base;
  // Capture the outer function name *before* create_function_scope
  // overwrites it with the nested function's name. We restore this in
  // nested_function_teardown so that statements parsed after the
  // nested function definition keep the outer function as their
  // source_location.function (relevant for `__func__` and any other
  // consumer of that field).
  ctx.outer_function_name = PARSER.source_location().get_function();

  // add_declarator forced this function into the root scope. Rewrite
  // the declarator name to use the enclosing scope's prefix, and fix
  // up the current scope's name_map entry to match.
  const irep_idt local_name = PARSER.current_scope().prefix + id2string(base);
  declarator.set_name(local_name);
  PARSER.current_scope().name_map[base].prefixed_name = local_name;

  // Snapshot any pre-existing root-scope entry for this base name
  // before we drop the entry that add_declarator just installed.
  // After the nested function has been parsed we restore the prior
  // entry (if any), so a global symbol with the same base name keeps
  // its parser-side mapping. If there was no prior entry, we just
  // erase the freshly-written one.
  auto root_it = PARSER.root_scope().name_map.find(base);
  if(root_it != PARSER.root_scope().name_map.end())
  {
    ctx.had_prior_root_entry = true;
    ctx.prior_root_entry = root_it->second;
  }
  else
  {
    ctx.had_prior_root_entry = false;
  }

  return ctx;
}

/*******************************************************************\

Function: record_pragma_pack

  Inputs:

 Outputs:

 Purpose: Record the maximum member alignment set by the active
          `#pragma pack(n)`, if any.

\*******************************************************************/

static void record_pragma_pack(irept &dest)
{
  if(!PARSER.pragma_pack.empty() && !PARSER.pragma_pack.back().is_zero())
    dest.add(ID_C_pragma_pack) = PARSER.pragma_pack.back();
}

/*******************************************************************\

Function: apply_pragma_pack

  Inputs:

 Outputs:

 Purpose: Determine the maximum member alignment set by `#pragma pack(n)` for
          each of the member declarations of an aggregate with body.
          Compilers differ in which value they use: GCC uses the value in
          effect at the end of the definition, Clang uses the value in effect
          at the start of the definition (recorded in \p aggregate by
          record_pragma_pack), and Visual Studio uses the value in effect at
          each member (recorded in each declaration by record_pragma_pack).
          Visual Studio additionally uses the value in effect at the end of
          the definition to determine the trailing padding, which we record
          in \p aggregate (even when it is the default).

\*******************************************************************/

static void apply_pragma_pack(irept &aggregate, exprt &member_declarations)
{
  irept value;
  if(PARSER.mode == configt::ansi_ct::flavourt::CLANG)
    value = aggregate.find(ID_C_pragma_pack);
  else if(PARSER.mode != configt::ansi_ct::flavourt::VISUAL_STUDIO)
  {
    irept tmp;
    record_pragma_pack(tmp);
    value = tmp.find(ID_C_pragma_pack);
  }
  aggregate.remove(ID_C_pragma_pack);

  if(PARSER.mode == configt::ansi_ct::flavourt::VISUAL_STUDIO)
  {
    // also record the default (0) to mark the use of Visual Studio's rules
    aggregate.add(ID_C_pragma_pack) = PARSER.pragma_pack.empty()
                                        ? convert_integer_literal("0")
                                        : PARSER.pragma_pack.back();
    return;
  }

  for(auto &declaration : member_declarations.operands())
  {
    if(value.is_nil())
      declaration.remove(ID_C_pragma_pack);
    else
      declaration.add(ID_C_pragma_pack) = value;
  }
}

/*******************************************************************\

Function: nested_function_teardown

  Inputs: ctx - the bookkeeping returned by nested_function_setup.

 Outputs:

 Purpose: Undo the root-scope side effects of `add_declarator` for a
          nested function and restore the enclosing function's
          source-location context. Call after `pop_scope()` for the
          nested function's body.

\*******************************************************************/

static void
nested_function_teardown(const ansi_c_parsert::nested_function_contextt &ctx)
{
  // Restore (or erase) the root-scope name_map entry. We always
  // overwrite, because add_declarator unconditionally wrote an entry
  // for `base` into root_scope.
  if(ctx.had_prior_root_entry)
    PARSER.root_scope().name_map[ctx.base_name] = ctx.prior_root_entry;
  else
    PARSER.root_scope().name_map.erase(ctx.base_name);

  // Restore the outer function context (the parser-wide source
  // location's function field) rather than clearing it: parsing
  // continues inside the enclosing function body, and code there
  // should still be tagged with the enclosing function name.
  if(ctx.outer_function_name.empty())
    PARSER.clear_function();
  else
    PARSER.set_function(ctx.outer_function_name);
}

/*******************************************************************\

Function: nested_function_definition_head

  Inputs: result - YYSTYPE for the resulting declaration;
          type - YYSTYPE holding the (return) type specifier;
          declarator - YYSTYPE holding the function declarator (with any
            post-declarator attributes already merged in).

 Outputs:

 Purpose: Shared mid-rule action for the alternatives of
          gcc_nested_function_definition. Builds the ansi_c_declaration
          for the nested function head, relocates it from the root scope
          into the enclosing local scope (remembering the outer function
          context via nested_function_setup), and opens the nested
          function's scope. Mirrors function_head, plus the nested-scope
          relocation.

\*******************************************************************/

static void nested_function_definition_head(
  YYSTYPE &result,
  YYSTYPE type,
  YYSTYPE declarator)
{
  init(result, ID_declaration);
  parser_stack(result).type().swap(parser_stack(type));
  PARSER.add_declarator(parser_stack(result), parser_stack(declarator));
  PARSER.nested_function_context_stack.push_back(nested_function_setup(result));
  create_function_scope(result);
}

/*******************************************************************\

Function: nested_function_definition_body

  Inputs: result - YYSTYPE for the resulting declaration statement;
          declaration - YYSTYPE holding the ansi_c_declaration produced
            by nested_function_definition_head;
          body - YYSTYPE holding the parsed function body.

 Outputs:

 Purpose: Shared post-body action for the alternatives of
          gcc_nested_function_definition. Attaches the body as the
          declaration's initialiser, closes the nested function's scope,
          restores the enclosing function context, and wraps the result
          as a declaration statement so it fits inside a block.

\*******************************************************************/

static void nested_function_definition_body(
  YYSTYPE &result,
  YYSTYPE declaration,
  YYSTYPE body)
{
  ansi_c_declarationt &ansi_c_declaration =
    to_ansi_c_declaration(parser_stack(declaration));
  DATA_INVARIANT(
    ansi_c_declaration.declarators().size() == 1, "exactly one declarator");
  ansi_c_declaration.add_initializer(parser_stack(body));
  PARSER.pop_scope();
  nested_function_teardown(PARSER.nested_function_context_stack.back());
  PARSER.nested_function_context_stack.pop_back();

  // Wrap as a declaration statement so it fits in a block.
  init(result);
  statement(result, ID_decl);
  mto(result, declaration);
}

/*******************************************************************\

Function: mark_pointer_declarator_attributes

  Inputs:

 Outputs:

 Purpose: Mark alignment attributes in \p src as following the '*' of a
          pointer declarator, which GCC applies to the pointer type.

\*******************************************************************/

static void mark_pointer_declarator_attributes(irept &src)
{
  if(src.id() == ID_aligned)
    src.set(ID_C_pointer_declarator, true);
  else if(src.id() == ID_merged_type)
  {
    for(auto &subtype :
        to_type_with_subtypes(static_cast<typet &>(src)).subtypes())
    {
      mark_pointer_declarator_attributes(subtype);
    }
  }
}
