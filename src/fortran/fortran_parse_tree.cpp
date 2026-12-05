/*******************************************************************\

Module: Fortran Parse Tree

Author: Kiro

\*******************************************************************/

/// \file
/// Fortran parse tree: names of operators and statement kinds, and a
/// printer that emits free-form source.

#include "fortran_parse_tree.h"

#include <util/invariant.h>

#include <cctype>
#include <ostream>

fortran_stmtt::~fortran_stmtt() = default;

std::string to_string(fortran_binary_opt op)
{
  switch(op)
  {
  case fortran_binary_opt::POWER:
    return "**";
  case fortran_binary_opt::MULTIPLY:
    return "*";
  case fortran_binary_opt::DIVIDE:
    return "/";
  case fortran_binary_opt::ADD:
    return "+";
  case fortran_binary_opt::SUBTRACT:
    return "-";
  case fortran_binary_opt::CONCAT:
    return "//";
  case fortran_binary_opt::EQ:
    return "==";
  case fortran_binary_opt::NE:
    return "/=";
  case fortran_binary_opt::LT:
    return "<";
  case fortran_binary_opt::LE:
    return "<=";
  case fortran_binary_opt::GT:
    return ">";
  case fortran_binary_opt::GE:
    return ">=";
  case fortran_binary_opt::AND:
    return ".and.";
  case fortran_binary_opt::OR:
    return ".or.";
  case fortran_binary_opt::EQV:
    return ".eqv.";
  case fortran_binary_opt::NEQV:
    return ".neqv.";
  case fortran_binary_opt::DEFINED:
    return ".defined.";
  }
  UNREACHABLE;
}

std::string to_string(fortran_unary_opt op)
{
  switch(op)
  {
  case fortran_unary_opt::PLUS:
    return "+";
  case fortran_unary_opt::MINUS:
    return "-";
  case fortran_unary_opt::NOT:
    return ".not.";
  case fortran_unary_opt::DEFINED:
    return ".defined.";
  }
  UNREACHABLE;
}

std::string to_string(fortran_stmt_kindt kind)
{
  using sk = fortran_stmt_kindt;
  switch(kind)
  {
    // clang-format off
  case sk::PROGRAM: return "PROGRAM";
  case sk::SUBROUTINE: return "SUBROUTINE";
  case sk::FUNCTION: return "FUNCTION";
  case sk::ENTRY: return "ENTRY";
  case sk::BLOCK_DATA: return "BLOCK DATA";
  case sk::MODULE: return "MODULE";
  case sk::END: return "END";
  case sk::CONTAINS: return "CONTAINS";
  case sk::INTERFACE: return "INTERFACE";
  case sk::USE: return "USE";
  case sk::IMPORT: return "IMPORT";
  case sk::IMPLICIT: return "IMPLICIT";
  case sk::PARAMETER: return "PARAMETER";
  case sk::TYPE_DECLARATION: return "type declaration";
  case sk::PROCEDURE_DECLARATION: return "PROCEDURE declaration";
  case sk::PROCEDURE: return "PROCEDURE";
  case sk::ALLOCATABLE: return "ALLOCATABLE";
  case sk::ASYNCHRONOUS: return "ASYNCHRONOUS";
  case sk::CONTIGUOUS: return "CONTIGUOUS";
  case sk::DIMENSION: return "DIMENSION";
  case sk::EXTERNAL: return "EXTERNAL";
  case sk::INTENT: return "INTENT";
  case sk::INTRINSIC: return "INTRINSIC";
  case sk::OPTIONAL: return "OPTIONAL";
  case sk::POINTER: return "POINTER";
  case sk::PRIVATE: return "PRIVATE";
  case sk::PROTECTED: return "PROTECTED";
  case sk::PUBLIC: return "PUBLIC";
  case sk::SAVE: return "SAVE";
  case sk::TARGET: return "TARGET";
  case sk::VALUE: return "VALUE";
  case sk::VOLATILE: return "VOLATILE";
  case sk::COMMON: return "COMMON";
  case sk::EQUIVALENCE: return "EQUIVALENCE";
  case sk::DATA: return "DATA";
  case sk::NAMELIST: return "NAMELIST";
  case sk::FORMAT: return "FORMAT";
  case sk::ASSIGNMENT: return "assignment";
  case sk::POINTER_ASSIGNMENT: return "pointer assignment";
  case sk::ASSIGN: return "ASSIGN";
  case sk::GOTO: return "GO TO";
  case sk::COMPUTED_GOTO: return "computed GO TO";
  case sk::ASSIGNED_GOTO: return "assigned GO TO";
  case sk::ARITHMETIC_IF: return "arithmetic IF";
  case sk::LOGICAL_IF: return "logical IF";
  case sk::IF_THEN: return "IF THEN";
  case sk::ELSE_IF: return "ELSE IF";
  case sk::ELSE: return "ELSE";
  case sk::DO: return "DO";
  case sk::CONTINUE: return "CONTINUE";
  case sk::STOP: return "STOP";
  case sk::ERROR_STOP: return "ERROR STOP";
  case sk::PAUSE: return "PAUSE";
  case sk::RETURN: return "RETURN";
  case sk::EXIT: return "EXIT";
  case sk::CYCLE: return "CYCLE";
  case sk::CALL: return "CALL";
  case sk::SELECT_CASE: return "SELECT CASE";
  case sk::CASE: return "CASE";
  case sk::ALLOCATE: return "ALLOCATE";
  case sk::DEALLOCATE: return "DEALLOCATE";
  case sk::NULLIFY: return "NULLIFY";
  case sk::READ: return "READ";
  case sk::WRITE: return "WRITE";
  case sk::PRINT: return "PRINT";
  case sk::OPEN: return "OPEN";
  case sk::CLOSE: return "CLOSE";
  case sk::INQUIRE: return "INQUIRE";
  case sk::BACKSPACE: return "BACKSPACE";
  case sk::ENDFILE: return "ENDFILE";
  case sk::REWIND: return "REWIND";
  case sk::FLUSH: return "FLUSH";
  case sk::WAIT: return "WAIT";
  case sk::SUBMODULE: return "SUBMODULE";
  case sk::MODULE_PROCEDURE: return "MODULE PROCEDURE";
  case sk::DERIVED_TYPE: return "TYPE";
  case sk::SEQUENCE: return "SEQUENCE";
  case sk::TYPE_BOUND_PROCEDURE: return "PROCEDURE binding";
  case sk::GENERIC: return "GENERIC";
  case sk::FINAL: return "FINAL";
  case sk::ENUM: return "ENUM";
  case sk::ENUMERATOR: return "ENUMERATOR";
  case sk::WHERE_CONSTRUCT: return "WHERE construct";
  case sk::WHERE: return "WHERE";
  case sk::ELSEWHERE: return "ELSEWHERE";
  case sk::FORALL_CONSTRUCT: return "FORALL construct";
  case sk::FORALL: return "FORALL";
  case sk::BLOCK: return "BLOCK";
  case sk::ASSOCIATE: return "ASSOCIATE";
  case sk::SELECT_TYPE: return "SELECT TYPE";
  case sk::TYPE_GUARD: return "type guard";
  case sk::SELECT_RANK: return "SELECT RANK";
  case sk::RANK_CASE: return "RANK";
  case sk::CRITICAL: return "CRITICAL";
  case sk::CODIMENSION: return "CODIMENSION";
  case sk::BIND: return "BIND";
  case sk::CRAY_POINTER: return "Cray POINTER";
  case sk::SYNC_ALL: return "SYNC ALL";
  case sk::SYNC_IMAGES: return "SYNC IMAGES";
  case sk::SYNC_MEMORY: return "SYNC MEMORY";
  case sk::SYNC_TEAM: return "SYNC TEAM";
  case sk::LOCK: return "LOCK";
  case sk::UNLOCK: return "UNLOCK";
  case sk::EVENT_POST: return "EVENT POST";
  case sk::EVENT_WAIT: return "EVENT WAIT";
  case sk::FORM_TEAM: return "FORM TEAM";
  case sk::FAIL_IMAGE: return "FAIL IMAGE";
    // clang-format on
  }
  UNREACHABLE;
}

