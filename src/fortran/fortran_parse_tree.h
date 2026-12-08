/*******************************************************************\

Module: Fortran Parse Tree

Author: Kiro

\*******************************************************************/

/// \file
/// Parse tree of a Fortran source file. The structure follows the syntax
/// rules of Fortran 2023 (J3/24-007, cited as "F2023 Rnnn"). Names are
/// stored in lower case. Like a compiler's parse tree before semantic
/// analysis, it does not distinguish what only declarations can decide:
/// `a(i)` is a PART_REF whether `a` is an array or a function, and
/// `f(x) = e` is an assignment even where it defines a statement
/// function.

#ifndef CPROVER_FORTRAN_FORTRAN_PARSE_TREE_H
#define CPROVER_FORTRAN_FORTRAN_PARSE_TREE_H

#include <util/source_location.h>

#include <iosfwd>
#include <memory>
#include <string>
#include <variant>
#include <vector>

struct fortran_exprt;
struct fortran_stmtt;
struct fortran_program_unitt;

using fortran_expr_ptrt = std::unique_ptr<fortran_exprt>;
using fortran_stmt_ptrt = std::unique_ptr<fortran_stmtt>;
using fortran_exprst = std::vector<fortran_expr_ptrt>;

/// Intrinsic binary operators (F2023 10.1.2), plus defined operators.
enum class fortran_binary_opt
{
  POWER,
  MULTIPLY,
  DIVIDE,
  ADD,
  SUBTRACT,
  CONCAT,
  EQ,
  NE,
  LT,
  LE,
  GT,
  GE,
  AND,
  OR,
  EQV,
  NEQV,
  /// `.name.`; the name is in fortran_exprt::text
  DEFINED
};

/// Intrinsic unary operators (F2023 10.1.2), plus defined operators.
enum class fortran_unary_opt
{
  PLUS,
  MINUS,
  NOT,
  /// `.name.`; the name is in fortran_exprt::text
  DEFINED
};

std::string to_string(fortran_binary_opt);
std::string to_string(fortran_unary_opt);

struct fortran_exprt
{
  enum class kindt
  {
    /// text: digits; kind_param: optional kind (R708)
    INTEGER_LITERAL,
    /// text: digits, written with a `u` suffix (extension); kind_param:
    /// optional kind
    UNSIGNED_LITERAL,
    /// text: the literal as written, in lower case (R714)
    REAL_LITERAL,
    /// operands: real part, imaginary part (R718)
    COMPLEX_LITERAL,
    /// text: the value, with delimiters removed and doubled delimiters
    /// undone (R724); kind_param: optional kind prefix
    CHARACTER_LITERAL,
    /// text: "true" or "false" (R725)
    LOGICAL_LITERAL,
    /// text: the literal as written, in lower case, e.g. z'ff' (R764)
    BOZ_LITERAL,
    /// text: the characters after the H (FORTRAN 66; deleted in F77)
    HOLLERITH_LITERAL,
    /// text: a name
    NAME,
    /// `base(args)`: an array element or section, a function reference
    /// or a substring (R912); operands[0] is the base, operands[1..] are
    /// the subscripts or arguments
    PART_REF,
    /// `base%name` (R913); operands[0] is the base, text the component
    COMPONENT,
    /// `base(range)` following a PART_REF, i.e. a substring of an array
    /// element (R908); operands[0] is the base, operands[1] a RANGE
    SUBSTRING,
    /// operands[0] op operands[1]
    BINARY,
    /// op operands[0]
    UNARY,
    /// `(operands[0])`: parentheses are significant (F2023 10.1.8)
    PAREN,
    /// `(/ ... /)` or `[ ... ]` (R769); operands are the values and
    /// IMPLIED_DOs; text: optional type-spec as written
    ARRAY_CONSTRUCTOR,
    /// `(operands, variable = control)` in data statements, array
    /// constructors and input/output lists (R774, R1220, R842)
    IMPLIED_DO,
    /// `[lower] : [upper] [: stride]` (R921, R908); operands has three
    /// entries, each possibly null
    RANGE,
    /// `keyword = operands[0]` in argument lists and specifier lists;
    /// text: the keyword
    KEYWORD,
    /// `*label` as an actual argument (R1524); text: the label
    ALT_RETURN,
    /// `*`, e.g. a list-directed format or a default unit
    STAR,
    /// `base[cosubscripts]` (R924); operands[0] is the base, operands[1..]
    /// the cosubscripts and, as KEYWORDs, STAT=, TEAM=, TEAM_NUMBER=
    IMAGE_SELECTOR
  };

