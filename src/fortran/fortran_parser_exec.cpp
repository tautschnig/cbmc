/*******************************************************************\

Module: Fortran Parser

Author: Kiro

\*******************************************************************/

/// \file
/// Fortran parser: executable statements (clauses 10.2, 11) and
/// input/output statements (clause 12).

#include "fortran_parser_class.h"

#include <util/invariant.h>

#include <cctype>

static bool is_digit(char c)
{
  return c >= '0' && c <= '9';
}

// R1032 assignment-stmt, R1033 pointer-assignment-stmt
fortran_stmt_ptrt fortran_parsert::parse_assignment()
{
  auto stmt = make_stmt(fortran_stmt_kindt::ASSIGNMENT);
  fortran_assignment_stmtt assignment;
  assignment.lhs = parse_designator();
  if(accept("=>"))
    stmt->kind = fortran_stmt_kindt::POINTER_ASSIGNMENT;
  else if(peek() == '=' && peek_at(1) != '=')
    ++pos;
  else
    fail("expected '='");
  assignment.rhs = parse_expr();
  expect_end();
  stmt->data = std::move(assignment);
  return stmt;
}

fortran_stmt_ptrt
fortran_parsert::parse_executable(const std::string &construct_name)
{
  using sk = fortran_stmt_kindt;
  fortran_stmt_ptrt result;
  auto try_parse = [&](auto parser)
  { return attempt([&]() { result = parser(); }); };
  auto try_if = [&](const char *prefix, auto parser)
  { return starts_with(prefix) && try_parse(parser); };
  static const std::pair<const char *, sk> simple[] = {
    {"continue", sk::CONTINUE},
    {"return", sk::RETURN},
    {"stop", sk::STOP},
    {"error", sk::ERROR_STOP},
    {"pause", sk::PAUSE},
    {"exit", sk::EXIT},
    {"cycle", sk::CYCLE}};
  for(const auto &entry : simple)
  {
    const sk kind = entry.second;
    const bool expr = kind != sk::EXIT && kind != sk::CYCLE;
    const auto parser = [&]() { return parse_simple(kind, expr, !expr); };
    if(try_if(entry.first, parser))
      return result;
  }
  static const std::pair<const char *, sk> io[] = {
    {"read", sk::READ},
    {"write", sk::WRITE},
    {"print", sk::PRINT},
    {"open", sk::OPEN},
    {"close", sk::CLOSE},
    {"inquire", sk::INQUIRE},
    {"backspace", sk::BACKSPACE},
    {"end", sk::ENDFILE},
    {"rewind", sk::REWIND},
    {"flush", sk::FLUSH},
    {"wait", sk::WAIT}};
  for(const auto &entry : io)
  {
    const sk kind = entry.second;
    const auto parser = [&]() { return parse_io(kind); };
    if(try_if(entry.first, parser))
      return result;
  }
  static const std::pair<const char *, sk> allocation[] = {
    {"allocate", sk::ALLOCATE},
    {"deallocate", sk::DEALLOCATE},
    {"nullify", sk::NULLIFY}};
  for(const auto &entry : allocation)
  {
    const sk kind = entry.second;
    const auto parser = [&]() { return parse_allocation(kind); };
    if(try_if(entry.first, parser))
      return result;
  }
  if(
    try_if("if", [&]() { return parse_if(construct_name); }) ||
    try_if("else", [&]() { return parse_else(); }) ||
    try_if("do", [&]() { return parse_do(construct_name); }) ||
    try_if("go", [&]() { return parse_goto(); }) ||
    try_if("call", [&]() { return parse_call(); }) ||
    try_if("assign", [&]() { return parse_assign(); }) ||
    try_if("select", [&]() { return parse_select_case(construct_name); }) ||
    try_if("case", [&]() { return parse_case(); }))
  {
    return result;
  }
  fail(error_message.empty() ? "unrecognised statement" : error_message);
}

// R1139 if-stmt, R1136 if-then-stmt, arithmetic IF (deleted, F2023 B.2)
fortran_stmt_ptrt fortran_parsert::parse_if(const std::string &construct_name)
{
  auto stmt = make_stmt(fortran_stmt_kindt::LOGICAL_IF);
  expect_keyword("if");
  expect('(');
  auto condition = parse_expr();
  expect(')');

  {
    const std::size_t saved = pos;
    if(accept_keyword("then") && at_end())
    {
      stmt->kind = fortran_stmt_kindt::IF_THEN;
      fortran_if_stmtt if_then;
      if_then.construct_name = construct_name;
      if_then.condition = std::move(condition);
      stmt->data = std::move(if_then);
      return stmt;
    }
    pos = saved;
  }
  if(!construct_name.empty())
    fail("expected THEN");

  if(is_digit(peek()))
  {
    stmt->kind = fortran_stmt_kindt::ARITHMETIC_IF;
    fortran_goto_stmtt arithmetic;
    arithmetic.expr = std::move(condition);
    arithmetic.labels.push_back(expect_label());
    expect(',');
    arithmetic.labels.push_back(expect_label());
    expect(',');
    arithmetic.labels.push_back(expect_label());
    expect_end();
    stmt->data = std::move(arithmetic);
    return stmt;
  }

  fortran_if_stmtt logical_if;
  logical_if.condition = std::move(condition);
  skip_blanks();
  const std::size_t action_start = pos;
  logical_if.action = parse_action_statement();
  logical_if.action->label.clear();
  logical_if.action->location = location_at(action_start);
  stmt->data = std::move(logical_if);
  return stmt;
}

