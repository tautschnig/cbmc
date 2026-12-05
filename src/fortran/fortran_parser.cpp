/*******************************************************************\

Module: Fortran Parser

Author: Kiro

\*******************************************************************/

/// \file
/// Fortran parser: characters, statement classification and program
/// units (F2023 clause 11.1 for constructs, R502-R509, R1401, R1501).

#include "fortran_parser.h"
#include "fortran_parser_class.h"

#include <util/invariant.h>

#include <cctype>
#include <cstring>

static bool is_name_char(char c)
{
  return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$';
}

static bool is_letter(char c)
{
  return std::isalpha(static_cast<unsigned char>(c)) != 0;
}

static bool is_digit(char c)
{
  return c >= '0' && c <= '9';
}

// ---- characters and tokens ----

void fortran_parsert::skip_blanks()
{
  while(pos < text->size() && (*text)[pos] == ' ')
    ++pos;
}

bool fortran_parsert::at_end()
{
  skip_blanks();
  return pos >= text->size();
}

char fortran_parsert::peek()
{
  skip_blanks();
  return pos < text->size() ? (*text)[pos] : '\0';
}

char fortran_parsert::peek_at(std::size_t offset)
{
  skip_blanks();
  return pos + offset < text->size() ? (*text)[pos + offset] : '\0';
}

bool fortran_parsert::accept(char c)
{
  if(peek() != c)
    return false;
  ++pos;
  return true;
}

bool fortran_parsert::accept(const char *s)
{
  skip_blanks();
  const std::size_t n = std::strlen(s);
  if(text->compare(pos, n, s) != 0)
    return false;
  pos += n;
  return true;
}

void fortran_parsert::expect(char c)
{
  if(!accept(c))
    fail(std::string{"expected '"} + c + "'");
}

void fortran_parsert::expect(const char *s)
{
  if(!accept(s))
    fail(std::string{"expected '"} + s + "'");
}

bool fortran_parsert::accept_keyword(const char *keyword)
{
  skip_blanks();
  const std::size_t saved = pos;
  for(const char *k = keyword; *k != '\0'; ++k)
  {
    if(*k == ' ')
    {
      if(!fixed && pos < text->size() && (*text)[pos] == ' ')
        ++pos;
      continue;
    }
    if(pos < text->size() && (*text)[pos] == *k)
      ++pos;
    else
    {
      pos = saved;
      return false;
    }
  }
  if(!fixed && pos < text->size() && is_name_char((*text)[pos]))
  {
    pos = saved;
    return false;
  }
  return true;
}

bool fortran_parsert::peek_keyword(const char *keyword)
{
  const std::size_t saved = pos;
  const bool result = accept_keyword(keyword);
  pos = saved;
  return result;
}

void fortran_parsert::expect_keyword(const char *keyword)
{
  if(!accept_keyword(keyword))
    fail(std::string{"expected '"} + keyword + "'");
}

std::optional<std::string> fortran_parsert::accept_name()
{
  skip_blanks();
  if(pos >= text->size() || !is_letter((*text)[pos]))
    return {};
  const std::size_t begin = pos;
  while(pos < text->size() && is_name_char((*text)[pos]))
    ++pos;
  return text->substr(begin, pos - begin);
}

std::string fortran_parsert::expect_name()
{
  auto name = accept_name();
  if(!name.has_value())
    fail("expected a name");
  return *name;
}

std::optional<std::string> fortran_parsert::accept_keyword_equals()
{
  const std::size_t saved = pos;
  auto name = accept_name();
  if(
    name.has_value() && peek() == '=' && peek_at(1) != '=' && peek_at(1) != '>')
  {
    ++pos;
    return name;
  }
  pos = saved;
  return {};
}

std::optional<std::string> fortran_parsert::accept_label()
{
  skip_blanks();
  const std::size_t begin = pos;
  while(pos < text->size() && is_digit((*text)[pos]))
    ++pos;
  if(pos == begin)
    return {};
  if(pos - begin > 5)
  {
    pos = begin;
    return {};
  }
  std::string label = text->substr(begin, pos - begin);
  while(label.size() > 1 && label[0] == '0')
    label.erase(0, 1);
  return label;
}

std::string fortran_parsert::expect_label()
{
  auto label = accept_label();
  if(!label.has_value())
    fail("expected a statement label");
  return *label;
}

void fortran_parsert::expect_end()
{
  if(!at_end())
    fail("unexpected text at the end of the statement");
}

