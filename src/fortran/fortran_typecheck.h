/*******************************************************************\

Module: Fortran Type Checking and Conversion

Author: Kiro

\*******************************************************************/

/// \file
/// Semantic analysis of Fortran program units and their conversion to
/// symbols and code that goto_convert turns into GOTO programs.
///
/// Naming follows gfortran, so that Fortran and C code can be linked:
/// an external procedure `name` is the function `name_`, the main
/// program is `MAIN__`, a common block `/blk/` is the object `blk_` and
/// blank common is `__BLNK__`. Local entities of a procedure `p_` are
/// `p_::name`.
///
/// Arguments are passed by reference: each dummy argument is a pointer
/// to its type (for arrays, to the first element). Arrays are stored in
/// column-major order as one-dimensional arrays, and subscripts are
/// converted into an offset from the first element.

#ifndef CPROVER_FORTRAN_FORTRAN_TYPECHECK_H
#define CPROVER_FORTRAN_FORTRAN_TYPECHECK_H

#include <util/exception_utils.h>
#include <util/find_symbols.h>
#include <util/message.h>
#include <util/mp_arith.h>
#include <util/namespace.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/symbol.h>
#include <util/symbol_table_base.h>

#include "fortran_parse_tree.h"

#include <array>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

/// A program that violates the rules of the language, found during
/// semantic analysis.
class fortran_semantic_errort : public invalid_source_file_exceptiont
{
public:
  fortran_semantic_errort(
    const source_locationt &location,
    const std::string &message)
    : invalid_source_file_exceptiont(message, location)
  {
  }
};

/// The language id of symbols that the Fortran front-end creates.
#define ID_fortran "fortran"

/// Which of the restrictions that the standard places on executions are
/// checked by assertions, following CBMC's options of the same names.
struct fortran_checkst
{
  /// subscripts within the bounds of their dimension (F2023 9.5.3.1),
  /// substrings within their parent string (F2023 9.4.1)
  bool bounds = true;
  /// an INTEGER zero raised to a negative power (F2023 10.1.5.2.4)
  bool div_by_zero = true;
};

class fortran_typecheckt
{
public:
  fortran_typecheckt(
    symbol_table_baset &symbol_table,
    message_handlert &message_handler,
    const fortran_checkst &checks = {});

  /// Adds a symbol for each external procedure and the main program of
  /// \p file, with its type but without its body, so that calls in
  /// other files can be typed.
  void add_interfaces(const fortran_filet &file);

  /// Converts the program units of \p file for which \p selected holds.
  void convert(
    const fortran_filet &file,
    const std::function<bool(const fortran_program_unitt &)> &selected);

  /// The function name that gfortran gives the external procedure, or
  /// the main program, \p unit.
  static irep_idt procedure_id(const fortran_program_unitt &unit);

  /// Adds the symbols that the conversion of floating-point operations
  /// needs, if they are missing.
  static void add_support_symbols(symbol_table_baset &symbol_table);

  /// the expression of \p symbol, at \p location
  static symbol_exprt
  symbol_expr(const symbolt &symbol, const source_locationt &location)
  {
    symbol_exprt result = symbol.symbol_expr();
    result.add_source_location() = location;
    return result;
  }

  /// the kind type parameter of an INTEGER, REAL, COMPLEX or LOGICAL
  /// type
  static std::size_t kind_of(const typet &);

protected:
  symbol_table_baset &symbol_table;
  namespacet ns;
  messaget log;
  fortran_checkst checks;

  /// a restriction on executions that an assertion checks
  struct checkt
  {
    exprt condition;
    irep_idt property_class;
    std::string description;
  };
  /// \p value, evaluated after \p setup and assertions of \p conditions
  exprt with_checks(
    exprt value,
    code_blockt setup,
    const std::vector<checkt> &conditions,
    const source_locationt &);

  // ---- types ----