namespace
{
/// Precedence levels of F2023 10.1.2, from lowest to highest.
enum precedencet
{
  PREC_DEFINED_BINARY = 1,
  PREC_EQUIV = 2,
  PREC_OR = 3,
  PREC_AND = 4,
  PREC_NOT = 5,
  PREC_RELATIONAL = 6,
  PREC_CONCAT = 7,
  PREC_ADD = 8,
  PREC_MULTIPLY = 9,
  PREC_POWER = 10,
  PREC_DEFINED_UNARY = 11,
  PREC_PRIMARY = 12
};

int binary_precedence(fortran_binary_opt op)
{
  switch(op)
  {
  case fortran_binary_opt::POWER:
    return PREC_POWER;
  case fortran_binary_opt::MULTIPLY:
  case fortran_binary_opt::DIVIDE:
    return PREC_MULTIPLY;
  case fortran_binary_opt::ADD:
  case fortran_binary_opt::SUBTRACT:
    return PREC_ADD;
  case fortran_binary_opt::CONCAT:
    return PREC_CONCAT;
  case fortran_binary_opt::EQ:
  case fortran_binary_opt::NE:
  case fortran_binary_opt::LT:
  case fortran_binary_opt::LE:
  case fortran_binary_opt::GT:
  case fortran_binary_opt::GE:
    return PREC_RELATIONAL;
  case fortran_binary_opt::AND:
    return PREC_AND;
  case fortran_binary_opt::OR:
    return PREC_OR;
  case fortran_binary_opt::EQV:
  case fortran_binary_opt::NEQV:
    return PREC_EQUIV;
  case fortran_binary_opt::DEFINED:
    return PREC_DEFINED_BINARY;
  }
  UNREACHABLE;
}

bool is_arithmetic(fortran_binary_opt op)
{
  return op == fortran_binary_opt::POWER ||
         op == fortran_binary_opt::MULTIPLY ||
         op == fortran_binary_opt::DIVIDE || op == fortran_binary_opt::ADD ||
         op == fortran_binary_opt::SUBTRACT;
}

/// The precedence of an expression printed without parentheses. A sign
/// right after an arithmetic operator (`a*-b`, an extension) applies to
/// a mult-operand (Flang's SignedMultOperand); elsewhere it applies to
/// an add-operand (R1006).
int precedence(const fortran_exprt &e, bool after_arithmetic)
{
  if(e.kind == fortran_exprt::kindt::BINARY)
    return binary_precedence(e.binary_op);
  if(e.kind != fortran_exprt::kindt::UNARY)
    return PREC_PRIMARY;
  switch(e.unary_op)
  {
  case fortran_unary_opt::NOT:
    return PREC_NOT;
  case fortran_unary_opt::DEFINED:
    return PREC_DEFINED_UNARY;
  case fortran_unary_opt::PLUS:
  case fortran_unary_opt::MINUS:
    if(after_arithmetic && precedence(*e.operands[0], false) >= PREC_POWER)
      return PREC_POWER;
    return PREC_ADD;
  }
  UNREACHABLE;
}

class printert
{
public:
  explicit printert(std::ostream &_out) : out(_out)
  {
  }

  void print_unit(const fortran_program_unitt &, unsigned depth);
  std::string expr(const fortran_exprt &);

protected:
  std::ostream &out;

  void line(const fortran_stmtt &, const std::string &, unsigned depth);
  void print_stmt(const fortran_stmtt &, unsigned depth);
  void print_block(const fortran_blockt &, unsigned depth);
  std::string stmt_text(const fortran_stmtt &);

  std::string expr(const fortran_exprt &, int min_precedence, bool after);
  std::string expr_or_empty(const fortran_expr_ptrt &);
  std::string list(const fortran_exprst &);
  std::string type_spec(const fortran_type_spect &);
  std::string array_spec(const fortran_array_spect &, bool coarray);
  std::string char_length(const fortran_exprt &);
  std::string derived_type_spec(const fortran_type_spect &);
  std::string concurrent_header(const fortran_concurrent_headert &);
  std::string attribute(const fortran_attributet &);
  std::string entity(const fortran_entityt &);
  std::string data_value(const fortran_data_valuet &);
  std::string unit_stmt(const fortran_stmtt &, const char *keyword);
  std::string io(const fortran_io_stmtt &, const char *keyword);
};
} // namespace

std::string printert::expr_or_empty(const fortran_expr_ptrt &e)
{
  return e ? expr(*e) : std::string{};
}