  kindt kind;
  source_locationt location;
  std::string text;
  std::string kind_param;
  fortran_binary_opt binary_op = fortran_binary_opt::ADD;
  fortran_unary_opt unary_op = fortran_unary_opt::PLUS;
  fortran_exprst operands;
  /// IMPLIED_DO only: variable (a NAME), first, last and optional step
  fortran_exprst control;

  explicit fortran_exprt(kindt _kind) : kind(_kind)
  {
  }
  fortran_exprt(const fortran_exprt &) = delete;
  fortran_exprt &operator=(const fortran_exprt &) = delete;
};

/// An intrinsic or derived type specifier (R702, R703, R704), with the
/// `*n` length extension of many compilers (e.g. `REAL*8`).
struct fortran_type_spect
{
  enum class kindt
  {
    NONE,
    INTEGER,
    REAL,
    DOUBLE_PRECISION,
    COMPLEX,
    /// `DOUBLE COMPLEX` (extension)
    DOUBLE_COMPLEX,
    CHARACTER,
    LOGICAL,
    /// `BYTE` (extension)
    BYTE,
    /// `UNSIGNED` (extension of gfortran and Flang)
    UNSIGNED,
    /// `TYPE(name)`
    DERIVED,
    /// `CLASS(name)` or `CLASS(*)`
    CLASS
  };
  kindt kind = kindt::NONE;
  /// `(kind=e)` or `(e)`; for CHARACTER, the KIND= value
  fortran_expr_ptrt kind_selector;
  /// `*n` after the type keyword (extension except for CHARACTER),
  /// as written
  std::string star_size;
  /// CHARACTER only: length; a STAR for `*`, a STAR with text ":" for
  /// a deferred length; with star_length, as for fortran_entityt
  fortran_expr_ptrt char_length;
  /// CHARACTER only: the length was given as `*len` (R723), not in
  /// parentheses (R721)
  bool star_length = false;
  /// DERIVED, CLASS: the type name, "*" for TYPE(*) and CLASS(*)
  std::string derived_name;
  /// DERIVED, CLASS: type parameter values (R754), possibly KEYWORDs,
  /// STARs (`*`) and STARs with text ":"
  fortran_exprst type_parameters;
  bool has_type_parameters = false;

  bool empty() const
  {
    return kind == kindt::NONE;
  }
};

/// One dimension of an array specification (R815).
struct fortran_dimensiont
{
  enum class kindt
  {
    /// `[lower:] upper`
    EXPLICIT,
    /// `[lower:] *`, the last dimension of an assumed-size array
    ASSUMED_SIZE,
    /// `[lower] :`, assumed or deferred shape
    COLON,
    /// `..`, assumed rank
    ASSUMED_RANK
  };
  kindt kind = kindt::EXPLICIT;
  fortran_expr_ptrt lower;
  fortran_expr_ptrt upper;
};

using fortran_array_spect = std::vector<fortran_dimensiont>;

/// An attribute specifier in a type declaration (R802).
struct fortran_attributet
{
  enum class kindt
  {
    ALLOCATABLE,
    ASYNCHRONOUS,
    BIND,
    CONTIGUOUS,
    DIMENSION,
    EXTERNAL,
    INTENT,
    INTRINSIC,
    OPTIONAL,
    PARAMETER,
    POINTER,
    PRIVATE,
    PROTECTED,
    PUBLIC,
    SAVE,
    TARGET,
    VALUE,
    VOLATILE,
    /// `CODIMENSION [coarray-spec]` (R802)
    CODIMENSION,
    /// type parameter definitions (R732)
    KIND,
    LEN,
    /// procedure components and bindings (R742, R752)
    PASS,
    NOPASS,
    NON_OVERRIDABLE,
    DEFERRED
  };
  kindt kind;
  /// INTENT: "in", "out" or "inout"; PASS: the argument name, if any
  std::string intent;
  /// DIMENSION: the array spec; CODIMENSION: the coarray spec (R811)
  fortran_array_spect array_spec;
  /// BIND only: the NAME= value, if any
  fortran_expr_ptrt bind_name;
};