  /// The type of a type specifier, or of the implicit type rule. A
  /// CHARACTER length that is a specification expression but not
  /// constant is returned in \p length_spec, with a type of nil length
  /// until it converts; without \p length_spec it is an error.
  typet convert_type(
    const fortran_type_spect &,
    const source_locationt &,
    const fortran_exprt **length_spec = nullptr);
  static typet integer_type(std::size_t kind = 4);
  /// whether REAL(\p kind) and COMPLEX(\p kind) exist on the target:
  /// kinds 4, 8 and 16, and 10 on x86
  static bool is_real_kind(std::size_t kind);
  static typet real_type(std::size_t kind = 4);
  static typet logical_type(std::size_t kind = 4);
  static typet complex_type(std::size_t kind = 4);
  static typet character_type(std::size_t length);
  static bool is_integer(const typet &);
  static bool is_real(const typet &);
  static bool is_complex(const typet &);
  static bool is_logical(const typet &);
  static bool is_character(const typet &);
  static bool is_numeric(const typet &);

  // ---- entities of the current program unit ----

  /// One dimension of an array: bounds as expressions of default
  /// integer type; upper is nil for the last dimension of an
  /// assumed-size array.
  struct dimensiont
  {
    exprt lower;
    exprt upper;
  };

  /// A name in the current scoping unit (F2023 19.3).
  struct entityt
  {
    enum class kindt
    {
      /// not yet classified: only an implicit or explicit type
      UNKNOWN,
      VARIABLE,
      /// a named constant (PARAMETER)
      CONSTANT,
      EXTERNAL,
      INTRINSIC,
      STATEMENT_FUNCTION
    };
    kindt kind = kindt::UNKNOWN;
    std::string name;
    /// the type of the entity, or of an element of an array; nil until
    /// known
    typet type = typet{ID_nil};
    bool has_explicit_type = false;
    /// the array specification, converted into dimensions once all
    /// declarations are known
    const fortran_array_spect *array_spec = nullptr;
    std::vector<dimensiont> dimensions;
    /// a CHARACTER length that is a specification expression but not a
    /// constant expression (F2023 8.3): converted, like the bounds, once
    /// the specification part has given each object its storage
    const fortran_exprt *length_spec = nullptr;
    /// the bounds or the length, or the definition of a statement
    /// function, are being converted: they cannot refer to the entity
    /// itself
    bool completing = false;
    bool is_dummy = false;
    /// the result of a CHARACTER function, which is passed like a dummy
    bool is_result = false;
    bool is_saved = false;
    /// the position of the dummy argument, for a dummy argument
    std::size_t dummy_index = 0;
    /// the symbol of the variable; for a dummy, a pointer to the actual
    /// argument
    irep_idt symbol;
    /// the function of the scoping unit that declares the entity
    irep_idt scope;
    /// EXTERNAL: the function, if not `name_` (module and internal
    /// procedures)
    irep_idt procedure;
    /// for an object in a common block or an equivalence class: the
    /// symbol of the array of bytes that holds it, and its offset there
    irep_idt storage;
    mp_integer storage_offset = 0;
    /// CONSTANT: the value
    exprt value;
    /// STATEMENT_FUNCTION: the dummy argument names and the expression
    const fortran_exprt *definition = nullptr;
    std::vector<std::string> statement_function_dummies;
    source_locationt location;
  };