std::optional<std::string> fortran_parsert::peek_dot_name()
{
  skip_blanks();
  if(pos >= text->size() || (*text)[pos] != '.')
    return {};
  std::size_t i = pos + 1;
  while(i < text->size() && is_letter((*text)[i]))
    ++i;
  if(i == pos + 1 || i >= text->size() || (*text)[i] != '.')
    return {};
  return text->substr(pos + 1, i - pos - 1);
}

void fortran_parsert::fail(const std::string &message)
{
  if(pos >= error_pos)
  {
    error_pos = pos;
    error_message = message;
  }
  throw mismatcht{};
}

source_locationt fortran_parsert::location_at(std::size_t offset) const
{
  PRECONDITION(statement != nullptr);
  const auto &positions = statement->positions;
  if(positions.empty())
    return source.location(statement->start);
  if(offset >= positions.size())
    offset = positions.size() - 1;
  return source.location(positions[offset]);
}

fortran_stmt_ptrt fortran_parsert::make_stmt(fortran_stmt_kindt kind) const
{
  auto result = std::make_unique<fortran_stmtt>(kind);
  result->location = location_at(0);
  result->label = statement->label;
  return result;
}

fortran_expr_ptrt fortran_parsert::make_expr(fortran_exprt::kindt kind) const
{
  auto result = std::make_unique<fortran_exprt>(kind);
  result->location = location_at(pos);
  return result;
}

// ---- statements ----

bool fortran_parsert::next_statement()
{
  if(index >= source.statements.size())
    return false;
  statement = &source.statements[index++];
  text = &statement->text;
  pos = 0;
  fixed = statement->form == fortran_source_formt::FIXED;
  error_pos = 0;
  error_message.clear();
  return true;
}

bool fortran_parsert::starts_with(const char *prefix)
{
  skip_blanks();
  std::size_t i = pos;
  for(const char *p = prefix; *p != '\0'; ++p)
  {
    if(*p == ' ')
    {
      if(!fixed && i < text->size() && (*text)[i] == ' ')
        ++i;
      continue;
    }
    if(i >= text->size() || (*text)[i] != *p)
      return false;
    ++i;
  }
  return true;
}

bool fortran_parsert::has_assignment_form() const
{
  // an `=` (or `=>`) outside parentheses and character context, and not
  // part of `==`, `/=`, `<=` or `>=`
  const std::string &t = *text;
  int depth = 0;
  for(std::size_t i = 0; i < t.size(); ++i)
  {
    const char c = t[i];
    std::size_t end;
    if(c == '\'' || c == '"')
    {
      for(++i; i < t.size() && t[i] != c; ++i)
      {
      }
      continue;
    }
    if(statement->is_hollerith_start(i, end))
    {
      i = end - 1;
      continue;
    }
    if(c == '(' || c == '[')
      ++depth;
    else if(c == ')' || c == ']')
      --depth;
    else if(c == '=' && depth == 0)
    {
      const char before = i > 0 ? t[i - 1] : '\0';
      const char after = i + 1 < t.size() ? t[i + 1] : '\0';
      if(
        after != '=' && before != '=' && before != '/' && before != '<' &&
        before != '>')
      {
        return true;
      }
    }
  }
  return false;
}

