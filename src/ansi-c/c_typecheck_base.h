/*******************************************************************\

Module: ANSI-C Language Type Checking

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

/// \file
/// ANSI-C Language Type Checking

#ifndef CPROVER_ANSI_C_C_TYPECHECK_BASE_H
#define CPROVER_ANSI_C_C_TYPECHECK_BASE_H

#include <util/mp_arith.h>
#include <util/namespace.h>
#include <util/std_code.h>
#include <util/symbol.h>
#include <util/typecheck.h>

#include "designator.h"

#include <map>
#include <set>
#include <unordered_set>

class ansi_c_declarationt;
class bitvector_typet;
class c_bit_field_typet;
class shift_exprt;

class c_typecheck_baset:
  public typecheckt,
  public namespacet
{
public:
  c_typecheck_baset(
    symbol_table_baset &_symbol_table,
    const std::string &_module,
    message_handlert &_message_handler)
    : typecheckt(_message_handler),
      namespacet(_symbol_table),
      symbol_table(_symbol_table),
      module(_module),
      mode(ID_C),
      break_is_allowed(false),
      continue_is_allowed(false),
      case_is_allowed(false)
  {
  }

  c_typecheck_baset(
    symbol_table_baset &_symbol_table1,
    const symbol_table_baset &_symbol_table2,
    const std::string &_module,
    message_handlert &_message_handler)
    : typecheckt(_message_handler),
      namespacet(_symbol_table1, _symbol_table2),
      symbol_table(_symbol_table1),
      module(_module),
      mode(ID_C),
      break_is_allowed(false),
      continue_is_allowed(false),
      case_is_allowed(false)
  {
  }

  virtual ~c_typecheck_baset() { }

  virtual void typecheck()=0;
  virtual void typecheck_expr(exprt &expr);
  virtual void typecheck_spec_assigns(exprt::operandst &targets);
  /// Typecheck the loop invariants attached to \p code and convert each of
  /// them to Boolean; reject __CPROVER_old.
  virtual void typecheck_spec_loop_invariant(codet &code);
  /// Typecheck the components of the decreases clause attached to \p code and
  /// apply the usual arithmetic conversions.
  virtual void typecheck_spec_decreases(codet &code);

protected:
  symbol_table_baset &symbol_table;
  const irep_idt module;
  const irep_idt mode;
  symbolt current_symbol;

  typedef std::unordered_map<irep_idt, typet> id_type_mapt;
  id_type_mapt parameter_map;

  // overload to use language specific syntax
  virtual std::string to_string(const exprt &expr);
  virtual std::string to_string(const typet &type);

  //
  // service functions
  //

  virtual void do_initializer(
    exprt &initializer,
    const typet &type,
    bool force_constant);

  virtual exprt do_initializer_rec(
    const exprt &value,
    const typet &type,
    bool force_constant);

  virtual exprt do_initializer_list(
    const exprt &value,
    const typet &type,
    bool force_constant);

  virtual exprt::operandst::const_iterator do_designated_initializer(
    exprt &result,
    designatort &designator,
    const exprt &initializer_list,
    exprt::operandst::const_iterator init_it,
    bool force_constant);

  designatort make_designator(const typet &type, const exprt &src);
  void designator_enter(const typet &type, designatort &designator); // go down
  void increment_designator(designatort &designator);

  // typecasts

  bool gcc_vector_types_compatible(const vector_typet &, const vector_typet &);

  virtual void implicit_typecast(exprt &expr, const typet &type);
  virtual void implicit_typecast_arithmetic(exprt &expr);
  virtual void implicit_typecast_arithmetic(exprt &expr1, exprt &expr2);

  virtual void implicit_typecast_bool(exprt &expr)
  {
    implicit_typecast(expr, bool_typet());
  }

  // code
  virtual void start_typecheck_code();
  virtual void typecheck_code(codet &code);

  virtual void typecheck_assign(codet &expr);
  virtual void typecheck_asm(code_asmt &code);
  virtual void typecheck_block(code_blockt &code);
  virtual void typecheck_break(codet &code);
  virtual void typecheck_continue(codet &code);
  virtual void typecheck_decl(codet &code);
  virtual void typecheck_expression(codet &code);
  virtual void typecheck_for(codet &code);
  virtual void typecheck_goto(code_gotot &code);
  virtual void typecheck_ifthenelse(code_ifthenelset &code);
  virtual void typecheck_label(code_labelt &code);
  virtual void typecheck_switch_case(code_switch_caset &code);
  virtual void typecheck_gcc_computed_goto(codet &code);
  virtual void typecheck_gcc_switch_case_range(code_gcc_switch_case_ranget &);
  virtual void typecheck_gcc_local_label(codet &code);
  virtual void typecheck_return(code_frontend_returnt &);
  virtual void typecheck_switch(codet &code);
  virtual void typecheck_while(code_whilet &code);
  virtual void typecheck_dowhile(code_dowhilet &code);
  virtual void typecheck_start_thread(codet &code);

  // contracts
  virtual void
  typecheck_typed_target_call(side_effect_expr_function_callt &expr);
  /// Checks an obeys_contract predicate occurrence
  virtual void
  typecheck_obeys_contract_call(side_effect_expr_function_callt &expr);
  /// Checks that no history expr or return_value exists in expr
  virtual void
  check_history_expr_return_value(const exprt &expr, std::string &clause_type);
  /// Checks that no occurence of the `CPROVER_PREFIX was_freed` predicate
  /// is found in expr.
  virtual void check_was_freed(const exprt &expr, std::string &clause_type);

  virtual void typecheck_spec_frees(exprt::operandst &targets);
  virtual void typecheck_conditional_targets(
    exprt::operandst &targets,
    const std::function<void(exprt &)> typecheck_target,
    const std::string &clause_type);
  virtual void typecheck_spec_condition(exprt &condition);
  virtual void typecheck_spec_assigns_target(exprt &target);
  virtual void typecheck_spec_frees_target(exprt &target);
  virtual void throw_on_side_effects(const exprt &expr);

  bool break_is_allowed;
  bool continue_is_allowed;
  bool case_is_allowed;
  typet switch_op_type;
  typet return_type;
  /// Type of the function whose body is being type checked, with parameter
  /// identifiers; empty outside function bodies.
  std::optional<code_typet> function_type;

  // to check that all labels used are also defined
  std::map<irep_idt, source_locationt> labels_defined, labels_used;

  // expressions
  virtual void typecheck_expr_builtin_va_arg(exprt &expr);
  virtual void typecheck_expr_builtin_offsetof(exprt &expr);
  virtual void typecheck_expr_cw_va_arg_typeof(exprt &expr);
  virtual void typecheck_expr_main(exprt &expr);
  virtual void typecheck_expr_operands(exprt &expr);
  virtual void typecheck_expr_comma(exprt &expr);
  virtual void typecheck_expr_constant(exprt &expr);
  virtual void typecheck_expr_side_effect(side_effect_exprt &expr);
  virtual void typecheck_expr_unary_arithmetic(exprt &expr);
  virtual void typecheck_expr_unary_boolean(exprt &expr);
  virtual void typecheck_expr_binary_arithmetic(exprt &expr);
  void typecheck_expr_decimal_arithmetic(exprt &expr);
  virtual void typecheck_expr_shifts(shift_exprt &expr);
  virtual void typecheck_expr_pointer_arithmetic(exprt &expr);
  virtual void typecheck_arithmetic_pointer(exprt &expr);
  virtual void typecheck_expr_binary_boolean(exprt &expr);
  virtual void typecheck_expr_trinary(if_exprt &expr);
  virtual void typecheck_expr_address_of(exprt &expr);
  virtual void typecheck_expr_dereference(exprt &expr);
  virtual void typecheck_expr_member(exprt &expr);
  virtual void typecheck_expr_ptrmember(exprt &expr);
  virtual void typecheck_expr_rel(binary_relation_exprt &expr);
  virtual void typecheck_expr_rel_vector(binary_exprt &expr);
  virtual void adjust_float_rel(binary_relation_exprt &);
  static void add_rounding_mode(exprt &);
  virtual void typecheck_expr_index(exprt &expr);
  virtual void typecheck_expr_typecast(exprt &expr);
  virtual void typecheck_expr_symbol(exprt &expr);
  virtual void typecheck_expr_sizeof(exprt &expr);
  virtual void typecheck_expr_alignof(exprt &expr);
  /// Replace a C2y `_Countof` expression by the number of elements of the
  /// array type of its operand, an expression or a type name. The operand is
  /// evaluated only when that number of elements is not constant.
  /// \param [in,out] expr: the `_Countof` expression
  virtual void typecheck_expr_countof(exprt &expr);
  /// The type checker gives relational, equality and logical operators the
  /// type bool_typet; this is the type that the language gives them, as
  /// observed by sizeof and alignof.
  /// \return `int` in C
  virtual typet boolean_operator_result_type() const;
  virtual void typecheck_expr_function_identifier(exprt &expr);
  virtual void typecheck_side_effect_gcc_conditional_expression(
    side_effect_exprt &expr);
  virtual void typecheck_side_effect_function_call(
    side_effect_expr_function_callt &expr);
  virtual void typecheck_side_effect_assignment(side_effect_exprt &expr);
  virtual void typecheck_side_effect_statement_expression(
    side_effect_exprt &expr);
  virtual void typecheck_function_call_arguments(
    side_effect_expr_function_callt &expr);
  virtual exprt do_special_functions(side_effect_expr_function_callt &expr);
  exprt typecheck_builtin_overflow(
    side_effect_expr_function_callt &expr,
    const irep_idt &arith_op);
  exprt
  typecheck_saturating_arithmetic(const side_effect_expr_function_callt &expr);
  virtual std::optional<symbol_exprt> typecheck_gcc_polymorphic_builtin(
    const irep_idt &identifier,
    const exprt::operandst &arguments,
    const source_locationt &source_location);
  virtual code_blockt instantiate_gcc_polymorphic_builtin(
    const irep_idt &identifier,
    const symbol_exprt &function_symbol);
  virtual std::optional<symbol_exprt>
  typecheck_shadow_memory_builtin(const side_effect_expr_function_callt &expr);
  virtual exprt
  typecheck_shuffle_vector(const side_effect_expr_function_callt &expr);
  /// GCC's arm_neon.h implements most NEON intrinsics with built-in functions,
  /// and GCC 13 and later declare some intrinsics only when they process
  /// `#pragma GCC aarch64 "arm_neon.h"`. These have no body (see
  /// gcc_builtin_headers_arm64.h). Give those that rearrange the bits of
  /// vectors their meaning: vreinterpret*, vget_low_*, vget_high_*, and the
  /// built-ins get_low*, get_high* and combine* (vcombine_*).
  /// \param expr: a call, with type-checked function and arguments
  /// \return the value of the call, or nil if \p expr is a call of another
  ///   function
  exprt
  typecheck_gcc_aarch64_neon_intrinsic(side_effect_expr_function_callt &expr);

  /// Rewrite a call of `__builtin_c23_va_start(ap, ...)` (the expansion of
  /// `va_start` in C23) or `__builtin_va_start(ap, x)` into a call of
  /// `__builtin_va_start(ap, parmN)`, where parmN is the last named parameter
  /// of the enclosing function.
  /// \param [in,out] expr: function call whose arguments have been type
  ///   checked, and whose function is `__builtin_c23_va_start` or
  ///   `__builtin_va_start`
  void typecheck_va_start(side_effect_expr_function_callt &expr);
  void disallow_subexpr_by_id(
    const exprt &,
    const irep_idt &,
    const std::string &) const;

  virtual void make_index_type(exprt &expr);
  virtual void make_constant(exprt &expr);
  virtual void make_constant_index(exprt &expr);

  /// Replace each use of the value of a const-qualified, non-volatile object
  /// with a constant initializer in \p expr by that initializer. In the
  /// initializer of an object with static storage duration, which must be a
  /// constant expression, GCC and Clang accept such objects (as permitted by
  /// C11 6.6p10), e.g., `static const int a = 1; static int b = a + 1;`.
  /// Objects whose address is taken are kept.
  /// \param [in,out] expr: expression to rewrite
  void replace_const_objects(exprt &expr) const;

  /// Identifiers of the C23 constexpr objects (C23 6.7.2) defined so far.
  /// Their values are constant expressions (C23 6.6p7).
  std::unordered_set<irep_idt> constexpr_objects;

  /// Whether the initializer of a C23 constexpr object is being converted to
  /// the object's type, see \ref check_constexpr_conversion.
  bool in_constexpr_initializer = false;

  /// Replace each use of the value of a C23 constexpr object in \p expr by
  /// the object's value, including members and elements of such objects.
  /// Uses of objects whose address is taken are kept.
  /// \param [in,out] expr: expression to rewrite
  void replace_constexpr_objects(exprt &expr) const;

  /// Check the declaration of a C23 constexpr object (C23 6.7.2p2, p5, p6)
  /// and type check its initializer \p initializer, which must be a constant
  /// expression. On success, \p symbol's value is the constant value of the
  /// object and \p symbol is added to \ref constexpr_objects.
  /// \param [in,out] symbol: the object, whose type is type checked
  /// \param initializer: the initializer, not yet type checked
  void typecheck_constexpr_object(symbolt &symbol, exprt initializer);

  /// Check that the value of \p initializer, a constant expression of scalar
  /// type that initializes a C23 constexpr object of type \p type, is exactly
  /// representable in \p type, and that an object of integer type is
  /// initialized with an integer constant expression (C23 6.7.2p5, p6).
  /// \param initializer: type-checked initializer, before conversion
  /// \param type: type of the object
  void check_constexpr_conversion(const exprt &initializer, const typet &type);

  /// Check that \p value, the initializer of an object with static storage
  /// duration, is a constant expression (C11 6.7.9p4), with the extensions
  /// that GCC permits (C11 6.6p10): an arithmetic constant expression, an
  /// address constant (also cast to an integer type that is as wide as a
  /// pointer), plus or minus an integer constant expression, the difference
  /// of two addresses within the same object, the values of const-qualified
  /// objects with constant initializers (see \ref replace_const_objects), and
  /// calls of built-in functions with constant arguments.
  /// \param value: type-checked initializer
  /// \param source_location: location to report if \p value has none
  /// \throws errort if \p value is not constant
  void check_static_initializer(
    const exprt &value,
    const source_locationt &source_location);

  virtual bool gcc_types_compatible_p(const typet &, const typet &);

  virtual bool builtin_factory(const irep_idt &);

  // types
  virtual void typecheck_type(typet &type);
  virtual void typecheck_compound_type(struct_union_typet &type);
  virtual void typecheck_compound_body(struct_union_typet &type);
  virtual void typecheck_c_enum_type(typet &type);
  virtual void typecheck_c_enum_tag_type(c_enum_tag_typet &type);
  virtual void typecheck_code_type(code_typet &type);
  void typecheck_constructor_priority(typet &type);
  virtual void typecheck_typedef_type(typet &type);
  virtual void typecheck_c_bit_field_type(c_bit_field_typet &type);
  virtual void typecheck_typeof_type(typet &type);
  virtual void typecheck_array_type(array_typet &type);
  virtual void typecheck_vector_type(typet &type);
  virtual void typecheck_custom_type(typet &type);
  virtual void typecheck_bitint_type(typet &);
  virtual void adjust_function_parameter(typet &type) const;
  virtual bool is_complete_type(const typet &type) const;

  /// Move all alignments that alignment attributes of a declaration request
  /// for the declared entity (ID_C_declaration_alignment), which may be
  /// attached anywhere along the declarator, to the outermost level of the
  /// type-checked \p type of the declared entity. For a typedef, given
  /// \p is_typedef, the alignment becomes the alignment of the type
  /// (ID_C_alignment), which may also be smaller than the natural one, as is
  /// the case with GCC and Clang. Otherwise, it remains an alignment of the
  /// declaration, which for members can only increase the alignment.
  static void apply_declaration_alignment(typet &type, bool is_typedef);

  /// Remove all alignments of declarations from \p type, as required when
  /// the type of an expression becomes the type of another declaration.
  static void remove_declaration_alignment(typet &type);

  /// Determine the type of an enumeration constant of an enumeration without
  /// fixed underlying type while its enumerator list is processed (C23
  /// 6.7.2.2).
  /// \param value: the value of the enumeration constant
  /// \param type: the type of the integer constant expression that gives
  ///   \p value, or, if there is none, the type of the previous enumeration
  ///   constant (nil for the first one)
  /// \return `int` if \p value is representable as `int`; otherwise \p type
  ///   if \p value is representable in it, else the first of `long`,
  ///   `long long` and (with GCC) `__int128` with the signedness of \p type
  ///   that can represent it; or nil if none can
  typet enum_constant_type(const mp_integer &value, const typet &type) const;

  /// The type of an enumeration without fixed underlying type, which the
  /// values of the enumeration constants determine.
  /// \param min: the smallest value
  /// \param max: the largest value
  /// \param is_packed: whether the enumeration has the packed attribute
  /// \param source_location: the location of the enumeration, for warnings
  /// \return the smallest integer type that can represent all values, or the
  ///   largest integer type if none can
  bitvector_typet enum_underlying_type(
    const mp_integer &min,
    const mp_integer &max,
    bool is_packed,
    const source_locationt &source_location) const;

  /// Type check the fixed underlying type (C23 enum type specifier) that the
  /// parser stored as `ID_enum_underlying_type` in the enum type \p type.
  void typecheck_c_enum_underlying_type(typet &type);

  /// Declare the enumeration tag \p tag with fixed underlying type
  /// \p underlying_type, as `enum tag : underlying_type` does in C23. If the
  /// tag is not yet declared, this adds a complete enumerated type without
  /// enumerators to the symbol table. Otherwise, the previous declaration must
  /// have a compatible fixed underlying type (C23 6.7.2.2).
  /// \param tag: the tag as produced by the parser (with `ID_identifier`)
  /// \param underlying_type: the type-checked fixed underlying type
  /// \param source_location: location for error messages and a new symbol
  void declare_c_enum_with_fixed_underlying_type(
    const irept &tag,
    const typet &underlying_type,
    const source_locationt &source_location);

  // this cleans expressions in array types
  std::list<codet> clean_code;

  /// Whether an array type of non-constant size is an error if
  /// \ref current_symbol has static storage duration. This is the case while
  /// type checking the declared type of \ref current_symbol in
  /// \ref typecheck_declaration, as such an object must not have a variable
  /// length array type (C11 6.7.6.2p2), except for the target types of
  /// pointers (which may be variable length arrays at block scope) and for
  /// expressions within the type. Array sizes in the parameter types of a
  /// function type refer to parameters, which are not symbols when the
  /// function type is part of the type of an object; this remains
  /// unsupported for objects with static storage duration.
  bool vla_of_static_symbol_is_error = false;

  /// True while type checking the initializer of an object with static
  /// storage duration, which must be a constant expression.
  bool typechecking_static_initializer = false;

  // symbol table management
  void move_symbol(symbolt &symbol, symbolt *&new_symbol);
  void move_symbol(symbolt &symbol)
  { symbolt *new_symbol; move_symbol(symbol, new_symbol); }

  // top-level stuff
  void typecheck_declaration(ansi_c_declarationt &);
  /// Infer the type of a declaration with GCC's `__auto_type` or C23's `auto`
  /// (without type specifier) from its initializer, which gets type checked
  /// here.
  /// \param declaration: declaration whose type is or contains \p auto_type
  /// \param [in,out] auto_type: the `typeof` type that the parser created
  ///   for the type to be inferred, which becomes the inferred type
  void
  typecheck_inferred_type(ansi_c_declarationt &declaration, typet &auto_type);
  void typecheck_symbol(symbolt &symbol);
  void typecheck_new_symbol(symbolt &symbol);
  void typecheck_redefinition_type(symbolt &old_symbol, symbolt &new_symbol);
  void typecheck_redefinition_non_type(
    symbolt &old_symbol, symbolt &new_symbol);
  void typecheck_function_body(symbolt &symbol);

  /// Create symbols for parameter of the code-typed symbol \p symbol.
  void add_parameters_to_symbol_table(symbolt &symbol);

  virtual void do_initializer(symbolt &symbol);

  static bool is_numeric_type(const typet &src)
  {
    return src.id()==ID_complex ||
           src.id()==ID_unsignedbv ||
           src.id()==ID_signedbv ||
           src.id()==ID_floatbv ||
           src.id()==ID_fixedbv ||
           src.id()==ID_c_bool ||
           src.id()==ID_bool ||
           src.id()==ID_c_enum_tag ||
           src.id()==ID_c_bit_field ||
           src.id()==ID_integer ||
           src.id()==ID_real;
  }

  typedef std::unordered_map<irep_idt, irep_idt> asm_label_mapt;
  asm_label_mapt asm_label_map;

  void apply_asm_label(const irep_idt &asm_label, symbolt &symbol);

  /// Symbols that the top-level assembler code of the translation unit
  /// declares to be GNU indirect functions, as in
  /// `.type foo, %gnu_indirect_function`
  std::set<irep_idt> asm_indirect_functions;

  struct indirect_functiont
  {
    /// name of the resolver function
    irep_idt resolver;
    source_locationt source_location;
  };

  /// GNU indirect functions, declared with `__attribute__((ifunc("resolver")))`
  /// or by top-level assembler code, by name
  std::map<irep_idt, indirect_functiont> indirect_functions;

  /// Give each indirect function in \ref indirect_functions a body that calls
  /// the function that its resolver returns. The resolver is called once,
  /// after all other static initialization and before constructors, as the
  /// dynamic loader or the start-up code of a static executable does.
  void typecheck_indirect_functions();
};

class already_typechecked_exprt : public expr_protectedt
{
public:
  explicit already_typechecked_exprt(exprt expr)
    : expr_protectedt(ID_already_typechecked, typet{}, {std::move(expr)})
  {
  }

  static void make_already_typechecked(exprt &expr)
  {
    already_typechecked_exprt a{expr};
    expr.swap(a);
  }

  exprt &get_expr()
  {
    return op0();
  }
};

class already_typechecked_typet : public type_with_subtypet
{
public:
  explicit already_typechecked_typet(typet type)
    : type_with_subtypet(ID_already_typechecked, std::move(type))
  {
  }

  static void make_already_typechecked(typet &type)
  {
    already_typechecked_typet a{type};
    type.swap(a);
  }

  typet &get_type()
  {
    return subtype();
  }
};

inline already_typechecked_exprt &to_already_typechecked_expr(exprt &expr)
{
  PRECONDITION(expr.id() == ID_already_typechecked);
  PRECONDITION(expr.operands().size() == 1);

  return static_cast<already_typechecked_exprt &>(expr);
}

inline already_typechecked_typet &to_already_typechecked_type(typet &type)
{
  PRECONDITION(type.id() == ID_already_typechecked);
  PRECONDITION(type.has_subtype());

  return static_cast<already_typechecked_typet &>(type);
}

#endif // CPROVER_ANSI_C_C_TYPECHECK_BASE_H
