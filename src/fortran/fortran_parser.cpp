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

char fortran_parsert::peek_next()
{
  skip_blanks();
  std::size_t i = pos + 1;
  while(i < text->size() && (*text)[i] == ' ')
    ++i;
  return i < text->size() ? (*text)[i] : '\0';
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
      const auto construct = [&]()
      { return parse_construct_statement(construct_name); };
      if(try_parse(construct))
        return result;
    }
    pos = saved;
  }

  // TYPE IS (...) in a SELECT TYPE construct, RANK (...) in SELECT RANK
  if(!open_selects.empty())
  {
    const auto guard = [&]() { return parse_type_guard(); };
    const auto rank = [&]() { return parse_rank_case(); };
    if(
      open_selects.back() == sk::SELECT_TYPE &&
      (try_if("type", guard) || try_if("class", guard)))
    {
      return result;
    }
    if(open_selects.back() == sk::SELECT_RANK && try_if("rank", rank))
      return result;
  }

  static const char *const type_keywords[] = {
    "integer",
    "real",
    "double",
    "complex",
    "logical",
    "character",
    "byte",
    "unsigned",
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
    {"contiguous", sk::CONTIGUOUS},
    {"codimension", sk::CODIMENSION}};
  const auto cray_pointer = [&]() { return parse_cray_pointer(); };
  if(try_if("pointer", cray_pointer))
    return result;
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
    try_if("type", [&]() { return parse_type_definition(); }) ||
    try_if("enum", [&]() { return parse_enum(); }) ||
    try_if("bind", [&]() { return parse_bind_statement(); }) ||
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
         kind == et::FUNCTION || kind == et::BLOCK_DATA || kind == et::MODULE ||
         kind == et::SUBMODULE || kind == et::PROCEDURE;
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
         (end == et::MODULE && unit == ut::MODULE) ||
         (end == et::SUBMODULE && unit == ut::SUBMODULE) ||
         (end == et::PROCEDURE && unit == ut::MODULE_PROCEDURE);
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
  case sk::DERIVED_TYPE:
  case sk::SEQUENCE:
  case sk::TYPE_BOUND_PROCEDURE:
  case sk::GENERIC:
  case sk::FINAL:
  case sk::ENUM:
  case sk::ENUMERATOR:
  case sk::CODIMENSION:
  case sk::BIND:
  case sk::CRAY_POINTER:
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
  case sk::SUBMODULE:
  case sk::MODULE_PROCEDURE:
  case sk::CONTAINS:
    return;
  case sk::WHERE_CONSTRUCT:
  case sk::WHERE:
  case sk::ELSEWHERE:
  case sk::FORALL_CONSTRUCT:
  case sk::FORALL:
  case sk::BLOCK:
  case sk::ASSOCIATE:
  case sk::SELECT_TYPE:
  case sk::TYPE_GUARD:
  case sk::SELECT_RANK:
  case sk::RANK_CASE:
  case sk::CRITICAL:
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
  case fortran_constructt::kindt::WHERE:
    return "WHERE construct lacks END WHERE";
  case fortran_constructt::kindt::FORALL:
    return "FORALL construct lacks END FORALL";
  case fortran_constructt::kindt::BLOCK:
    return "BLOCK construct lacks END BLOCK";
  case fortran_constructt::kindt::ASSOCIATE:
    return "ASSOCIATE construct lacks END ASSOCIATE";
  case fortran_constructt::kindt::SELECT_TYPE:
    return "SELECT TYPE construct lacks END SELECT";
  case fortran_constructt::kindt::SELECT_RANK:
    return "SELECT RANK construct lacks END SELECT";
  case fortran_constructt::kindt::CRITICAL:
    return "CRITICAL construct lacks END CRITICAL";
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
    top().construct != nullptr &&
    (top().construct->kind == ck::SELECT_CASE ||
     top().construct->kind == ck::SELECT_TYPE ||
     top().construct->kind == ck::SELECT_RANK) &&
    top().construct->parts.size() == 1 && stmt.kind != sk::CASE &&
    stmt.kind != sk::TYPE_GUARD && stmt.kind != sk::RANK_CASE &&
    !(stmt.kind == sk::END &&
      stmt.get<fortran_end_stmtt>().kind == fortran_end_stmtt::kindt::SELECT))
  {
    error(stmt, "expected CASE after SELECT");
  }
  struct openert
  {
    sk kind;
    ck construct;
  };
  static const openert openers[] = {
    {sk::WHERE_CONSTRUCT, ck::WHERE},
    {sk::FORALL_CONSTRUCT, ck::FORALL},
    {sk::BLOCK, ck::BLOCK},
    {sk::ASSOCIATE, ck::ASSOCIATE},
    {sk::SELECT_TYPE, ck::SELECT_TYPE},
    {sk::SELECT_RANK, ck::SELECT_RANK},
    {sk::CRITICAL, ck::CRITICAL}};
  for(const auto &opener : openers)
  {
    if(stmt.kind != opener.kind)
      continue;
    std::string name;
    if(stmt.kind == sk::WHERE_CONSTRUCT)
      name = stmt.get<fortran_if_stmtt>().construct_name;
    else if(stmt.kind == sk::FORALL_CONSTRUCT)
      name = stmt.get<fortran_forall_stmtt>().construct_name;
    else if(stmt.kind == sk::BLOCK || stmt.kind == sk::CRITICAL)
      name = stmt.get<fortran_simple_stmtt>().name;
    else
      name = stmt.get<fortran_associate_stmtt>().construct_name;
    open(opener.construct, stmt, "", name);
    return;
  }
  if(stmt.kind == sk::ELSEWHERE)
  {
    if(
      top().construct != nullptr && top().construct->kind == ck::WHERE &&
      !top().construct->parts.back().stmt->get<fortran_if_stmtt>().condition &&
      top().construct->parts.back().stmt->kind == sk::ELSEWHERE)
    {
      error(stmt, "ELSEWHERE after ELSEWHERE");
    }
    next_part(
      ck::WHERE,
      stmt,
      stmt.get<fortran_if_stmtt>().construct_name,
      "ELSEWHERE");
    return;
  }
  if(stmt.kind == sk::TYPE_GUARD)
  {
    next_part(
      ck::SELECT_TYPE,
      stmt,
      stmt.get<fortran_type_guard_stmtt>().construct_name,
      "type guard");
    return;
  }
  if(stmt.kind == sk::RANK_CASE)
  {
    next_part(
      ck::SELECT_RANK,
      stmt,
      stmt.get<fortran_case_stmtt>().construct_name,
      "RANK");
    return;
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
      const ck kind = top().construct != nullptr &&
                          (top().construct->kind == ck::SELECT_TYPE ||
                           top().construct->kind == ck::SELECT_RANK)
                        ? top().construct->kind
                        : ck::SELECT_CASE;
      close(kind, stmt, end.name, "END SELECT");
      close_labelled_loops(stmt);
      return;
    }
    static const std::pair<et, ck> closers[] = {
      {et::WHERE, ck::WHERE},
      {et::FORALL, ck::FORALL},
      {et::BLOCK, ck::BLOCK},
      {et::ASSOCIATE, ck::ASSOCIATE},
      {et::CRITICAL, ck::CRITICAL}};
    for(const auto &closer : closers)
    {
      if(end.kind == closer.first)
      {
        close(closer.second, stmt, end.name, "END");
        close_labelled_loops(stmt);
        return;
      }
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
  unit->kind = first_kind == sk::SUBROUTINE         ? ut::SUBROUTINE
               : first_kind == sk::FUNCTION         ? ut::FUNCTION
               : first_kind == sk::BLOCK_DATA       ? ut::BLOCK_DATA
               : first_kind == sk::MODULE           ? ut::MODULE
               : first_kind == sk::SUBMODULE        ? ut::SUBMODULE
               : first_kind == sk::MODULE_PROCEDURE ? ut::MODULE_PROCEDURE
                                                    : ut::MAIN_PROGRAM;
  open_selects.clear();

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
  const bool specification_only = interface_body || unit->kind == ut::MODULE ||
                                  unit->kind == ut::SUBMODULE ||
                                  unit->kind == ut::BLOCK_DATA;
  unit_partt part = unit_partt::USE;
  // the parts of the scoping units around the current BLOCK construct
  std::vector<unit_partt> enclosing_parts;

  // check the order of a statement and parse what belongs to it
  auto handle = [&](fortran_stmtt &stmt)
  {
    check_statement_order(stmt, specification_only, part);
    if(stmt.kind == sk::INTERFACE)
      parse_interface_block(stmt);
    else if(stmt.kind == sk::DERIVED_TYPE)
      parse_type_definition_body(stmt);
    else if(stmt.kind == sk::ENUM)
      parse_enum_body(stmt);
    else if(
      stmt.kind == sk::SELECT_CASE || stmt.kind == sk::SELECT_TYPE ||
      stmt.kind == sk::SELECT_RANK)
    {
      open_selects.push_back(stmt.kind);
    }
    else if(stmt.kind == sk::BLOCK)
    {
      // a BLOCK construct has its own specification part (R1107)
      enclosing_parts.push_back(part);
      part = unit_partt::USE;
    }
    else if(stmt.kind == sk::END)
    {
      const auto end = stmt.get<fortran_end_stmtt>().kind;
      if(end == fortran_end_stmtt::kindt::SELECT && !open_selects.empty())
        open_selects.pop_back();
      else if(
        end == fortran_end_stmtt::kindt::BLOCK && !enclosing_parts.empty())
      {
        part = enclosing_parts.back();
        enclosing_parts.pop_back();
      }
    }
  };

  handle(*first);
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
        stmt->kind != fortran_stmt_kindt::FUNCTION &&
        stmt->kind != fortran_stmt_kindt::MODULE_PROCEDURE)
      {
        throw fortran_syntax_errort{
          stmt->location, "expected a subprogram after CONTAINS"};
      }
      unit->subprograms.push_back(parse_program_unit(std::move(stmt), false));
      continue;
    }
    handle(*stmt);
    if(stmt->kind == fortran_stmt_kindt::CONTAINS)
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