/// Statements other than assignments are recognised by their leading
/// keyword. Each parser is only tried if the statement starts with the
/// keyword's letters, which avoids most failing attempts.
fortran_stmt_ptrt fortran_parsert::parse_statement(bool unit_start)
{
  using sk = fortran_stmt_kindt;
  fortran_stmt_ptrt result;
  auto try_parse = [&](auto parser)
  { return attempt([&]() { result = parser(); }); };
  auto try_if = [&](const char *prefix, auto parser)
  { return starts_with(prefix) && try_parse(parser); };

  const auto unit_statement = [&]() { return parse_unit_statement(true); };
  if(unit_start && try_parse(unit_statement))
    return result;

  const auto assignment = [&]() { return parse_assignment(); };
  if(has_assignment_form() && try_parse(assignment))
    return result;

  // a construct name (R1103, R1123, R1135, R1141)
  {
    const std::size_t saved = pos;
    auto name = accept_name();
    if(name.has_value() && peek() == ':' && peek_at(1) != ':')
    {
      ++pos;
      const std::string construct_name = *name;
      if(
        try_if("if", [&]() { return parse_if(construct_name); }) ||
        try_if("do", [&]() { return parse_do(construct_name); }) ||
        try_if("select", [&]() { return parse_select_case(construct_name); }))
      {
        return result;
      }
    }
    pos = saved;
  }

  static const char *const type_keywords[] = {
    "integer",
    "real",
    "double",
    "complex",
    "logical",
    "character",
    "byte",
    "type",
    "class"};
  const auto type_declaration = [&]() { return parse_type_declaration(); };
  for(const char *keyword : type_keywords)
  {
    if(try_if(keyword, type_declaration))
      return result;
  }

  static const std::pair<const char *, sk> attribute_statements[] = {
    {"dimension", sk::DIMENSION},
    {"external", sk::EXTERNAL},
    {"intrinsic", sk::INTRINSIC},
    {"save", sk::SAVE},
    {"import", sk::IMPORT},
    {"allocatable", sk::ALLOCATABLE},
    {"pointer", sk::POINTER},
    {"target", sk::TARGET},
    {"intent", sk::INTENT},
    {"optional", sk::OPTIONAL},
    {"value", sk::VALUE},
    {"volatile", sk::VOLATILE},
    {"protected", sk::PROTECTED},
    {"asynchronous", sk::ASYNCHRONOUS},
    {"contiguous", sk::CONTIGUOUS}};
  for(const auto &entry : attribute_statements)
  {
    const sk kind = entry.second;
    const bool arrays = kind == sk::DIMENSION || kind == sk::ALLOCATABLE ||
                        kind == sk::POINTER || kind == sk::TARGET;
    if(try_if(
         entry.first,
         [&]() { return parse_attribute_statement(kind, arrays); }))
    {
      return result;
    }
  }

  if(
    try_if("implicit", [&]() { return parse_implicit(); }) ||
    try_if("parameter", [&]() { return parse_parameter(); }) ||
    try_if("common", [&]() { return parse_common(); }) ||
    try_if("equivalence", [&]() { return parse_equivalence(); }) ||
    try_if("data", [&]() { return parse_data(); }) ||
    try_if("format", [&]() { return parse_format(); }) ||
    try_if("entry", [&]() { return parse_unit_statement(false); }) ||
    try_if("namelist", [&]() { return parse_namelist(); }) ||
    try_if("use", [&]() { return parse_use(); }) ||
    try_if("interface", [&]() { return parse_interface(); }) ||
    try_if("abstract", [&]() { return parse_interface(); }) ||
    try_if("procedure", [&]() { return parse_procedure_declaration(); }) ||
    try_if(
      "contains", [&]() { return parse_simple(sk::CONTAINS, false, false); }) ||
    try_if("public", [&]() { return parse_access_statement(sk::PUBLIC); }) ||
    try_if("private", [&]() { return parse_access_statement(sk::PRIVATE); }) ||
    try_parse([&]() { return parse_executable(""); }) ||
    try_if("end", [&]() { return parse_end_statement(); }))
  {
    return result;
  }

  throw fortran_syntax_errort{
    location_at(error_pos),
    error_message.empty() ? "unrecognised statement" : error_message};
}

/// The executable statements other than constructs: those that may
/// follow a logical IF (R1139, C1142).
fortran_stmt_ptrt fortran_parsert::parse_action_statement()
{
  fortran_stmt_ptrt result;
  auto try_parse = [&](auto parser)
  { return attempt([&]() { result = parser(); }); };
  if(
    (has_assignment_form() &&
     try_parse([&]() { return parse_assignment(); })) ||
    try_parse([&]() { return parse_executable(""); }))
  {
    using sk = fortran_stmt_kindt;
    const sk kind = result->kind;
    if(
      kind == sk::IF_THEN || kind == sk::ELSE_IF || kind == sk::ELSE ||
      kind == sk::DO || kind == sk::SELECT_CASE || kind == sk::CASE ||
      kind == sk::LOGICAL_IF)
    {
      fail("this statement cannot follow a logical IF");
    }
    return result;
  }
  fail(error_message.empty() ? "expected a statement" : error_message);
}

bool fortran_parsert::is_unit_end(const fortran_stmtt &stmt) const
{
  if(stmt.kind != fortran_stmt_kindt::END)
    return false;
  using et = fortran_end_stmtt::kindt;
  const et kind = stmt.get<fortran_end_stmtt>().kind;
  return kind == et::UNIT || kind == et::PROGRAM || kind == et::SUBROUTINE ||
         kind == et::FUNCTION || kind == et::BLOCK_DATA || kind == et::MODULE;
}