  /// The program unit being converted.
  struct unitt
  {
    const fortran_program_unitt *unit = nullptr;
    /// the host of a module procedure or an internal procedure, whose
    /// entities are accessible by host association (F2023 19.5.1.4)
    unitt *host = nullptr;
    /// a module, or the module of a module procedure
    std::string module;
    /// only the interface is computed: DATA is not applied
    bool interface_only = false;
    /// accessibility in a module (F2023 8.5.2)
    bool default_private = false;
    std::set<std::string> private_names;
    std::set<std::string> public_names;
    fortran_program_unitt::kindt kind;
    std::string name;
    irep_idt function;
    /// implicit typing rules for the letters a to z; nil after
    /// IMPLICIT NONE
    std::array<typet, 26> implicit_types;
    std::map<std::string, entityt> entities;
    std::vector<std::string> dummies;
    /// the number of alternate return dummies `*`
    std::size_t alternate_returns = 0;
    /// FUNCTION: the result variable
    std::string result;
    /// statements before the first executable one
    std::set<const fortran_stmtt *> specification;
    /// the labels of ASSIGN statements
    std::set<std::string> assigned_labels;
    std::size_t temporaries = 0;
    /// SAVE without a list: every local variable is saved
    bool save_all = false;
    /// the local variables, which the body declares
    std::vector<irep_idt> locals;
    /// the automatic objects, which the body declares after the code on
    /// entry has evaluated their bounds
    std::vector<irep_idt> automatic;
    /// the objects of each common block, in order
    std::map<irep_idt, std::vector<std::string>> common_members;
    /// the size in bytes of each common block as this unit declares it
    std::map<irep_idt, mp_integer> common_sizes;
    /// the initial values from DATA statements: per entity, per element
    struct data_assignmentt
    {
      std::string entity;
      mp_integer offset;
      const fortran_exprt *range;
      exprt value;
    };
    std::vector<data_assignmentt> data;
    /// initializations in type declarations (F2023 8.4): applied as
    /// DATA statements once the bounds are known
    std::vector<std::pair<std::string, exprt>> initializers;
    /// the elements that DATA statements define entirely
    std::set<std::pair<std::string, mp_integer>> data_defined;
    /// the labels of executable statements, normalised
    std::set<std::string> branch_targets;
    /// the EQUIVALENCE statements
    std::vector<const fortran_stmtt *> equivalences;
    /// code that runs on entry, before the first executable statement:
    /// the bounds of adjustable arrays (F2023 8.5.8.2), with the dummy
    /// arguments each assignment reads
    std::vector<std::pair<codet, find_symbols_sett>> entry;
    /// the entry points (F2023 15.6.2.6): the subprogram itself, then
    /// those of its ENTRY statements
    struct entry_pointt
    {
      std::string name;
      std::vector<std::string> dummies;
      std::size_t alternate_returns = 0;
      const fortran_stmtt *stmt = nullptr;
    };
    std::vector<entry_pointt> entry_points;
  };
  unitt unit;