// R1137 else-if-stmt, R1138 else-stmt
fortran_stmt_ptrt fortran_parsert::parse_else()
{
  if(accept_keyword("else if"))
  {
    auto stmt = make_stmt(fortran_stmt_kindt::ELSE_IF);
    fortran_if_stmtt else_if;
    expect('(');
    else_if.condition = parse_expr();
    expect(')');
    expect_keyword("then");
    if(auto name = accept_name())
      else_if.construct_name = *name;
    expect_end();
    stmt->data = std::move(else_if);
    return stmt;
  }
  auto stmt = make_stmt(fortran_stmt_kindt::ELSE);
  expect_keyword("else");
  fortran_simple_stmtt else_stmt;
  if(auto name = accept_name())
  {
    // ELSEWHERE belongs to a WHERE construct
    if(*name == "where")
      fail("ELSEWHERE is not supported");
    else_stmt.name = *name;
  }
  expect_end();
  stmt->data = std::move(else_stmt);
  return stmt;
}

// R1121 do-stmt, R1123 loop-control
fortran_stmt_ptrt fortran_parsert::parse_do(const std::string &construct_name)
{
  auto stmt = make_stmt(fortran_stmt_kindt::DO);
  fortran_do_stmtt loop;
  loop.construct_name = construct_name;
  expect_keyword("do");
  if(auto label = accept_label())
  {
    loop.label = *label;
    accept(',');
  }
  if(at_end())
  {
    stmt->data = std::move(loop);
    return stmt;
  }
  {
    const std::size_t saved = pos;
    if(accept_keyword("while") && peek() == '(')
    {
      loop.control = fortran_do_stmtt::controlt::WHILE;
      expect('(');
      loop.exprs.push_back(parse_expr());
      expect(')');
      expect_end();
      stmt->data = std::move(loop);
      return stmt;
    }
    pos = saved;
  }
  loop.control = fortran_do_stmtt::controlt::COUNTED;
  auto variable = make_expr(fortran_exprt::kindt::NAME);
  variable->text = expect_name();
  loop.exprs.push_back(std::move(variable));
  if(peek() != '=' || peek_at(1) == '=')
    fail("expected '='");
  ++pos;
  loop.exprs.push_back(parse_expr());
  expect(',');
  loop.exprs.push_back(parse_expr());
  if(accept(','))
    loop.exprs.push_back(parse_expr());
  else
    loop.exprs.push_back(nullptr);
  expect_end();
  stmt->data = std::move(loop);
  return stmt;
}

// R1157 goto-stmt, R1158 computed-goto-stmt, assigned GO TO (deleted)
fortran_stmt_ptrt fortran_parsert::parse_goto()
{
  auto stmt = make_stmt(fortran_stmt_kindt::GOTO);
  fortran_goto_stmtt go_to;
  expect_keyword("go to");
  auto label_list = [&]()
  {
    expect('(');
    do
      go_to.labels.push_back(expect_label());
    while(accept(','));
    expect(')');
  };
  if(peek() == '(')
  {
    stmt->kind = fortran_stmt_kindt::COMPUTED_GOTO;
    label_list();
    accept(',');
    go_to.expr = parse_expr();
  }
  else if(is_digit(peek()))
    go_to.labels.push_back(expect_label());
  else
  {
    stmt->kind = fortran_stmt_kindt::ASSIGNED_GOTO;
    auto variable = make_expr(fortran_exprt::kindt::NAME);
    variable->text = expect_name();
    go_to.expr = std::move(variable);
    if(accept(',') || peek() == '(')
      label_list();
  }
  expect_end();
  stmt->data = std::move(go_to);
  return stmt;
}

// ASSIGN statement (deleted, F2023 B.2; F77 10.3)
fortran_stmt_ptrt fortran_parsert::parse_assign()
{
  auto stmt = make_stmt(fortran_stmt_kindt::ASSIGN);
  fortran_goto_stmtt assign;
  expect_keyword("assign");
  assign.labels.push_back(expect_label());
  expect_keyword("to");
  auto variable = make_expr(fortran_exprt::kindt::NAME);
  variable->text = expect_name();
  assign.expr = std::move(variable);
  expect_end();
  stmt->data = std::move(assign);
  return stmt;
}