/// A value in a DATA statement (R844): `[repeat *] value`.
struct fortran_data_valuet
{
  /// the `r` of `r*c`, or null
  fortran_expr_ptrt repeat;
  fortran_expr_ptrt value;
};

/// An entity in a declaration (R803), a COMMON block object (R874), or
/// a name in an attribute statement.
struct fortran_entityt
{
  std::string name;
  fortran_array_spect array_spec;
  /// `[coarray-spec]` (R811)
  fortran_array_spect coarray_spec;
  /// `*len` after the name (CHARACTER, and the size extension): an
  /// INTEGER_LITERAL for `*n`, a STAR for `*(*)` or `*(:)`, a PAREN for
  /// `*(expr)`
  fortran_expr_ptrt char_length;
  /// `= expr` or, with is_pointer_init, `=> expr`
  fortran_expr_ptrt initializer;
  bool is_pointer_init = false;
  /// `/name/` in a SAVE statement, i.e. a common block name
  bool is_common_block = false;
  /// `/values/` initialisation after the entity (DEC extension)
  std::vector<fortran_data_valuet> data_values;
};

/// The prefix of a SUBROUTINE or FUNCTION statement (R1526).
struct fortran_prefixt
{
  fortran_type_spect type;
  /// "recursive", "pure", "elemental", "impure", "module",
  /// "non_recursive", in source order
  std::vector<std::string> specifiers;
  /// the number of specifiers before the type, if there is one
  std::size_t type_index = 0;
};

/// PROGRAM, SUBROUTINE, FUNCTION, ENTRY, BLOCK DATA, MODULE statements.
struct fortran_unit_stmtt
{
  fortran_prefixt prefix;
  std::string name;
  /// dummy argument names; "*" for an alternate return (R1536)
  std::vector<std::string> dummies;
  bool has_dummy_list = false;
  std::string result;
  /// SUBMODULE: the parent identifier, `ancestor[:parent]` (R1418)
  std::string parent;
  bool has_bind = false;
  fortran_expr_ptrt bind_name;
};

/// END statements of program units and constructs.
struct fortran_end_stmtt
{
  enum class kindt
  {
    /// a plain `END` that ends a program unit
    UNIT,
    PROGRAM,
    SUBROUTINE,
    FUNCTION,
    BLOCK_DATA,
    MODULE,
    INTERFACE,
    IF,
    DO,
    SELECT,
    TYPE,
    WHERE,
    FORALL,
    BLOCK,
    ASSOCIATE,
    CRITICAL,
    ENUM,
    SUBMODULE,
    PROCEDURE
  };
  kindt kind;
  std::string name;
};

/// Type declaration statement (R801).
struct fortran_type_declt
{
  fortran_type_spect type;
  std::vector<fortran_attributet> attributes;
  bool has_double_colon = false;
  std::vector<fortran_entityt> entities;
};

/// Attribute specification statements (R813 and following), and
/// EXTERNAL, INTRINSIC, IMPORT.
struct fortran_attribute_stmtt
{
  /// INTENT: "in", "out" or "inout"
  std::string intent;
  /// BIND: the NAME= value, if any
  fortran_expr_ptrt bind_name;
  std::vector<fortran_entityt> entities;
};

/// IMPLICIT statement (R863).
struct fortran_implicit_stmtt
{
  struct spect
  {
    fortran_type_spect type;
    /// letter ranges, e.g. {'a','h'}
    std::vector<std::pair<char, char>> letters;
  };
  bool is_none = false;
  /// IMPLICIT NONE (TYPE, EXTERNAL), F2018
  std::vector<std::string> none_specs;
  std::vector<spect> specs;
};

/// PARAMETER statement (R851).
struct fortran_parameter_stmtt
{
  std::vector<std::pair<std::string, fortran_expr_ptrt>> definitions;
};