  /// processes the specification part of a program unit, which \p host
  /// contains if it is a module or an internal procedure
  void begin_unit(
    const fortran_program_unitt &,
    unitt *host = nullptr,
    bool interface_only = false);
  void process_specification_part();
  void process_specification(const fortran_stmtt &);
  void process_type_declaration(const fortran_stmtt &);
  /// records the array specification of an entity
  void process_dimension(const fortran_array_spect &, entityt &);
  /// converts the bounds of the array specification of an entity
  void convert_dimensions(entityt &);
  /// converts the bounds and the length of \p entity that the
  /// specification part gives as expressions, if not done yet; they may
  /// refer to other entities, which are completed first
  void complete_specification(entityt &);
  /// completes an object of a common block or an equivalence class,
  /// whose bounds and length are constant (C8110, C8123)
  void complete_storage_layout(entityt &);
  void process_parameter(const std::string &, const fortran_exprt &);
  /// the CHARACTER type of a length selector (R722): constant, or `*`
  /// (a nil size until the length is known); nullopt for a
  /// specification expression that is not constant, which converts
  /// later with complete_specification
  std::optional<typet>
  character_type_of_length(const fortran_exprt &, const source_locationt &);
  /// the CHARACTER type of a length that is a specification expression
  typet specification_length_type(const fortran_exprt &);
  static bool is_assumed_length(const typet &);
  /// the pointer type of a dummy argument, as gfortran passes it
  static typet dummy_pointer_type(const entityt &);
  /// the type of a procedure argument whose interface is not known: a
  /// pointer to a function of any arguments
  static typet procedure_pointer_type();
  /// marks the dummy arguments that are procedures (F2023 15.2.2.4): those
  /// with the EXTERNAL attribute and those referenced as procedures
  void classify_dummy_procedures();
  /// the address of a procedure that is an actual argument (F2023
  /// 15.5.2.9)
  exprt procedure_argument(entityt &, const source_locationt &);
  /// a function that computes the intrinsic function \p name with its
  /// arguments by reference, for a specific name that is an actual
  /// argument (F77 15.10, F2023 Table 16.3)
  irep_idt intrinsic_wrapper(const std::string &name, const source_locationt &);
  /// a reference to a dummy procedure: a call through its pointer
  side_effect_expr_function_callt call_dummy_procedure(
    entityt &,
    exprt::operandst arguments,
    const typet &return_type,
    const source_locationt &);
  /// the length of an assumed-length dummy or function result: its hidden
  /// parameter
  void resolve_assumed_lengths();
  /// the symbol of a hidden parameter of the current procedure, such as
  /// the length of a CHARACTER dummy
  symbol_exprt hidden_parameter(const std::string &base, const typet &);
  /// whether the current unit is a CHARACTER function
  bool has_character_result() const;
  /// whether the current unit has ENTRY statements; it is then a master
  /// function with the index of the entry point as its first argument,
  /// which a function for each entry point calls, as in gfortran
  bool has_entries() const
  {
    return unit.entry_points.size() > 1;
  }
  /// collects the ENTRY statements of the unit
  void collect_entry_points();
  /// the type of the function of entry point \p k
  code_typet entry_type(std::size_t k);
  /// the function of entry point \p k, which calls the master function
  void define_entry(std::size_t k, const source_locationt &);
  /// the size of the largest result of the entry points of a function
  mp_integer result_buffer_size();
  /// the code label of entry point \p k
  static irep_idt entry_label(std::size_t k);
  void process_implicit(const fortran_stmtt &);
  void process_common(const fortran_stmtt &);
  /// computes the offsets of the objects in common blocks
  void layout_common_blocks();
  /// gives the objects of each equivalence class (F2023 8.10.1) storage
  /// in common or of their own
  void process_equivalences();
  /// creates the symbol of a common block, or enlarges it
  void ensure_common_block(
    const irep_idt &id,
    const mp_integer &size,
    const source_locationt &);
  void process_data(const fortran_stmtt &);
  /// the entity as a scalar variable
  exprt scalar_designator(entityt &, const source_locationt &);
  /// gives the bounds of adjustable arrays the values they have on entry
  void fix_bounds_on_entry();
  /// an element, or a substring of one, that a DATA statement defines
  struct data_targett
  {
    entityt *entity;
    /// the element of an array, 0 for a scalar
    mp_integer offset;
    /// the substring range, or null
    const fortran_exprt *range;
  };
  /// the elements that a DATA statement object (R839) designates
  void
  data_targets(const fortran_exprt &object, std::vector<data_targett> &targets);
  /// gives the variables initialized by DATA statements static storage,
  /// and adds a function that assigns their initial values before the
  /// program starts
  void apply_data();
  /// the offset from the first element of an array of the element that
  /// \p part_ref designates with constant subscripts
  mp_integer
  constant_element_offset(const entityt &, const fortran_exprt &part_ref);
  void add_statement_function(const fortran_stmtt &);
  /// the number of elements of an array with constant bounds, or 1
  std::optional<mp_integer> element_count(const entityt &);
  /// the size in bytes of an object
  mp_integer object_size(const entityt &);

  /// the entity that a reference names: local, or by host association
  entityt &lookup(const std::string &name, const source_locationt &);
  /// the local entity that a specification statement names
  entityt &declare(const std::string &name, const source_locationt &);
  /// the function of a module procedure or an internal procedure
  static irep_idt contained_id(const unitt &host, const std::string &name);
  /// the function that an EXTERNAL entity names
  static irep_idt callee_id(const entityt &);
  /// converts a program unit with its internal or module procedures
  void convert_unit(const fortran_program_unitt &, unitt *host);
  /// adds the interfaces of the procedures that \p program_unit
  /// contains, and entities for them in the current unit
  void declare_contained(const fortran_program_unitt &program_unit);
  /// USE association (F2023 14.2.2)
  void use_module(const fortran_stmtt &);
  /// records the public entities of the current module for USE
  void write_module_manifest();
  /// the symbol that describes module \p name for USE
  static irep_idt manifest_id(const std::string &name);
  typet implicit_type(const std::string &name, const source_locationt &);
  /// creates the symbol of a variable on first use
  const symbolt &variable_symbol(entityt &);
  /// the parameter symbol of a dummy procedure
  const symbolt &procedure_symbol(entityt &);
  symbol_exprt new_temporary(const typet &, const source_locationt &);