static bool
end_matches(fortran_program_unitt::kindt unit, fortran_end_stmtt::kindt end)
{
  using ut = fortran_program_unitt::kindt;
  using et = fortran_end_stmtt::kindt;
  return end == et::UNIT || (end == et::PROGRAM && unit == ut::MAIN_PROGRAM) ||
         (end == et::SUBROUTINE && unit == ut::SUBROUTINE) ||
         (end == et::FUNCTION && unit == ut::FUNCTION) ||
         (end == et::BLOCK_DATA && unit == ut::BLOCK_DATA) ||
         (end == et::MODULE && unit == ut::MODULE);
}

namespace
{
/// The parts of a scoping unit, in the order that R504, R505 and R509
/// require: USE statements, IMPORT statements, the implicit part,
/// declarations, and the execution part.
enum class unit_partt
{
  USE,
  IMPORT,
  IMPLICIT,
  DECLARATIONS,
  EXECUTION
};
} // namespace

/// `name([name, ...]) = expr`, the form of a statement function (R1544).
/// In a specification part, Flang's parser takes it for one, as we do
/// for checking the statement order; semantic analysis decides.
static bool has_statement_function_form(const fortran_stmtt &stmt)
{
  if(stmt.kind != fortran_stmt_kindt::ASSIGNMENT)
    return false;
  const auto &lhs = *stmt.get<fortran_assignment_stmtt>().lhs;
  if(
    lhs.kind != fortran_exprt::kindt::PART_REF ||
    lhs.operands[0]->kind != fortran_exprt::kindt::NAME)
  {
    return false;
  }
  for(std::size_t i = 1; i < lhs.operands.size(); ++i)
    if(lhs.operands[i]->kind != fortran_exprt::kindt::NAME)
      return false;
  return true;
}

/// Check that `stmt` may follow the statements before it in a program
/// unit of kind `unit` (F2023 Table 14.1), and update `part`.
static void check_statement_order(
  const fortran_stmtt &stmt,
  bool specification_only,
  unit_partt &part)
{
  using sk = fortran_stmt_kindt;
  using pt = unit_partt;
  auto error = [&](const char *message)
  { throw fortran_syntax_errort{stmt.location, message}; };
  auto at_most = [&](pt limit, const char *message)
  {
    if(part > limit)
      error(message);
    if(part < limit)
      part = limit;
  };
  switch(stmt.kind)
  {
  case sk::USE:
    if(part > pt::USE)
      error("USE statement after other specification statements");
    return;
  case sk::IMPORT:
    at_most(pt::IMPORT, "IMPORT statement out of order");
    return;
  case sk::IMPLICIT:
    at_most(pt::IMPLICIT, "IMPLICIT statement after declarations");
    return;
  case sk::PARAMETER:
    if(part == pt::EXECUTION)
      error("PARAMETER statement after executable statements");
    if(part < pt::IMPLICIT)
      part = pt::IMPLICIT;
    return;
  case sk::FORMAT:
  case sk::ENTRY:
    if(part < pt::IMPLICIT)
      part = pt::IMPLICIT;
    return;
  case sk::DATA:
    if(part < pt::DECLARATIONS)
      part = pt::DECLARATIONS;
    return;
  case sk::TYPE_DECLARATION:
  case sk::PROCEDURE_DECLARATION:
  case sk::PROCEDURE:
  case sk::ALLOCATABLE:
  case sk::ASYNCHRONOUS:
  case sk::CONTIGUOUS:
  case sk::DIMENSION:
  case sk::EXTERNAL:
  case sk::INTENT:
  case sk::INTRINSIC:
  case sk::OPTIONAL:
  case sk::POINTER:
  case sk::PRIVATE:
  case sk::PROTECTED:
  case sk::PUBLIC:
  case sk::SAVE:
  case sk::TARGET:
  case sk::VALUE:
  case sk::VOLATILE:
  case sk::COMMON:
  case sk::EQUIVALENCE:
  case sk::NAMELIST:
  case sk::INTERFACE:
    at_most(
      pt::DECLARATIONS, "specification statement after executable statements");
    return;
  case sk::ASSIGNMENT:
    if(
      !specification_only && part < pt::EXECUTION &&
      has_statement_function_form(stmt))
    {
      part = pt::DECLARATIONS;
      return;
    }
    break;
  case sk::PROGRAM:
  case sk::SUBROUTINE:
  case sk::FUNCTION:
  case sk::BLOCK_DATA:
  case sk::MODULE:
  case sk::CONTAINS:
    return;
  case sk::END:
  case sk::POINTER_ASSIGNMENT:
  case sk::ASSIGN:
  case sk::GOTO:
  case sk::COMPUTED_GOTO:
  case sk::ASSIGNED_GOTO:
  case sk::ARITHMETIC_IF:
  case sk::LOGICAL_IF:
  case sk::IF_THEN:
  case sk::ELSE_IF:
  case sk::ELSE:
  case sk::DO:
  case sk::CONTINUE:
  case sk::STOP:
  case sk::ERROR_STOP:
  case sk::PAUSE:
  case sk::RETURN:
  case sk::EXIT:
  case sk::CYCLE:
  case sk::CALL:
  case sk::SELECT_CASE:
  case sk::CASE:
  case sk::ALLOCATE:
  case sk::DEALLOCATE:
  case sk::NULLIFY:
  case sk::READ:
  case sk::WRITE:
  case sk::PRINT:
  case sk::OPEN:
  case sk::CLOSE:
  case sk::INQUIRE:
  case sk::BACKSPACE:
  case sk::ENDFILE:
  case sk::REWIND:
  case sk::FLUSH:
  case sk::WAIT:
    break;
  }
  // an executable statement
  if(specification_only)
    error("executable statement in a specification-only scoping unit");
  part = pt::EXECUTION;
}