/// COMMON statement (R873).
struct fortran_common_stmtt
{
  struct blockt
  {
    /// empty for blank common
    std::string name;
    std::vector<fortran_entityt> objects;
  };
  std::vector<blockt> blocks;
};

/// EQUIVALENCE statement (R870): each set is a list of designators.
struct fortran_equivalence_stmtt
{
  std::vector<fortran_exprst> sets;
};

/// DATA statement (R837).
struct fortran_data_stmtt
{
  struct sett
  {
    fortran_exprst objects;
    std::vector<fortran_data_valuet> values;
  };
  std::vector<sett> sets;
};

/// NAMELIST statement (R868).
struct fortran_namelist_stmtt
{
  std::vector<std::pair<std::string, std::vector<std::string>>> groups;
};

/// FORMAT statement (R1301). The specification is kept as text, with
/// blanks removed outside character context in fixed form.
struct fortran_format_stmtt
{
  std::string specification;
};

/// USE statement (R1409).
struct fortran_use_stmtt
{
  /// "", "intrinsic" or "non_intrinsic"
  std::string nature;
  std::string module;
  bool only = false;
  /// renames (local, use) or, with only, also plain names (name, "")
  /// and generic specs such as "operator(+)" (spec, "")
  std::vector<std::pair<std::string, std::string>> items;
};

/// INTERFACE block (R1501), including its END INTERFACE statement.
struct fortran_interface_blockt
{
  struct itemt
  {
    /// an interface body: a SUBROUTINE or FUNCTION with its
    /// specification part and END statement
    std::unique_ptr<fortran_program_unitt> body;
    /// or a `[MODULE] PROCEDURE [::] names` statement
    fortran_stmt_ptrt procedure;
  };
  bool is_abstract = false;
  /// generic spec as written in lower case, e.g. "name",
  /// "operator(+)", "assignment(=)"; empty for a specific interface
  std::string generic_spec;
  std::vector<itemt> items;
  fortran_stmt_ptrt end;
};

/// PROCEDURE declaration statement (R1512) and, inside an interface
/// block, the procedure statement (R1506).
struct fortran_procedure_stmtt
{
  bool is_module = false;
  /// declaration statement and binding: the interface name, if any
  std::string interface;
  std::vector<fortran_attributet> attributes;
  bool has_double_colon = false;
  std::vector<fortran_entityt> entities;
};

/// Assignment (R1032) and pointer assignment (R1033).
struct fortran_assignment_stmtt
{
  fortran_expr_ptrt lhs;
  fortran_expr_ptrt rhs;
};

/// GO TO forms, arithmetic IF and ASSIGN.
struct fortran_goto_stmtt
{
  /// label references, in source order
  std::vector<std::string> labels;
  /// computed GO TO: the selector; assigned GO TO and ASSIGN: the
  /// variable; arithmetic IF: the expression
  fortran_expr_ptrt expr;
};

/// Logical IF (R1139), IF-THEN (R1136), ELSE IF (R1137).
struct fortran_if_stmtt
{
  std::string construct_name;
  fortran_expr_ptrt condition;
  /// logical IF only
  fortran_stmt_ptrt action;
};

/// A concurrent header (R1125) of FORALL and DO CONCURRENT.
struct fortran_concurrent_headert
{
  fortran_type_spect type;
  struct controlt
  {
    std::string name;
    fortran_expr_ptrt lower;
    fortran_expr_ptrt upper;
    fortran_expr_ptrt step;
  };
  std::vector<controlt> controls;
  fortran_expr_ptrt mask;
};

/// FORALL statement (R1055) and FORALL construct statement (R1051).
struct fortran_forall_stmtt
{
  std::string construct_name;
  fortran_concurrent_headert header;
  /// FORALL statement only
  fortran_stmt_ptrt action;
};