std::string printert::list(const fortran_exprst &exprs)
{
  std::string result;
  for(const auto &e : exprs)
  {
    if(!result.empty())
      result += ", ";
    result += expr(*e);
  }
  return result;
}

std::string printert::expr(const fortran_exprt &e)
{
  return expr(e, 0, false);
}

std::string
printert::expr(const fortran_exprt &e, int min_precedence, bool after)
{
  using kt = fortran_exprt::kindt;
  if(precedence(e, after) < min_precedence)
    return "(" + expr(e, 0, false) + ")";

  auto with_kind = [&](std::string s)
  {
    if(!e.kind_param.empty())
      s += "_" + e.kind_param;
    return s;
  };

  switch(e.kind)
  {
  case kt::INTEGER_LITERAL:
  case kt::REAL_LITERAL:
    return with_kind(e.text);
  case kt::UNSIGNED_LITERAL:
    return with_kind(e.text + "u");
  case kt::LOGICAL_LITERAL:
    return with_kind("." + e.text + ".");
  case kt::BOZ_LITERAL:
    return e.text;
  case kt::CHARACTER_LITERAL:
  {
    std::string s = e.kind_param.empty() ? "" : e.kind_param + "_";
    s += '\'';
    for(char c : e.text)
    {
      s += c;
      if(c == '\'')
        s += '\'';
    }
    return s + '\'';
  }
  case kt::HOLLERITH_LITERAL:
    return std::to_string(e.text.size()) + "h" + e.text;
  case kt::COMPLEX_LITERAL:
    return "(" + expr(*e.operands[0]) + ", " + expr(*e.operands[1]) + ")";
  case kt::NAME:
    return e.text;
  case kt::PART_REF:
  case kt::SUBSTRING:
  {
    std::string s = expr(*e.operands[0], PREC_PRIMARY, false) + "(";
    for(std::size_t i = 1; i < e.operands.size(); ++i)
    {
      if(i > 1)
        s += ", ";
      s += expr(*e.operands[i]);
    }
    return s + ")";
  }
  case kt::COMPONENT:
    return expr(*e.operands[0], PREC_PRIMARY, false) + "%" + e.text;
  case kt::PAREN:
    return "(" + expr(*e.operands[0]) + ")";
  case kt::ARRAY_CONSTRUCTOR:
  {
    std::string s = "[";
    if(!e.text.empty())
      s += e.text + " ::" + (e.operands.empty() ? "" : " ");
    return s + list(e.operands) + "]";
  }
  case kt::IMPLIED_DO:
  {
    std::string s = "(" + list(e.operands) + ", " + expr(*e.control[0]) +
                    " = " + expr(*e.control[1]) + ", " + expr(*e.control[2]);
    if(e.control.size() > 3 && e.control[3])
      s += ", " + expr(*e.control[3]);
    return s + ")";
  }
  case kt::RANGE:
  {
    std::string s =
      expr_or_empty(e.operands[0]) + ":" + expr_or_empty(e.operands[1]);
    if(e.operands[2])
      s += ":" + expr(*e.operands[2]);
    return s;
  }
  case kt::KEYWORD:
    return e.text + "=" + expr(*e.operands[0]);
  case kt::ALT_RETURN:
    return "*" + e.text;
  case kt::STAR:
    return e.text.empty() ? "*" : e.text;
  case kt::IMAGE_SELECTOR:
  {
    std::string s = expr(*e.operands[0], PREC_PRIMARY, false) + "[";
    for(std::size_t i = 1; i < e.operands.size(); ++i)
      s += (i > 1 ? ", " : "") + expr(*e.operands[i]);
    return s + "]";
  }
  case kt::UNARY:
  {
    const auto &operand = *e.operands[0];
    switch(e.unary_op)
    {
    case fortran_unary_opt::NOT:
      return ".not. " + expr(operand, PREC_NOT, false);
    case fortran_unary_opt::DEFINED:
      return "." + e.text + ". " + expr(operand, PREC_PRIMARY, false);
    case fortran_unary_opt::PLUS:
    case fortran_unary_opt::MINUS:
    {
      const std::string sign =
        e.unary_op == fortran_unary_opt::PLUS ? "+" : "-";
      std::string s;
      if(precedence(e, after) == PREC_POWER)
        s = expr(operand, PREC_POWER, false); // a signed mult-operand
      else
        s = expr(operand, PREC_MULTIPLY, true); // a level-2 sign
      if(!s.empty() && (s[0] == '+' || s[0] == '-'))
        return sign + " " + s;
      return sign + s;
    }
    }
    UNREACHABLE;
  }
  case kt::BINARY:
  {
    const int p = binary_precedence(e.binary_op);
    int left_min = p;
    int right_min = p + 1;
    if(e.binary_op == fortran_binary_opt::POWER)
    {
      // R1004: level-1-expr ** mult-operand
      left_min = PREC_DEFINED_UNARY;
      right_min = PREC_POWER;
    }
    else if(p == PREC_RELATIONAL)
    {
      // R1012: relations do not associate
      left_min = PREC_CONCAT;
      right_min = PREC_CONCAT;
    }
    else if(e.binary_op == fortran_binary_opt::AND)
      right_min = PREC_NOT; // R1014: an and-operand may start with .NOT.
    const std::string op = e.binary_op == fortran_binary_opt::DEFINED
                             ? "." + e.text + "."
                             : to_string(e.binary_op);
    const bool arithmetic = is_arithmetic(e.binary_op);
    std::string lhs = expr(*e.operands[0], left_min, after);
    std::string rhs = expr(*e.operands[1], right_min, arithmetic);
    if(e.binary_op == fortran_binary_opt::POWER)
      return lhs + "**" + rhs;
    return lhs + " " + op + " " + rhs;
  }
  }
  UNREACHABLE;
}