namespace
{
/// Builds the nested view of a program unit's statements and checks that
/// constructs are properly nested (R1101, R1119-R1133, R1134-R1138,
/// R1140-R1145) and that their names match (C1105-C1150).
class construct_buildert
{
public:
  explicit construct_buildert(fortran_blockt &root)
  {
    stack.push_back(framet{nullptr, &root, "", ""});
  }

  void add(const fortran_stmtt &);
  void finish();

protected:
  struct framet
  {
    fortran_constructt *construct;
    fortran_blockt *block;
    /// the terminal label of a labelled DO
    std::string do_label;
    std::string name;
  };
  std::vector<framet> stack;

  [[noreturn]] static void
  error(const fortran_stmtt &stmt, const std::string &message)
  {
    throw fortran_syntax_errort{stmt.location, message};
  }

  framet &top()
  {
    return stack.back();
  }

  void open(
    fortran_constructt::kindt,
    const fortran_stmtt &,
    const std::string &do_label,
    const std::string &name);
  /// the next part of the innermost construct, which must be of `kind`
  void next_part(
    fortran_constructt::kindt,
    const fortran_stmtt &,
    const std::string &name,
    const char *what);
  void close(
    fortran_constructt::kindt,
    const fortran_stmtt &,
    const std::string &name,
    const char *what);
  void close_labelled_loops(const fortran_stmtt &);
  static const char *describe(fortran_constructt::kindt);
};
} // namespace

const char *construct_buildert::describe(fortran_constructt::kindt kind)
{
  switch(kind)
  {
  case fortran_constructt::kindt::IF:
    return "IF construct lacks END IF";
  case fortran_constructt::kindt::DO:
    return "DO loop lacks its END DO or terminal statement";
  case fortran_constructt::kindt::SELECT_CASE:
    return "SELECT CASE construct lacks END SELECT";
  }
  UNREACHABLE;
}

void construct_buildert::open(
  fortran_constructt::kindt kind,
  const fortran_stmtt &stmt,
  const std::string &do_label,
  const std::string &name)
{
  fortran_nodet node;
  node.construct = std::make_unique<fortran_constructt>();
  node.construct->kind = kind;
  node.construct->parts.emplace_back();
  node.construct->parts.back().stmt = &stmt;
  fortran_constructt *construct = node.construct.get();
  top().block->push_back(std::move(node));
  stack.push_back(
    framet{construct, &construct->parts.back().block, do_label, name});
}

void construct_buildert::next_part(
  fortran_constructt::kindt kind,
  const fortran_stmtt &stmt,
  const std::string &name,
  const char *what)
{
  if(top().construct == nullptr || top().construct->kind != kind)
    error(stmt, std::string{what} + " outside its construct");
  if(!name.empty() && name != top().name)
    error(stmt, "construct name does not match");
  auto &parts = top().construct->parts;
  if(
    kind == fortran_constructt::kindt::IF &&
    parts.back().stmt->kind == fortran_stmt_kindt::ELSE)
  {
    error(stmt, std::string{what} + " after ELSE");
  }
  parts.emplace_back();
  parts.back().stmt = &stmt;
  top().block = &parts.back().block;
}