/// DO statement (R1121).
struct fortran_do_stmtt
{
  enum class controlt
  {
    /// `DO [label]`
    NONE,
    /// `DO [label] [,] v = first, last [, step]`
    COUNTED,
    /// `DO [label] [,] WHILE (condition)`
    WHILE,
    /// `DO [label] [,] CONCURRENT header [locality]` (R1123)
    CONCURRENT
  };
  std::string construct_name;
  /// the terminating statement's label, empty for a block DO
  std::string label;
  controlt control = controlt::NONE;
  /// COUNTED: variable (a NAME), first, last, step (possibly null);
  /// WHILE: the condition
  fortran_exprst exprs;
  /// CONCURRENT only
  fortran_concurrent_headert concurrent;
  /// CONCURRENT only: locality specs (R1130) as (kind, names), the kind
  /// being "local", "local_init", "shared", "default(none)" or
  /// "reduce(op)"
  std::vector<std::pair<std::string, std::vector<std::string>>> locality;
};

/// ASSOCIATE (R1103), SELECT TYPE (R1153) and SELECT RANK (R1149)
/// statements: `name => selector` pairs, the name possibly empty.
struct fortran_associate_stmtt
{
  std::string construct_name;
  std::vector<std::pair<std::string, fortran_expr_ptrt>> associations;
};

/// TYPE IS, CLASS IS and CLASS DEFAULT (R1154).
struct fortran_type_guard_stmtt
{
  enum class kindt
  {
    TYPE_IS,
    CLASS_IS,
    CLASS_DEFAULT
  };
  kindt kind;
  /// TYPE IS: an intrinsic type or a DERIVED one (printed as its name)
  fortran_type_spect type;
  std::string construct_name;
};

/// A derived-type definition (R726) or an enumeration (R759), including
/// its END TYPE or END ENUM statement.
struct fortran_type_deft
{
  /// type-attr-specs (R728) as lower-case text: "abstract", "public",
  /// "private", "bind(c)", "extends(parent)"; for ENUM, "bind(c)"
  std::vector<std::string> attributes;
  bool has_double_colon = false;
  std::string name;
  /// type parameter names (R727)
  std::vector<std::string> parameters;
  /// the statements of the definition: type parameter and component
  /// definitions, PRIVATE, SEQUENCE, CONTAINS and type-bound procedure
  /// bindings (R746); or ENUMERATOR statements
  std::vector<fortran_stmt_ptrt> statements;
  fortran_stmt_ptrt end;
};

/// GENERIC binding (R751).
struct fortran_generic_stmtt
{
  /// "", "public" or "private"
  std::string access;
  std::string generic_spec;
  std::vector<std::string> bindings;
};

/// Statements with at most one expression and one name: CONTINUE, STOP,
/// ERROR STOP, PAUSE, RETURN, EXIT, CYCLE, ELSE, CONTAINS.
struct fortran_simple_stmtt
{
  fortran_expr_ptrt expr;
  std::string name;
  /// STOP and ERROR STOP: the QUIET= value, if any (R1162)
  fortran_expr_ptrt quiet;
};

/// Cray pointer statement (extension): `POINTER (pointer, pointee) ...`
struct fortran_cray_pointer_stmtt
{
  std::vector<std::pair<std::string, fortran_entityt>> pairs;
};

/// CALL statement (R1521).
struct fortran_call_stmtt
{
  /// the procedure designator: a NAME or COMPONENT
  fortran_expr_ptrt callee;
  bool has_argument_list = false;
  fortran_exprst arguments;
};

/// SELECT CASE (R1141) and CASE (R1142).
struct fortran_case_stmtt
{
  std::string construct_name;
  /// SELECT CASE: the selector; CASE: values and RANGEs
  fortran_exprst exprs;
  /// CASE DEFAULT
  bool is_default = false;
};

/// ALLOCATE (R927), DEALLOCATE (R939), NULLIFY (R937).
struct fortran_allocation_stmtt
{
  fortran_type_spect type;
  fortran_exprst objects;
  /// STAT=, ERRMSG=, SOURCE=, MOLD= as KEYWORDs
  fortran_exprst options;
};

/// Input/output statements (clause 12): READ, WRITE, PRINT, OPEN,
/// CLOSE, INQUIRE, BACKSPACE, ENDFILE, REWIND, FLUSH, WAIT.
struct fortran_io_stmtt
{
  /// `( spec-list )` present
  bool has_control_list = false;
  /// specifiers: positional expressions, STARs and KEYWORDs
  fortran_exprst control;
  /// READ fmt, ... / PRINT fmt, ... / BACKSPACE unit: the format or
  /// unit without parentheses
  fortran_expr_ptrt format;
  fortran_exprst items;
};