  /// the type of the procedure \p unit as gfortran passes its arguments
  code_typet procedure_type();

  // ---- expressions ----

  /// The value of an expression; logical values have type bool.
  exprt convert_expr(const fortran_exprt &);
  exprt convert_literal(const fortran_exprt &);
  exprt convert_name(const fortran_exprt &);
  exprt convert_part_ref(const fortran_exprt &);
  exprt convert_binary(const fortran_exprt &);
  exprt convert_unary(const fortran_exprt &);
  exprt convert_power(exprt base, exprt exponent, const source_locationt &);
  /// The value of \p base ** \p exponent, with an INTEGER \p exponent, in
  /// a constant expression: the operations that the function of
  /// power_function performs at execution time, evaluated during
  /// translation with round-to-nearest. Nothing if \p base or
  /// \p exponent does not evaluate to a constant.
  std::optional<exprt> constant_power(
    const exprt &base,
    const exprt &exponent,
    const source_locationt &);
  exprt convert_function_call(entityt &, const fortran_exprt &);
  exprt convert_intrinsic(const std::string &name, const fortran_exprt &);
  /// the name of the function of the C library that computes \p base for
  /// \p type, a REAL or COMPLEX type: sqrtf, sqrt or sqrtl for the C type
  /// with the representation of \p type, or sqrtf128 for binary128 where
  /// that is not long double
  std::string c_math_name(
    const std::string &base,
    const typet &type,
    const source_locationt &);
  /// The function of the C library, named by c_math_name, that computes
  /// \p operation, described as in a diagnostic. In a constant
  /// expression, whose value CBMC does not compute with the C library
  /// during translation, it throws not_constantt instead.
  symbol_exprt c_math_function(
    const std::string &operation,
    const std::string &base,
    const typet &type,
    const std::vector<typet> &parameters,
    const typet &return_type,
    const source_locationt &);
  /// whether \p name is that of a standard intrinsic function, or with
  /// \p subroutine of a standard intrinsic subroutine (F2023 Tables
  /// 16.1, 16.2 and 16.3): a reference of that kind to a name that the
  /// scoping unit does not establish is to the intrinsic (15.5.5.4)
  static bool is_standard_intrinsic(const std::string &name, bool subroutine);
  /// the intrinsic inquiry functions about the type of their argument
  /// (F2023 16.7, 16.9) and SELECTED_INT_KIND and SELECTED_REAL_KIND, all
  /// of them constant expressions if their arguments are (10.1.12); nil
  /// if \p name is none of them
  exprt convert_inquiry(const std::string &name, const fortran_exprt &);
  /// the type of the argument of an inquiry function: the declared type
  /// of a variable or an array element, whose value need not be defined
  /// and whose storage is not referenced (F2023 16.1)
  typet inquiry_type(const fortran_exprt &);
  /// the actual arguments of intrinsic procedure \p name, in the order of
  /// its dummy arguments \p keywords (F2023 Table 16.1): positional ones,
  /// then keyword ones; nullptr for an absent optional argument
  std::vector<const fortran_exprt *> intrinsic_arguments(
    const std::string &name,
    const fortran_exprt &,
    const std::vector<std::string> &keywords);
  exprt convert_statement_function(entityt &, const fortran_exprt &);

  /// The object that a variable, array element or dummy argument
  /// designates.
  exprt convert_designator(const fortran_exprt &);
  exprt array_element(
    entityt &,
    const fortran_exprt &subscripts_of,
    const source_locationt &);
  /// the element of an array at an offset from its first element
  exprt element_at(entityt &, const exprt &offset, const source_locationt &);
  /// the address of the first element of an array, or of a scalar
  exprt address_of_entity(entityt &, const source_locationt &);
  /// whether an entity is a local variable with a symbol of its own
  /// (not a dummy argument, or an object in a common block or an
  /// equivalence class)
  static bool has_own_storage(const entityt &);