void construct_buildert::close(
  fortran_constructt::kindt kind,
  const fortran_stmtt &stmt,
  const std::string &name,
  const char *what)
{
  if(top().construct == nullptr || top().construct->kind != kind)
    error(stmt, std::string{what} + " outside its construct");
  if(name != top().name)
    error(stmt, "construct name does not match");
  if(!top().do_label.empty() && stmt.label != top().do_label)
    error(stmt, "END DO of a labelled DO loop must have its label");
  top().construct->end = &stmt;
  stack.pop_back();
}

void construct_buildert::close_labelled_loops(const fortran_stmtt &stmt)
{
  // the loops whose terminal statement this is; more than one is shared
  // termination (deleted, F2023 B.2)
  while(!stmt.label.empty() && top().construct != nullptr &&
        top().do_label == stmt.label)
  {
    stack.pop_back();
  }
}

void construct_buildert::add(const fortran_stmtt &stmt)
{
  using sk = fortran_stmt_kindt;
  using ck = fortran_constructt::kindt;
  if(
    top().construct != nullptr && top().construct->kind == ck::SELECT_CASE &&
    top().construct->parts.size() == 1 && stmt.kind != sk::CASE &&
    !(stmt.kind == sk::END &&
      stmt.get<fortran_end_stmtt>().kind == fortran_end_stmtt::kindt::SELECT))
  {
    error(stmt, "expected CASE after SELECT CASE");
  }
  if(stmt.kind == sk::IF_THEN)
  {
    open(ck::IF, stmt, "", stmt.get<fortran_if_stmtt>().construct_name);
    return;
  }
  if(stmt.kind == sk::ELSE_IF)
  {
    next_part(
      ck::IF, stmt, stmt.get<fortran_if_stmtt>().construct_name, "ELSE IF");
    return;
  }
  if(stmt.kind == sk::ELSE)
  {
    next_part(ck::IF, stmt, stmt.get<fortran_simple_stmtt>().name, "ELSE");
    return;
  }
  if(stmt.kind == sk::DO)
  {
    const auto &loop = stmt.get<fortran_do_stmtt>();
    open(ck::DO, stmt, loop.label, loop.construct_name);
    return;
  }
  if(stmt.kind == sk::SELECT_CASE)
  {
    open(
      ck::SELECT_CASE, stmt, "", stmt.get<fortran_case_stmtt>().construct_name);
    return;
  }
  if(stmt.kind == sk::CASE)
  {
    next_part(
      ck::SELECT_CASE,
      stmt,
      stmt.get<fortran_case_stmtt>().construct_name,
      "CASE");
    return;
  }
  if(stmt.kind == sk::END)
  {
    using et = fortran_end_stmtt::kindt;
    const auto &end = stmt.get<fortran_end_stmtt>();
    if(end.kind == et::IF)
    {
      close(ck::IF, stmt, end.name, "END IF");
      close_labelled_loops(stmt);
      return;
    }
    if(end.kind == et::DO)
    {
      close(ck::DO, stmt, end.name, "END DO");
      return;
    }
    if(end.kind == et::SELECT)
    {
      close(ck::SELECT_CASE, stmt, end.name, "END SELECT");
      close_labelled_loops(stmt);
      return;
    }
  }
  if(stmt.kind == sk::CONTAINS && stack.size() > 1)
  {
    error(
      *top().construct->parts.front().stmt, describe(top().construct->kind));
  }
  fortran_nodet node;
  node.stmt = &stmt;
  top().block->push_back(std::move(node));
  close_labelled_loops(stmt);
}

void construct_buildert::finish()
{
  if(stack.size() > 1)
  {
    error(
      *top().construct->parts.front().stmt, describe(top().construct->kind));
  }
}