enum class fortran_stmt_kindt
{
  // program units and their structure
  PROGRAM,
  SUBROUTINE,
  FUNCTION,
  ENTRY,
  BLOCK_DATA,
  MODULE,
  END,
  CONTAINS,
  INTERFACE,
  SUBMODULE,
  /// a separate module subprogram (R1538)
  MODULE_PROCEDURE,
  // specification
  USE,
  IMPORT,
  IMPLICIT,
  PARAMETER,
  TYPE_DECLARATION,
  PROCEDURE_DECLARATION,
  /// in an interface block
  PROCEDURE,
  ALLOCATABLE,
  ASYNCHRONOUS,
  CONTIGUOUS,
  DIMENSION,
  EXTERNAL,
  INTENT,
  INTRINSIC,
  OPTIONAL,
  POINTER,
  PRIVATE,
  PROTECTED,
  PUBLIC,
  SAVE,
  TARGET,
  VALUE,
  VOLATILE,
  CODIMENSION,
  /// R833 bind-stmt
  BIND,
  CRAY_POINTER,
  COMMON,
  EQUIVALENCE,
  DATA,
  NAMELIST,
  FORMAT,
  /// a derived-type definition, with its body
  DERIVED_TYPE,
  SEQUENCE,
  /// a type-bound procedure binding (R749)
  TYPE_BOUND_PROCEDURE,
  GENERIC,
  FINAL,
  /// an enumeration, with its body
  ENUM,
  ENUMERATOR,
  // executable
  ASSIGNMENT,
  POINTER_ASSIGNMENT,
  ASSIGN,
  GOTO,
  COMPUTED_GOTO,
  ASSIGNED_GOTO,
  ARITHMETIC_IF,
  LOGICAL_IF,
  IF_THEN,
  ELSE_IF,
  ELSE,
  DO,
  CONTINUE,
  STOP,
  ERROR_STOP,
  PAUSE,
  RETURN,
  EXIT,
  CYCLE,
  CALL,
  SELECT_CASE,
  CASE,
  ALLOCATE,
  DEALLOCATE,
  NULLIFY,
  READ,
  WRITE,
  PRINT,
  OPEN,
  CLOSE,
  INQUIRE,
  BACKSPACE,
  ENDFILE,
  REWIND,
  FLUSH,
  WAIT,
  WHERE_CONSTRUCT,
  WHERE,
  ELSEWHERE,
  FORALL_CONSTRUCT,
  FORALL,
  BLOCK,
  ASSOCIATE,
  SELECT_TYPE,
  TYPE_GUARD,
  SELECT_RANK,
  RANK_CASE,
  CRITICAL,
  // image control statements (11.7); their specifiers are kept as a
  // fortran_io_stmtt control list
  SYNC_ALL,
  SYNC_IMAGES,
  SYNC_MEMORY,
  SYNC_TEAM,
  LOCK,
  UNLOCK,
  EVENT_POST,
  EVENT_WAIT,
  FORM_TEAM,
  FAIL_IMAGE
};

std::string to_string(fortran_stmt_kindt);

struct fortran_stmtt
{
  fortran_stmt_kindt kind;
  /// the statement label as written (R611), empty if none
  std::string label;
  source_locationt location;
  std::variant<
    std::monostate,
    fortran_unit_stmtt,
    fortran_end_stmtt,
    fortran_type_declt,
    fortran_attribute_stmtt,
    fortran_implicit_stmtt,
    fortran_parameter_stmtt,
    fortran_common_stmtt,
    fortran_equivalence_stmtt,
    fortran_data_stmtt,
    fortran_namelist_stmtt,
    fortran_format_stmtt,
    fortran_use_stmtt,
    fortran_interface_blockt,
    fortran_procedure_stmtt,
    fortran_assignment_stmtt,
    fortran_goto_stmtt,
    fortran_if_stmtt,
    fortran_do_stmtt,
    fortran_simple_stmtt,
    fortran_call_stmtt,
    fortran_case_stmtt,
    fortran_allocation_stmtt,
    fortran_io_stmtt,
    fortran_forall_stmtt,
    fortran_associate_stmtt,
    fortran_type_guard_stmtt,
    fortran_type_deft,
    fortran_generic_stmtt,
    fortran_cray_pointer_stmtt>
    data;