// R1521 call-stmt
fortran_stmt_ptrt fortran_parsert::parse_call()
{
  auto stmt = make_stmt(fortran_stmt_kindt::CALL);
  fortran_call_stmtt call;
  expect_keyword("call");
  // R1522 procedure-designator: a name, or data-ref % binding-name
  auto callee = make_expr(fortran_exprt::kindt::NAME);
  callee->text = expect_name();
  while(true)
  {
    if(peek() == '%')
    {
      ++pos;
      auto component =
        std::make_unique<fortran_exprt>(fortran_exprt::kindt::COMPONENT);
      component->location = callee->location;
      component->text = expect_name();
      component->operands.push_back(std::move(callee));
      callee = std::move(component);
      continue;
    }
    if(peek() == '(')
    {
      ++pos;
      fortran_exprst arguments;
      parse_arguments(arguments, true);
      if(peek() == '%')
      {
        // the list was a subscript list of the data-ref
        auto ref =
          std::make_unique<fortran_exprt>(fortran_exprt::kindt::PART_REF);
        ref->location = callee->location;
        ref->operands.push_back(std::move(callee));
        for(auto &a : arguments)
          ref->operands.push_back(std::move(a));
        callee = std::move(ref);
        continue;
      }
      call.has_argument_list = true;
      call.arguments = std::move(arguments);
    }
    break;
  }
  call.callee = std::move(callee);
  expect_end();
  stmt->data = std::move(call);
  return stmt;
}

fortran_stmt_ptrt fortran_parsert::parse_simple(
  fortran_stmt_kindt kind,
  bool allow_expr,
  bool allow_name)
{
  using sk = fortran_stmt_kindt;
  static const std::pair<sk, const char *> keywords[] = {
    {sk::CONTINUE, "continue"},
    {sk::RETURN, "return"},
    {sk::STOP, "stop"},
    {sk::ERROR_STOP, "error stop"},
    {sk::PAUSE, "pause"},
    {sk::EXIT, "exit"},
    {sk::CYCLE, "cycle"},
    {sk::CONTAINS, "contains"}};
  const char *keyword = nullptr;
  for(const auto &entry : keywords)
    if(entry.first == kind)
      keyword = entry.second;
  INVARIANT(keyword != nullptr, "simple statement has a keyword");
  auto stmt = make_stmt(kind);
  fortran_simple_stmtt simple;
  expect_keyword(keyword);
  if(!at_end())
  {
    if(allow_expr)
      simple.expr = parse_expr();
    else if(allow_name)
      simple.name = expect_name();
  }
  expect_end();
  stmt->data = std::move(simple);
  return stmt;
}

// R1140 select-case-stmt
fortran_stmt_ptrt
fortran_parsert::parse_select_case(const std::string &construct_name)
{
  auto stmt = make_stmt(fortran_stmt_kindt::SELECT_CASE);
  fortran_case_stmtt select;
  select.construct_name = construct_name;
  expect_keyword("select case");
  expect('(');
  select.exprs.push_back(parse_expr());
  expect(')');
  expect_end();
  stmt->data = std::move(select);
  return stmt;
}

// R1142 case-stmt
fortran_stmt_ptrt fortran_parsert::parse_case()
{
  auto stmt = make_stmt(fortran_stmt_kindt::CASE);
  fortran_case_stmtt case_stmt;
  expect_keyword("case");
  if(accept_keyword("default"))
    case_stmt.is_default = true;
  else
  {
    expect('(');
    do
    {
      if(peek() == ':')
      {
        auto range = parse_range_rest(nullptr);
        case_stmt.exprs.push_back(std::move(range));
        continue;
      }
      auto value = parse_expr();
      if(peek() == ':')
        case_stmt.exprs.push_back(parse_range_rest(std::move(value)));
      else
        case_stmt.exprs.push_back(std::move(value));
    } while(accept(','));
    expect(')');
  }
  if(auto name = accept_name())
    case_stmt.construct_name = *name;
  expect_end();
  stmt->data = std::move(case_stmt);
  return stmt;
}