std::unique_ptr<fortran_program_unitt> fortran_parsert::parse_program_unit(
  fortran_stmt_ptrt first,
  bool interface_body)
{
  using sk = fortran_stmt_kindt;
  using ut = fortran_program_unitt::kindt;
  auto unit = std::make_unique<fortran_program_unitt>();
  const sk first_kind = first->kind;
  unit->kind = first_kind == sk::SUBROUTINE   ? ut::SUBROUTINE
               : first_kind == sk::FUNCTION   ? ut::FUNCTION
               : first_kind == sk::BLOCK_DATA ? ut::BLOCK_DATA
               : first_kind == sk::MODULE     ? ut::MODULE
                                              : ut::MAIN_PROGRAM;

  auto check_end = [&](fortran_stmt_ptrt end)
  {
    if(!end_matches(unit->kind, end->get<fortran_end_stmtt>().kind))
      throw fortran_syntax_errort{
        end->location, "END statement does not match the program unit"};
    unit->end = std::move(end);
    construct_buildert builder{unit->body};
    for(const auto &stmt : unit->statements)
      builder.add(*stmt);
    builder.finish();
  };

  if(is_unit_end(*first))
  {
    check_end(std::move(first));
    return unit;
  }
  // a module, block data unit or interface body has no execution part
  // (R1404, R1420, R1505)
  const bool specification_only =
    interface_body || unit->kind == ut::MODULE || unit->kind == ut::BLOCK_DATA;
  unit_partt part = unit_partt::USE;
  check_statement_order(*first, specification_only, part);
  if(first->kind == fortran_stmt_kindt::INTERFACE)
    parse_interface_block(*first);
  bool in_contains = first->kind == fortran_stmt_kindt::CONTAINS;
  const source_locationt start = first->location;
  unit->statements.push_back(std::move(first));

  while(true)
  {
    if(!next_statement())
      throw fortran_syntax_errort{start, "program unit lacks an END statement"};
    auto stmt = parse_statement(in_contains);
    if(is_unit_end(*stmt))
    {
      check_end(std::move(stmt));
      return unit;
    }
    if(in_contains)
    {
      if(
        stmt->kind != fortran_stmt_kindt::SUBROUTINE &&
        stmt->kind != fortran_stmt_kindt::FUNCTION)
      {
        throw fortran_syntax_errort{
          stmt->location, "expected a subprogram after CONTAINS"};
      }
      unit->subprograms.push_back(parse_program_unit(std::move(stmt), false));
      continue;
    }
    check_statement_order(*stmt, specification_only, part);
    if(stmt->kind == fortran_stmt_kindt::INTERFACE)
      parse_interface_block(*stmt);
    else if(stmt->kind == fortran_stmt_kindt::CONTAINS)
      in_contains = true;
    unit->statements.push_back(std::move(stmt));
  }
}

void fortran_parsert::parse_interface_block(fortran_stmtt &interface_stmt)
{
  auto &block = interface_stmt.get<fortran_interface_blockt>();
  while(true)
  {
    if(!next_statement())
      throw fortran_syntax_errort{
        interface_stmt.location, "INTERFACE block lacks END INTERFACE"};
    fortran_stmt_ptrt stmt;
    if(attempt(
         [&]()
         {
           stmt = parse_end_statement();
           if(
             stmt->get<fortran_end_stmtt>().kind !=
             fortran_end_stmtt::kindt::INTERFACE)
           {
             fail("expected END INTERFACE");
           }
         }))
    {
      block.end = std::move(stmt);
      return;
    }
    const auto procedure = [&]() { stmt = parse_procedure_statement(); };
    if(attempt(procedure))
    {
      block.items.emplace_back();
      block.items.back().procedure = std::move(stmt);
      continue;
    }
    const auto body = [&]() { stmt = parse_unit_statement(true); };
    if(!attempt(body))
    {
      throw fortran_syntax_errort{
        location_at(error_pos),
        error_message.empty() ? "expected an interface body" : error_message};
    }
    if(
      stmt->kind != fortran_stmt_kindt::SUBROUTINE &&
      stmt->kind != fortran_stmt_kindt::FUNCTION)
    {
      throw fortran_syntax_errort{stmt->location, "expected an interface body"};
    }
    block.items.emplace_back();
    block.items.back().body = parse_program_unit(std::move(stmt), true);
  }
}

fortran_filet fortran_parsert::parse_file()
{
  fortran_filet file;
  while(next_statement())
  {
    auto first = parse_statement(true);
    file.units.push_back(parse_program_unit(std::move(first), false));
  }
  return file;
}

fortran_filet fortran_parse(const fortran_prescan_resultt &source)
{
  fortran_parsert parser{source};
  return parser.parse_file();
}