  explicit fortran_stmtt(fortran_stmt_kindt _kind) : kind(_kind)
  {
  }
  fortran_stmtt(const fortran_stmtt &) = delete;
  fortran_stmtt &operator=(const fortran_stmtt &) = delete;
  ~fortran_stmtt();

  template <typename T>
  T &get()
  {
    return std::get<T>(data);
  }
  template <typename T>
  const T &get() const
  {
    return std::get<T>(data);
  }
};

struct fortran_constructt;

/// A statement or construct of a program unit, in a nested view of the
/// unit's statements (R509, R514). The statements are owned by
/// fortran_program_unitt::statements.
struct fortran_nodet
{
  /// a statement other than one that opens or closes a construct
  const fortran_stmtt *stmt = nullptr;
  /// or a construct
  std::unique_ptr<fortran_constructt> construct;
};

using fortran_blockt = std::vector<fortran_nodet>;

/// A construct of the execution part (R1101).
struct fortran_constructt
{
  enum class kindt
  {
    IF,
    DO,
    SELECT_CASE,
    WHERE,
    FORALL,
    BLOCK,
    ASSOCIATE,
    SELECT_TYPE,
    SELECT_RANK,
    CRITICAL
  };
  kindt kind;
  /// IF: the IF THEN, ELSE IF and ELSE statements with the blocks that
  /// follow them; DO: the DO statement and the loop body; SELECT CASE:
  /// the SELECT CASE statement with an empty block, then each CASE
  /// statement with its block
  struct partt
  {
    const fortran_stmtt *stmt = nullptr;
    fortran_blockt block;
  };
  std::vector<partt> parts;
  /// END IF, END DO or END SELECT; null for a DO loop that ends with a
  /// labelled statement other than END DO (the last statement of its
  /// body, possibly shared with enclosing loops: deleted, F2023 B.2)
  const fortran_stmtt *end = nullptr;
};

/// A program unit (R502) or, after CONTAINS, an internal or module
/// subprogram.
struct fortran_program_unitt
{
  enum class kindt
  {
    MAIN_PROGRAM,
    SUBROUTINE,
    FUNCTION,
    BLOCK_DATA,
    MODULE,
    SUBMODULE,
    /// a separate module subprogram (R1538)
    MODULE_PROCEDURE
  };
  kindt kind = kindt::MAIN_PROGRAM;
  /// all statements from the unit's first statement up to and including
  /// CONTAINS, if present
  std::vector<fortran_stmt_ptrt> statements;
  /// the same statements, with constructs nested
  fortran_blockt body;
  /// subprograms after CONTAINS
  std::vector<std::unique_ptr<fortran_program_unitt>> subprograms;
  fortran_stmt_ptrt end;

  /// The unit's first statement: its END statement if that is all it has,
  /// as in a main program without a PROGRAM statement and without other
  /// statements (R1401).
  const fortran_stmtt &first_statement() const
  {
    return statements.empty() ? *end : *statements.front();
  }

  /// Whether the first statement names the unit: PROGRAM, SUBROUTINE,
  /// FUNCTION and so on. A main program need not have one (R1401), and
  /// its first statement then belongs to its specification part or its
  /// execution part.
  bool has_unit_statement() const
  {
    return kind != kindt::MAIN_PROGRAM ||
           (!statements.empty() &&
            statements.front()->kind == fortran_stmt_kindt::PROGRAM);
  }
};

/// A source file: a sequence of program units.
struct fortran_filet
{
  std::vector<std::unique_ptr<fortran_program_unitt>> units;
};

/// Print a parse tree as free-form Fortran source. Parentheses are
/// printed where the tree has a PAREN node and wherever the tree's
/// structure differs from what the operator precedence of F2023 10.1.2
/// would give the unparenthesised text, so that reparsing the output
/// reproduces the tree.
void print_fortran(std::ostream &, const fortran_filet &);
void print_fortran(std::ostream &, const fortran_exprt &);

#endif // CPROVER_FORTRAN_FORTRAN_PARSE_TREE_H