std::string printert::type_spec(const fortran_type_spect &t)
{
  using kt = fortran_type_spect::kindt;
  std::string s;
  switch(t.kind)
  {
  case kt::NONE:
    return "";
  case kt::INTEGER:
    s = "integer";
    break;
  case kt::REAL:
    s = "real";
    break;
  case kt::DOUBLE_PRECISION:
    return "double precision";
  case kt::COMPLEX:
    s = "complex";
    break;
  case kt::DOUBLE_COMPLEX:
    return "double complex";
  case kt::LOGICAL:
    s = "logical";
    break;
  case kt::BYTE:
    return "byte";
  case kt::UNSIGNED:
    s = "unsigned";
    break;
  case kt::DERIVED:
    return "type(" + derived_type_spec(t) + ")";
  case kt::CLASS:
    return "class(" + derived_type_spec(t) + ")";
  case kt::CHARACTER:
    s = "character";
    if(t.star_length)
      return s + char_length(*t.char_length);
    if(t.char_length && t.kind_selector)
      return s + "(len=" + expr(*t.char_length) +
             ", kind=" + expr(*t.kind_selector) + ")";
    if(t.char_length)
      return s + "(len=" + expr(*t.char_length) + ")";
    if(t.kind_selector)
      return s + "(kind=" + expr(*t.kind_selector) + ")";
    return s;
  }
  if(!t.star_size.empty())
    return s + "*" + t.star_size;
  if(t.kind_selector)
    return s + "(kind=" + expr(*t.kind_selector) + ")";
  return s;
}

/// R754 derived-type-spec: the name and its type parameters
std::string printert::derived_type_spec(const fortran_type_spect &t)
{
  if(!t.has_type_parameters)
    return t.derived_name;
  return t.derived_name + "(" + list(t.type_parameters) + ")";
}

/// `*len` (R723)
std::string printert::char_length(const fortran_exprt &length)
{
  if(length.kind == fortran_exprt::kindt::INTEGER_LITERAL)
    return "*" + length.text;
  if(length.kind == fortran_exprt::kindt::PAREN)
    return "*" + expr(length);
  return "*(" + expr(length) + ")";
}

/// R1125 concurrent-header
std::string printert::concurrent_header(const fortran_concurrent_headert &h)
{
  std::string s = "(";
  if(!h.type.empty())
    s += type_spec(h.type) + " :: ";
  for(std::size_t i = 0; i < h.controls.size(); ++i)
  {
    const auto &c = h.controls[i];
    s += (i > 0 ? ", " : "") + c.name + " = " + expr(*c.lower) + ":" +
         expr(*c.upper);
    if(c.step)
      s += ":" + expr(*c.step);
  }
  if(h.mask)
    s += ", " + expr(*h.mask);
  return s + ")";
}

std::string printert::array_spec(const fortran_array_spect &spec, bool coarray)
{
  std::string s = coarray ? "[" : "(";
  for(std::size_t i = 0; i < spec.size(); ++i)
  {
    if(i > 0)
      s += ", ";
    const auto &d = spec[i];
    const std::string lower = d.lower ? expr(*d.lower) + ":" : "";
    switch(d.kind)
    {
    case fortran_dimensiont::kindt::EXPLICIT:
      s += lower + expr(*d.upper);
      break;
    case fortran_dimensiont::kindt::ASSUMED_SIZE:
      s += lower + "*";
      break;
    case fortran_dimensiont::kindt::COLON:
      s += d.lower ? lower : ":";
      break;
    case fortran_dimensiont::kindt::ASSUMED_RANK:
      s += "..";
      break;
    }
  }
  return s + (coarray ? "]" : ")");
}

std::string printert::attribute(const fortran_attributet &a)
{
  using kt = fortran_attributet::kindt;
  switch(a.kind)
  {
    // clang-format off
  case kt::ALLOCATABLE: return "allocatable";
  case kt::ASYNCHRONOUS: return "asynchronous";
  case kt::CONTIGUOUS: return "contiguous";
  case kt::EXTERNAL: return "external";
  case kt::INTRINSIC: return "intrinsic";
  case kt::OPTIONAL: return "optional";
  case kt::PARAMETER: return "parameter";
  case kt::POINTER: return "pointer";
  case kt::PRIVATE: return "private";
  case kt::PROTECTED: return "protected";
  case kt::PUBLIC: return "public";
  case kt::SAVE: return "save";
  case kt::TARGET: return "target";
  case kt::VALUE: return "value";
  case kt::VOLATILE: return "volatile";
  case kt::CODIMENSION: return "codimension" + array_spec(a.array_spec, true);
  case kt::KIND: return "kind";
  case kt::LEN: return "len";
  case kt::NOPASS: return "nopass";
  case kt::NON_OVERRIDABLE: return "non_overridable";
  case kt::DEFERRED: return "deferred";
  // clang-format on
  case kt::PASS:
    return a.intent.empty() ? "pass" : "pass(" + a.intent + ")";
  case kt::DIMENSION:
    return "dimension" + array_spec(a.array_spec, false);
  case kt::INTENT:
    return "intent(" + a.intent + ")";
  case kt::BIND:
    return a.bind_name ? "bind(c, name=" + expr(*a.bind_name) + ")" : "bind(c)";
  }
  UNREACHABLE;
}

std::string printert::data_value(const fortran_data_valuet &v)
{
  std::string s = v.repeat ? expr(*v.repeat) + "*" : "";
  return s + expr(*v.value);
}

std::string printert::entity(const fortran_entityt &e)
{
  if(e.is_common_block)
    return "/" + e.name + "/";
  std::string s = e.name;
  if(!e.array_spec.empty())
    s += array_spec(e.array_spec, false);
  if(!e.coarray_spec.empty())
    s += array_spec(e.coarray_spec, true);
  if(e.char_length)
    s += char_length(*e.char_length);
  if(e.initializer)
    s += (e.is_pointer_init ? " => " : " = ") + expr(*e.initializer);
  if(!e.data_values.empty())
  {
    s += " /";
    for(std::size_t i = 0; i < e.data_values.size(); ++i)
      s += (i > 0 ? ", " : "") + data_value(e.data_values[i]);
    s += "/";
  }
  return s;
}

std::string printert::unit_stmt(const fortran_stmtt &stmt, const char *keyword)
{
  const auto &u = stmt.get<fortran_unit_stmtt>();
  std::string s;
  const auto &prefix = u.prefix;
  for(std::size_t i = 0; i <= prefix.specifiers.size(); ++i)
  {
    if(i == prefix.type_index && !prefix.type.empty())
      s += type_spec(prefix.type) + " ";
    if(i < prefix.specifiers.size())
      s += prefix.specifiers[i] + " ";
  }
  s += keyword;
  s += " " + u.name;
  if(u.has_dummy_list)
  {
    s += "(";
    for(std::size_t i = 0; i < u.dummies.size(); ++i)
      s += (i > 0 ? ", " : "") + u.dummies[i];
    s += ")";
  }
  if(!u.result.empty())
    s += " result(" + u.result + ")";
  if(u.has_bind)
    s += u.bind_name ? " bind(c, name=" + expr(*u.bind_name) + ")" : " bind(c)";
  return s;
}