  /// the arguments of a call by reference, with the types of the
  /// dummies if known
  /// the arguments of a call by reference, then the lengths of the
  /// CHARACTER arguments; converted to the types of the dummies if
  /// known, after \p leading hidden ones (a CHARACTER result)
  exprt::operandst convert_arguments(
    const fortran_exprst &arguments,
    std::size_t first,
    const code_typet *callee_type,
    std::size_t leading,
    const source_locationt &);

  /// \p value converted to \p type, as assignment and argument
  /// association do (F2023 10.2.1.3)
  exprt convert_to(const exprt &value, const typet &type);
  /// the value as a bool, for a logical value
  exprt to_bool(const exprt &);
  /// the type that a numeric operation on \p a and \p b has
  typet
  numeric_result_type(const typet &a, const typet &b, const source_locationt &);
  /// the value of a constant expression (array bounds, PARAMETER, DATA)
  exprt constant_value(const fortran_exprt &);
  /// the constant \p value converted to \p type as intrinsic assignment
  /// converts it (F2023 10.2.1.3), rounding as constant expressions do
  exprt convert_constant(const exprt &value, const typet &type);
  // ---- CHARACTER data (fortran_typecheck_character.cpp) ----

  /// CHARACTER(len=length), for a length of type signedbv 64 that need
  /// not be constant
  static typet character_type(const exprt &length);
  /// the length of a CHARACTER object, as signedbv 64
  static exprt character_length(const exprt &object);
  /// a pointer to the first character of a CHARACTER object
  static exprt character_address(const exprt &object);
  /// the generated function `__fortran_character_<helper>`: assign,
  /// compare, concatenate, index or havoc
  irep_idt character_helper(const std::string &helper);
  /// code that assigns \p value to \p target (F2023 10.2.1.3)
  codet character_assign(
    const exprt &target,
    const exprt &value,
    const source_locationt &);
  /// -1, 0 or 1 as \p a collates before, as or after \p b
  exprt
  character_compare(const exprt &a, const exprt &b, const source_locationt &);
  /// INDEX(s, t)
  exprt
  character_index(const exprt &s, const exprt &t, const source_locationt &);
  /// code that gives \p object nondeterministic characters
  codet character_havoc(const exprt &object, const source_locationt &);
  /// a temporary CHARACTER object of \p length that \p initialize
  /// defines, given the object
  exprt character_temporary(
    const exprt &length,
    const std::function<codet(const exprt &)> &initialize,
    const source_locationt &);
  exprt character_concatenation(
    const exprt &a,
    const exprt &b,
    const source_locationt &);
  /// \p value with \p length characters, as assignment gives it
  exprt character_of_length(
    const exprt &value,
    const exprt &length,
    const source_locationt &);
  /// the static object that holds a literal
  exprt character_literal(const std::string &text, const source_locationt &);
  /// the text of a literal object
  std::optional<std::string> character_text(const exprt &object);
  /// the value of a constant CHARACTER expression (F2023 10.1.12)
  std::optional<std::string> character_constant(const fortran_exprt &);
  /// whether \p expr is a substring designator (R908), `name(range)` or
  /// `element(range)`
  static bool is_substring(const fortran_exprt &expr);
  /// the CHARACTER variable or array element of a substring designator
  static const fortran_exprt &substring_parent(const fortran_exprt &expr);
  /// the substring \p range of \p parent (F2023 9.4.1), with checks of
  /// its starting and ending points
  exprt substring(
    const exprt &parent,
    const fortran_exprt &range,
    const source_locationt &);
  std::optional<mp_integer> integer_constant(const fortran_exprt &);