// R927 allocate-stmt, R939 deallocate-stmt, R937 nullify-stmt
fortran_stmt_ptrt fortran_parsert::parse_allocation(fortran_stmt_kindt kind)
{
  using sk = fortran_stmt_kindt;
  auto stmt = make_stmt(kind);
  fortran_allocation_stmtt allocation;
  expect_keyword(
    kind == sk::ALLOCATE     ? "allocate"
    : kind == sk::DEALLOCATE ? "deallocate"
                             : "nullify");
  expect('(');
  if(kind == sk::ALLOCATE)
  {
    // [type-spec ::]
    if(!attempt(
         [&]()
         {
           if(!parse_type_spec(allocation.type, true))
           {
             allocation.type.kind = fortran_type_spect::kindt::DERIVED;
             allocation.type.derived_name = expect_name();
           }
           expect("::");
         }))
    {
      allocation.type = fortran_type_spect{};
    }
  }
  do
  {
    if(kind != sk::NULLIFY)
    {
      const std::size_t saved = pos;
      auto keyword = accept_keyword_equals();
      if(keyword.has_value())
      {
        auto option = make_expr(fortran_exprt::kindt::KEYWORD);
        option->location = location_at(saved);
        option->text = *keyword;
        option->operands.push_back(parse_expr());
        allocation.options.push_back(std::move(option));
        continue;
      }
    }
    if(!allocation.options.empty())
      fail("objects must come before options");
    allocation.objects.push_back(parse_designator());
  } while(accept(','));
  expect(')');
  expect_end();
  stmt->data = std::move(allocation);
  return stmt;
}

// R1213 io-control-spec-list, R1205 connect-spec-list, ...
void fortran_parsert::parse_io_control(fortran_io_stmtt &io)
{
  expect('(');
  io.has_control_list = true;
  do
  {
    const std::size_t saved = pos;
    auto keyword = accept_keyword_equals();
    fortran_expr_ptrt value;
    if(peek() == '*' && (peek_at(1) == ',' || peek_at(1) == ')'))
    {
      value = make_expr(fortran_exprt::kindt::STAR);
      ++pos;
    }
    else
      value = parse_expr();
    if(keyword.has_value())
    {
      auto spec = make_expr(fortran_exprt::kindt::KEYWORD);
      spec->location = location_at(saved);
      spec->text = *keyword;
      spec->operands.push_back(std::move(value));
      io.control.push_back(std::move(spec));
    }
    else
      io.control.push_back(std::move(value));
  } while(accept(','));
  expect(')');
}

void fortran_parsert::parse_io_items(fortran_exprst &items)
{
  do
    items.push_back(parse_io_item());
  while(accept(','));
}

fortran_stmt_ptrt fortran_parsert::parse_io(fortran_stmt_kindt kind)
{
  using sk = fortran_stmt_kindt;
  static const std::pair<sk, const char *> keywords[] = {
    {sk::READ, "read"},
    {sk::WRITE, "write"},
    {sk::PRINT, "print"},
    {sk::OPEN, "open"},
    {sk::CLOSE, "close"},
    {sk::INQUIRE, "inquire"},
    {sk::BACKSPACE, "backspace"},
    {sk::ENDFILE, "end file"},
    {sk::REWIND, "rewind"},
    {sk::FLUSH, "flush"},
    {sk::WAIT, "wait"}};
  const char *keyword = nullptr;
  for(const auto &entry : keywords)
    if(entry.first == kind)
      keyword = entry.second;
  INVARIANT(keyword != nullptr, "I/O statement has a keyword");

  auto stmt = make_stmt(kind);
  fortran_io_stmtt io;
  expect_keyword(keyword);

  auto format = [&]() -> fortran_expr_ptrt
  {
    if(peek() == '*')
    {
      auto star = make_expr(fortran_exprt::kindt::STAR);
      ++pos;
      return star;
    }
    return parse_expr();
  };

  if(kind == sk::READ)
  {
    if(peek() == '(')
    {
      parse_io_control(io);
      // extension: a comma after the control list
      if(!at_end())
      {
        accept(',');
        parse_io_items(io.items);
      }
    }
    else
    {
      // R1210 read-stmt: READ format [, input-item-list]
      io.format = format();
      if(accept(','))
        parse_io_items(io.items);
    }
  }
  else if(kind == sk::WRITE)
  {
    parse_io_control(io);
    if(!at_end())
    {
      accept(',');
      parse_io_items(io.items);
    }
  }
  else if(kind == sk::PRINT)
  {
    io.format = format();
    if(accept(','))
      parse_io_items(io.items);
  }
  else if(kind == sk::INQUIRE)
  {
    parse_io_control(io);
    if(!at_end())
      parse_io_items(io.items);
  }
  else if(kind == sk::OPEN || kind == sk::CLOSE || kind == sk::WAIT)
    parse_io_control(io);
  else
  {
    // R1224 file-positioning: `stmt unit` or `stmt (spec-list)`
    if(peek() == '(')
    {
      if(!attempt(
           [&]()
           {
             parse_io_control(io);
             expect_end();
           }))
      {
        io = fortran_io_stmtt{};
        io.format = parse_expr();
      }
    }
    else
      io.format = parse_expr();
  }
  expect_end();
  stmt->data = std::move(io);
  return stmt;
}