std::string printert::io(const fortran_io_stmtt &io, const char *keyword)
{
  std::string s = keyword;
  if(io.has_control_list)
    s += " (" + list(io.control) + ")";
  if(io.format)
  {
    s += " " + expr(*io.format);
    if(!io.items.empty())
      s += ",";
  }
  if(!io.items.empty())
    s += " " + list(io.items);
  return s;
}

void printert::line(
  const fortran_stmtt &stmt,
  const std::string &body,
  unsigned depth)
{
  if(!stmt.label.empty())
    out << stmt.label << ' ';
  out << std::string(2 * depth, ' ') << body << '\n';
}

std::string printert::stmt_text(const fortran_stmtt &stmt)
{
  using sk = fortran_stmt_kindt;
  auto names = [](const std::vector<fortran_entityt> &entities)
  {
    std::string s;
    for(const auto &e : entities)
      s += (s.empty() ? "" : ", ") + e.name;
    return s;
  };
  auto construct = [](const std::string &name)
  { return name.empty() ? std::string{} : name + ": "; };
  auto suffix_name = [](const std::string &name)
  { return name.empty() ? std::string{} : " " + name; };

  switch(stmt.kind)
  {
  case sk::PROGRAM:
    return "program " + stmt.get<fortran_unit_stmtt>().name;
  case sk::SUBROUTINE:
    return unit_stmt(stmt, "subroutine");
  case sk::FUNCTION:
    return unit_stmt(stmt, "function");
  case sk::ENTRY:
    return unit_stmt(stmt, "entry");
  case sk::BLOCK_DATA:
    return "block data" + suffix_name(stmt.get<fortran_unit_stmtt>().name);
  case sk::MODULE:
    return "module " + stmt.get<fortran_unit_stmtt>().name;
  case sk::END:
  {
    using et = fortran_end_stmtt::kindt;
    const auto &end = stmt.get<fortran_end_stmtt>();
    std::string s;
    switch(end.kind)
    {
      // clang-format off
    case et::UNIT: return "end";
    case et::PROGRAM: s = "end program"; break;
    case et::SUBROUTINE: s = "end subroutine"; break;
    case et::FUNCTION: s = "end function"; break;
    case et::BLOCK_DATA: s = "end block data"; break;
    case et::MODULE: s = "end module"; break;
    case et::INTERFACE: s = "end interface"; break;
    case et::IF: s = "end if"; break;
    case et::DO: s = "end do"; break;
    case et::SELECT: s = "end select"; break;
    case et::TYPE: s = "end type"; break;
    case et::WHERE: s = "end where"; break;
    case et::FORALL: s = "end forall"; break;
    case et::BLOCK: s = "end block"; break;
    case et::ASSOCIATE: s = "end associate"; break;
    case et::CRITICAL: s = "end critical"; break;
    case et::ENUM: s = "end enum"; break;
    case et::SUBMODULE: s = "end submodule"; break;
    case et::PROCEDURE: s = "end procedure"; break;
      // clang-format on
    }
    return s + suffix_name(end.name);
  }
  case sk::CONTAINS:
    return "contains";
  case sk::INTERFACE:
  {
    const auto &block = stmt.get<fortran_interface_blockt>();
    return std::string{block.is_abstract ? "abstract " : ""} + "interface" +
           suffix_name(block.generic_spec);
  }
  case sk::USE:
  {
    const auto &use = stmt.get<fortran_use_stmtt>();
    std::string s = "use";
    if(!use.nature.empty())
      s += ", " + use.nature + " ::";
    s += " " + use.module;
    if(use.only)
      s += ", only:";
    else if(!use.items.empty())
      s += ",";
    for(std::size_t i = 0; i < use.items.size(); ++i)
    {
      s += (i > 0 ? ", " : " ") + use.items[i].first;
      if(!use.items[i].second.empty())
        s += " => " + use.items[i].second;
    }
    return s;
  }
  case sk::IMPORT:
  {
    const auto &a = stmt.get<fortran_attribute_stmtt>();
    return a.entities.empty() ? "import" : "import :: " + names(a.entities);
  }
  case sk::IMPLICIT:
  {
    const auto &implicit = stmt.get<fortran_implicit_stmtt>();
    if(implicit.is_none)
    {
      std::string s = "implicit none";
      if(!implicit.none_specs.empty())
      {
        s += " (";
        for(std::size_t i = 0; i < implicit.none_specs.size(); ++i)
          s += (i > 0 ? ", " : "") + implicit.none_specs[i];
        s += ")";
      }
      return s;
    }
    std::string s = "implicit ";
    for(std::size_t i = 0; i < implicit.specs.size(); ++i)
    {
      const auto &spec = implicit.specs[i];
      s += (i > 0 ? ", " : "") + type_spec(spec.type) + " (";
      for(std::size_t j = 0; j < spec.letters.size(); ++j)
      {
        s += (j > 0 ? ", " : "") + std::string(1, spec.letters[j].first);
        if(spec.letters[j].second != spec.letters[j].first)
          s += "-" + std::string(1, spec.letters[j].second);
      }
      s += ")";
    }
    return s;
  }
  case sk::PARAMETER:
  {
    const auto &parameter = stmt.get<fortran_parameter_stmtt>();
    std::string s = "parameter (";
    for(std::size_t i = 0; i < parameter.definitions.size(); ++i)
      s += (i > 0 ? ", " : "") + parameter.definitions[i].first + " = " +
           expr(*parameter.definitions[i].second);
    return s + ")";
  }
  case sk::TYPE_DECLARATION:
  {
    const auto &decl = stmt.get<fortran_type_declt>();
    std::string s = type_spec(decl.type);
    for(const auto &a : decl.attributes)
      s += ", " + attribute(a);
    bool dec_data = false;
    for(const auto &e : decl.entities)
      dec_data = dec_data || !e.data_values.empty();
    s += dec_data ? " " : " :: ";
    for(std::size_t i = 0; i < decl.entities.size(); ++i)
      s += (i > 0 ? ", " : "") + entity(decl.entities[i]);
    return s;
  }
  case sk::PROCEDURE_DECLARATION:
  {
    const auto &p = stmt.get<fortran_procedure_stmtt>();
    std::string s = "procedure(" + p.interface + ")";
    for(const auto &a : p.attributes)
      s += ", " + attribute(a);
    s += " :: ";
    for(std::size_t i = 0; i < p.entities.size(); ++i)
      s += (i > 0 ? ", " : "") + entity(p.entities[i]);
    return s;
  }
  case sk::PROCEDURE:
  {
    const auto &p = stmt.get<fortran_procedure_stmtt>();
    return std::string{p.is_module ? "module " : ""} +
           "procedure :: " + names(p.entities);
  }
  case sk::ALLOCATABLE:
  case sk::ASYNCHRONOUS:
  case sk::CONTIGUOUS:
  case sk::DIMENSION:
  case sk::EXTERNAL:
  case sk::INTENT:
  case sk::INTRINSIC:
  case sk::OPTIONAL:
  case sk::POINTER:
  case sk::PROTECTED:
  case sk::SAVE:
  case sk::TARGET:
  case sk::VALUE:
  case sk::VOLATILE:
  case sk::FINAL:
  case sk::CODIMENSION:
  {
    const auto &a = stmt.get<fortran_attribute_stmtt>();
    std::string s;
    for(char c : to_string(stmt.kind))
      s += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if(stmt.kind == sk::INTENT)
      s += "(" + a.intent + ")";
    if(a.entities.empty())
      return s;
    s += " :: ";
    for(std::size_t i = 0; i < a.entities.size(); ++i)
      s += (i > 0 ? ", " : "") + entity(a.entities[i]);
    return s;
  }
  case sk::PUBLIC:
  case sk::PRIVATE:
  {
    const auto &a = stmt.get<fortran_attribute_stmtt>();
    std::string s = stmt.kind == sk::PUBLIC ? "public" : "private";
    return a.entities.empty() ? s : s + " :: " + names(a.entities);
  }
  case sk::COMMON:
  {
    const auto &common = stmt.get<fortran_common_stmtt>();
    std::string s = "common";
    for(std::size_t i = 0; i < common.blocks.size(); ++i)
    {
      const auto &block = common.blocks[i];
      s += (i > 0 ? ", /" : " /") + block.name + "/ ";
      for(std::size_t j = 0; j < block.objects.size(); ++j)
        s += (j > 0 ? ", " : "") + entity(block.objects[j]);
    }
    return s;
  }
  case sk::EQUIVALENCE:
  {
    const auto &equivalence = stmt.get<fortran_equivalence_stmtt>();
    std::string s = "equivalence ";
    for(std::size_t i = 0; i < equivalence.sets.size(); ++i)
      s += (i > 0 ? ", (" : "(") + list(equivalence.sets[i]) + ")";
    return s;
  }
  case sk::DATA:
  {
    const auto &data = stmt.get<fortran_data_stmtt>();
    std::string s = "data ";
    for(std::size_t i = 0; i < data.sets.size(); ++i)
    {
      const auto &set = data.sets[i];
      s += (i > 0 ? ", " : "") + list(set.objects) + " /";
      for(std::size_t j = 0; j < set.values.size(); ++j)
        s += (j > 0 ? ", " : "") + data_value(set.values[j]);
      s += "/";
    }
    return s;
  }
  case sk::NAMELIST:
  {
    const auto &namelist = stmt.get<fortran_namelist_stmtt>();
    std::string s = "namelist";
    for(const auto &group : namelist.groups)
    {
      s += " /" + group.first + "/ ";
      for(std::size_t i = 0; i < group.second.size(); ++i)
        s += (i > 0 ? ", " : "") + group.second[i];
    }
    return s;
  }
  case sk::FORMAT:
    return "format" + stmt.get<fortran_format_stmtt>().specification;
  case sk::ASSIGNMENT:
  {
    const auto &a = stmt.get<fortran_assignment_stmtt>();
    return expr(*a.lhs) + " = " + expr(*a.rhs);
  }
  case sk::POINTER_ASSIGNMENT:
  {
    const auto &a = stmt.get<fortran_assignment_stmtt>();
    return expr(*a.lhs) + " => " + expr(*a.rhs);
  }
  case sk::ASSIGN:
  {
    const auto &a = stmt.get<fortran_goto_stmtt>();
    return "assign " + a.labels[0] + " to " + expr(*a.expr);
  }
  case sk::GOTO:
    return "go to " + stmt.get<fortran_goto_stmtt>().labels[0];
  case sk::COMPUTED_GOTO:
  case sk::ASSIGNED_GOTO:
  {
    const auto &g = stmt.get<fortran_goto_stmtt>();
    std::string labels;
    for(const auto &l : g.labels)
      labels += (labels.empty() ? "" : ", ") + l;
    if(stmt.kind == sk::COMPUTED_GOTO)
      return "go to (" + labels + "), " + expr(*g.expr);
    return "go to " + expr(*g.expr) +
           (g.labels.empty() ? "" : ", (" + labels + ")");
  }
  case sk::ARITHMETIC_IF:
  {
    const auto &a = stmt.get<fortran_goto_stmtt>();
    return "if (" + expr(*a.expr) + ") " + a.labels[0] + ", " + a.labels[1] +
           ", " + a.labels[2];
  }
  case sk::LOGICAL_IF:
  {
    const auto &i = stmt.get<fortran_if_stmtt>();
    return "if (" + expr(*i.condition) + ") " + stmt_text(*i.action);
  }
  case sk::IF_THEN:
  {
    const auto &i = stmt.get<fortran_if_stmtt>();
    return construct(i.construct_name) + "if (" + expr(*i.condition) + ") then";
  }
  case sk::ELSE_IF:
  {
    const auto &i = stmt.get<fortran_if_stmtt>();
    return "else if (" + expr(*i.condition) + ") then" +
           suffix_name(i.construct_name);
  }
  case sk::ELSE:
    return "else" + suffix_name(stmt.get<fortran_simple_stmtt>().name);
  case sk::DO:
  {
    const auto &d = stmt.get<fortran_do_stmtt>();
    std::string s = construct(d.construct_name) + "do";
    if(!d.label.empty())
      s += " " + d.label;
    switch(d.control)
    {
    case fortran_do_stmtt::controlt::NONE:
      break;
    case fortran_do_stmtt::controlt::WHILE:
      s += " while (" + expr(*d.exprs[0]) + ")";
      break;
    case fortran_do_stmtt::controlt::CONCURRENT:
      s += " concurrent " + concurrent_header(d.concurrent);
      for(const auto &l : d.locality)
      {
        std::string names;
        for(std::size_t i = 0; i < l.second.size(); ++i)
          names += (i > 0 ? ", " : "") + l.second[i];
        if(l.first == "default(none)")
          s += " default(none)";
        else if(l.first.compare(0, 7, "reduce(") == 0)
          s += " reduce(" + l.first.substr(7, l.first.size() - 8) + ": " +
               names + ")";
        else
          s += " " + l.first + "(" + names + ")";
      }
      break;
    case fortran_do_stmtt::controlt::COUNTED:
      s += " " + expr(*d.exprs[0]) + " = " + expr(*d.exprs[1]) + ", " +
           expr(*d.exprs[2]);
      if(d.exprs[3])
        s += ", " + expr(*d.exprs[3]);
      break;
    }
    return s;
  }
  case sk::CONTINUE:
  case sk::STOP:
  case sk::ERROR_STOP:
  case sk::PAUSE:
  case sk::RETURN:
  case sk::EXIT:
  case sk::CYCLE:
  {
    const auto &simple = stmt.get<fortran_simple_stmtt>();
    std::string s;
    for(char c : to_string(stmt.kind))
      s += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if(simple.expr)
      s += " " + expr(*simple.expr);
    if(simple.quiet)
      s += ", quiet=" + expr(*simple.quiet);
    return s + suffix_name(simple.name);
  }
  case sk::CALL:
  {
    const auto &call = stmt.get<fortran_call_stmtt>();
    std::string s = "call " + expr(*call.callee);
    if(call.has_argument_list)
      s += "(" + list(call.arguments) + ")";
    return s;
  }
  case sk::SELECT_CASE:
  {
    const auto &c = stmt.get<fortran_case_stmtt>();
    return construct(c.construct_name) + "select case (" + expr(*c.exprs[0]) +
           ")";
  }
  case sk::CASE:
  {
    const auto &c = stmt.get<fortran_case_stmtt>();
    if(c.is_default)
      return "case default" + suffix_name(c.construct_name);
    return "case (" + list(c.exprs) + ")" + suffix_name(c.construct_name);
  }
  case sk::ALLOCATE:
  case sk::DEALLOCATE:
  case sk::NULLIFY:
  {
    const auto &a = stmt.get<fortran_allocation_stmtt>();
    std::string s = stmt.kind == sk::ALLOCATE     ? "allocate("
                    : stmt.kind == sk::DEALLOCATE ? "deallocate("
                                                  : "nullify(";
    if(a.type.kind == fortran_type_spect::kindt::DERIVED)
      s += derived_type_spec(a.type) + " :: "; // R702, not TYPE(name)
    else if(!a.type.empty())
      s += type_spec(a.type) + " :: ";
    s += list(a.objects);
    if(!a.options.empty())
      s += ", " + list(a.options);
    return s + ")";
  }
  case sk::BIND:
  {
    const auto &a = stmt.get<fortran_attribute_stmtt>();
    std::string s = a.bind_name ? "bind(c, name=" + expr(*a.bind_name) + ") :: "
                                : "bind(c) :: ";
    for(std::size_t i = 0; i < a.entities.size(); ++i)
      s += (i > 0 ? ", " : "") + entity(a.entities[i]);
    return s;
  }
  case sk::CRAY_POINTER:
  {
    const auto &c = stmt.get<fortran_cray_pointer_stmtt>();
    std::string s = "pointer ";
    for(std::size_t i = 0; i < c.pairs.size(); ++i)
      s += (i > 0 ? ", (" : "(") + c.pairs[i].first + ", " +
           entity(c.pairs[i].second) + ")";
    return s;
  }
  case sk::SYNC_ALL:
  case sk::SYNC_IMAGES:
  case sk::SYNC_MEMORY:
  case sk::SYNC_TEAM:
  case sk::LOCK:
  case sk::UNLOCK:
  case sk::EVENT_POST:
  case sk::EVENT_WAIT:
  case sk::FORM_TEAM:
  case sk::FAIL_IMAGE:
  {
    std::string keyword;
    for(char c : to_string(stmt.kind))
      keyword += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return io(stmt.get<fortran_io_stmtt>(), keyword.c_str());
  }
  case sk::SUBMODULE:
  {
    const auto &u = stmt.get<fortran_unit_stmtt>();
    return "submodule (" + u.parent + ") " + u.name;
  }
  case sk::MODULE_PROCEDURE:
    return "module procedure " + stmt.get<fortran_unit_stmtt>().name;
  case sk::DERIVED_TYPE:
  {
    const auto &def = stmt.get<fortran_type_deft>();
    std::string s = "type";
    for(const auto &a : def.attributes)
      s += ", " + a;
    s += " :: " + def.name;
    if(!def.parameters.empty())
    {
      s += "(";
      for(std::size_t i = 0; i < def.parameters.size(); ++i)
        s += (i > 0 ? ", " : "") + def.parameters[i];
      s += ")";
    }
    return s;
  }
  case sk::ENUM:
    return "enum, bind(c)";
  case sk::ENUMERATOR:
  {
    const auto &a = stmt.get<fortran_attribute_stmtt>();
    std::string s = "enumerator :: ";
    for(std::size_t i = 0; i < a.entities.size(); ++i)
      s += (i > 0 ? ", " : "") + entity(a.entities[i]);
    return s;
  }
  case sk::SEQUENCE:
    return "sequence";
  case sk::TYPE_BOUND_PROCEDURE:
  {
    const auto &p = stmt.get<fortran_procedure_stmtt>();
    std::string s = "procedure";
    if(!p.interface.empty())
      s += "(" + p.interface + ")";
    for(const auto &a : p.attributes)
      s += ", " + attribute(a);
    s += " :: ";
    for(std::size_t i = 0; i < p.entities.size(); ++i)
      s += (i > 0 ? ", " : "") + entity(p.entities[i]);
    return s;
  }
  case sk::GENERIC:
  {
    const auto &g = stmt.get<fortran_generic_stmtt>();
    std::string s = "generic";
    if(!g.access.empty())
      s += ", " + g.access;
    s += " :: " + g.generic_spec + " => ";
    for(std::size_t i = 0; i < g.bindings.size(); ++i)
      s += (i > 0 ? ", " : "") + g.bindings[i];
    return s;
  }
  case sk::WHERE_CONSTRUCT:
  case sk::WHERE:
  {
    const auto &w = stmt.get<fortran_if_stmtt>();
    std::string s =
      construct(w.construct_name) + "where (" + expr(*w.condition) + ")";
    if(w.action)
      s += " " + stmt_text(*w.action);
    return s;
  }
  case sk::ELSEWHERE:
  {
    const auto &w = stmt.get<fortran_if_stmtt>();
    std::string s = "elsewhere";
    if(w.condition)
      s += " (" + expr(*w.condition) + ")";
    return s + suffix_name(w.construct_name);
  }
  case sk::FORALL_CONSTRUCT:
  case sk::FORALL:
  {
    const auto &f = stmt.get<fortran_forall_stmtt>();
    std::string s =
      construct(f.construct_name) + "forall " + concurrent_header(f.header);
    if(f.action)
      s += " " + stmt_text(*f.action);
    return s;
  }
  case sk::BLOCK:
    return construct(stmt.get<fortran_simple_stmtt>().name) + "block";
  case sk::CRITICAL:
    return construct(stmt.get<fortran_simple_stmtt>().name) + "critical";
  case sk::ASSOCIATE:
  case sk::SELECT_TYPE:
  case sk::SELECT_RANK:
  {
    const auto &a = stmt.get<fortran_associate_stmtt>();
    std::string s = construct(a.construct_name) +
                    (stmt.kind == sk::ASSOCIATE     ? "associate ("
                     : stmt.kind == sk::SELECT_TYPE ? "select type ("
                                                    : "select rank (");
    for(std::size_t i = 0; i < a.associations.size(); ++i)
    {
      const auto &assoc = a.associations[i];
      s += i > 0 ? ", " : "";
      if(!assoc.first.empty())
        s += assoc.first + " => ";
      s += expr(*assoc.second);
    }
    return s + ")";
  }
  case sk::TYPE_GUARD:
  {
    using gk = fortran_type_guard_stmtt::kindt;
    const auto &g = stmt.get<fortran_type_guard_stmtt>();
    std::string s;
    if(g.kind == gk::CLASS_DEFAULT)
      s = "class default";
    else if(g.type.kind == fortran_type_spect::kindt::DERIVED)
      s = std::string{g.kind == gk::TYPE_IS ? "type is (" : "class is ("} +
          derived_type_spec(g.type) + ")";
    else
      s = "type is (" + type_spec(g.type) + ")";
    return s + suffix_name(g.construct_name);
  }
  case sk::RANK_CASE:
  {
    const auto &r = stmt.get<fortran_case_stmtt>();
    if(r.is_default)
      return "rank default" + suffix_name(r.construct_name);
    return "rank (" + expr(*r.exprs[0]) + ")" + suffix_name(r.construct_name);
  }
  case sk::READ:
    return io(stmt.get<fortran_io_stmtt>(), "read");
  case sk::WRITE:
    return io(stmt.get<fortran_io_stmtt>(), "write");
  case sk::PRINT:
    return io(stmt.get<fortran_io_stmtt>(), "print");
  case sk::OPEN:
    return io(stmt.get<fortran_io_stmtt>(), "open");
  case sk::CLOSE:
    return io(stmt.get<fortran_io_stmtt>(), "close");
  case sk::INQUIRE:
    return io(stmt.get<fortran_io_stmtt>(), "inquire");
  case sk::BACKSPACE:
    return io(stmt.get<fortran_io_stmtt>(), "backspace");
  case sk::ENDFILE:
    return io(stmt.get<fortran_io_stmtt>(), "endfile");
  case sk::REWIND:
    return io(stmt.get<fortran_io_stmtt>(), "rewind");
  case sk::FLUSH:
    return io(stmt.get<fortran_io_stmtt>(), "flush");
  case sk::WAIT:
    return io(stmt.get<fortran_io_stmtt>(), "wait");
  }
  UNREACHABLE;
}