  /// Thrown while a constant expression (F2023 10.1.12) is converted when
  /// the expression refers to a variable or to a procedure that is not
  /// intrinsic: the expression is not constant. It is also thrown for an
  /// operation that would call the C library, which CBMC does not
  /// evaluate during translation; \p library_operation then describes it.
  struct not_constantt
  {
    std::string library_operation;
  };
  /// the library_operation of the not_constantt that the last
  /// try_constant caught, if any
  std::string library_operation_in_constant;
  /// set while an expression converts that must be constant; a
  /// reference to a variable or a procedure then throws not_constantt
  /// before it creates a symbol or classifies an entity
  bool constant_only = false;
  /// for a reference to a variable or a procedure, which a constant
  /// expression cannot contain: throws not_constantt if only a constant
  /// expression may convert
  void non_constant_reference() const
  {
    if(constant_only)
      throw not_constantt{};
  }
  /// the value of \p expr if it is a constant expression; it refers to
  /// named constants only, so that it converts the same anywhere in the
  /// specification part. An inquiry about a variable, such as LEN of a
  /// variable of constant length, is constant (F2023 10.1.12) but counts
  /// as not constant here.
  std::optional<exprt> try_constant(const fortran_exprt &expr);
  /// Reports an error at \p location if an INTEGER operation or
  /// conversion in \p expr, a constant expression whose rounding mode is
  /// bound, has a value that the kind of its result cannot represent:
  /// 10.1.5.2.4 prohibits it, and the simplifier would wrap around.
  void check_integer_range(const exprt &expr, const source_locationt &);

  // ---- statements ----

  /// the statements of the current unit, up to its END statement
  code_blockt convert_statements();
  /// the body: the declarations of the local variables, the code on
  /// entry, then \p statements
  code_blockt assemble_body(code_blockt statements);
  /// collects the labels of branch targets and of ASSIGN statements
  void collect_labels();
  void convert_block(const fortran_blockt &, code_blockt &dest);
  void convert_node(const fortran_nodet &, code_blockt &dest);
  void convert_construct(const fortran_constructt &, code_blockt &dest);
  void convert_do(const fortran_constructt &, code_blockt &dest);
  void convert_if(const fortran_constructt &, code_blockt &dest);
  /// converts a statement; its label is added by the caller
  void convert_stmt(const fortran_stmtt &, code_blockt &dest);
  void convert_assignment(const fortran_stmtt &, code_blockt &dest);
  void convert_call(const fortran_stmtt &, code_blockt &dest);
  /// the branches to the alternate return labels (F2023 15.6.2.7)
  void branch_on_alternate_return(
    const exprt &call,
    const std::vector<std::string> &labels,
    const source_locationt &,
    code_blockt &dest);
  void convert_io(const fortran_stmtt &, code_blockt &dest);
  /// the items of an input/output list: input items are given
  /// nondeterministic values, output items are evaluated
  void convert_io_items(
    const fortran_exprst &items,
    bool is_input,
    code_blockt &dest);
  void convert_goto(const fortran_stmtt &, code_blockt &dest);
  void convert_exit_cycle(const fortran_stmtt &, code_blockt &dest);
  void add_label(const fortran_stmtt &, code_blockt &dest);
  /// the code label of a statement label, and whether it is a branch
  /// target
  irep_idt branch_target(const std::string &label, const source_locationt &);
  /// a return; for a subroutine with alternate returns, the number of
  /// the alternate return \p alternate, or of none
  codet return_code(
    const source_locationt &,
    const exprt &alternate = static_cast<const exprt &>(get_nil_irep()));
  /// code that assigns \p value to \p target (F2023 10.2.1.3)
  codet
  assign(const exprt &target, const exprt &value, const source_locationt &);
  /// code that gives \p target a nondeterministic value
  codet havoc(const exprt &target, const source_locationt &);
  /// \p value in a temporary, unless it is a constant
  exprt evaluate_once(
    const exprt &value,
    code_blockt &dest,
    const source_locationt &);

  /// the labels that EXIT and CYCLE jump to, for the enclosing DO
  /// constructs
  struct loopt
  {
    std::string name;
    irep_idt cycle_label;
    irep_idt exit_label;
  };
  std::vector<loopt> loops;
  std::size_t next_internal_label = 0;
  irep_idt new_internal_label(const std::string &prefix);

  [[noreturn]] void
  error(const source_locationt &location, const std::string &message) const
  {
    throw fortran_semantic_errort{location, message};
  }
};

#endif // CPROVER_FORTRAN_FORTRAN_TYPECHECK_H