void printert::print_stmt(const fortran_stmtt &stmt, unsigned depth)
{
  line(stmt, stmt_text(stmt), depth);
  if(
    stmt.kind == fortran_stmt_kindt::DERIVED_TYPE ||
    stmt.kind == fortran_stmt_kindt::ENUM)
  {
    const auto &def = stmt.get<fortran_type_deft>();
    for(const auto &s : def.statements)
      print_stmt(*s, depth + 1);
    if(def.end)
      print_stmt(*def.end, depth);
  }
  if(stmt.kind == fortran_stmt_kindt::INTERFACE)
  {
    const auto &block = stmt.get<fortran_interface_blockt>();
    for(const auto &item : block.items)
    {
      if(item.body)
        print_unit(*item.body, depth + 1);
      else
        print_stmt(*item.procedure, depth + 1);
    }
    if(block.end)
      print_stmt(*block.end, depth);
  }
}

void printert::print_block(const fortran_blockt &block, unsigned depth)
{
  for(const auto &node : block)
  {
    if(node.stmt != nullptr)
    {
      print_stmt(*node.stmt, depth);
      continue;
    }
    for(const auto &part : node.construct->parts)
    {
      print_stmt(*part.stmt, depth);
      print_block(part.block, depth + 1);
    }
    if(node.construct->end != nullptr)
      print_stmt(*node.construct->end, depth);
  }
}

void printert::print_unit(const fortran_program_unitt &unit, unsigned depth)
{
  print_block(unit.body, depth);
  for(const auto &subprogram : unit.subprograms)
    print_unit(*subprogram, depth + 1);
  if(unit.end)
    print_stmt(*unit.end, depth);
}

void print_fortran(std::ostream &out, const fortran_filet &file)
{
  printert printer{out};
  for(const auto &unit : file.units)
    printer.print_unit(*unit, 0);
}

void print_fortran(std::ostream &out, const fortran_exprt &e)
{
  printert printer{out};
  out << printer.expr(e);
}
