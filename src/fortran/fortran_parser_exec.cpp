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
  {
    stmt->kind = fortran_stmt_kindt::POINTER_ASSIGNMENT;
    const auto &lhs = *assignment.lhs;
    if(lhs.kind == fortran_exprt::kindt::PART_REF)
    {
      // R1033: a bounds-spec-list (lower:) or bounds-remapping-list
      // (lower:upper)
      std::size_t specs = 0, remappings = 0;
      for(std::size_t i = 1; i < lhs.operands.size(); ++i)
      {
        const auto &b = *lhs.operands[i];
        if(
          b.kind != fortran_exprt::kindt::RANGE || !b.operands[0] ||
          b.operands[2])
        {
          fail("expected bounds in a pointer assignment");
        }
        (b.operands[1] ? remappings : specs) += 1;
      }
      if(specs != 0 && remappings != 0)
        fail("expected bounds in a pointer assignment");
    }
  }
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
  static const std::pair<const char *, sk> image_control[] = {
    {"sync", sk::SYNC_ALL},
    {"sync", sk::SYNC_IMAGES},
    {"sync", sk::SYNC_MEMORY},
    {"sync", sk::SYNC_TEAM},
    {"lock", sk::LOCK},
    {"unlock", sk::UNLOCK},
    {"event", sk::EVENT_POST},
    {"event", sk::EVENT_WAIT},
    {"form", sk::FORM_TEAM},
    {"fail", sk::FAIL_IMAGE}};
  for(const auto &entry : image_control)
  {
    const sk kind = entry.second;
    const auto parser = [&]() { return parse_image_control(kind); };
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
    try_parse([&]() { return parse_construct_statement(construct_name); }) ||
    try_if("else", [&]() { return parse_elsewhere(); }) ||
    try_if("else", [&]() { return parse_else(); }) ||
    try_if("go", [&]() { return parse_goto(); }) ||
    try_if("call", [&]() { return parse_call(); }) ||
    try_if("assign", [&]() { return parse_assign(); }) ||
    try_if("case", [&]() { return parse_case(); }))
  {
    return result;
  }
  fail(error_message.empty() ? "unrecognised statement" : error_message);
}

/// The statements that open a construct, which may have a construct
/// name (R1101).
fortran_stmt_ptrt
fortran_parsert::parse_construct_statement(const std::string &name)
{
  using sk = fortran_stmt_kindt;
  fortran_stmt_ptrt result;
  auto try_parse = [&](auto parser)
  { return attempt([&]() { result = parser(); }); };
  auto try_if = [&](const char *prefix, auto parser)
  { return starts_with(prefix) && try_parse(parser); };
  if(
    try_if("if", [&]() { return parse_if(name); }) ||
    try_if("do", [&]() { return parse_do(name); }) ||
    try_if("select", [&]() { return parse_select_case(name); }) ||
    try_if(
      "select", [&]() { return parse_select_type(sk::SELECT_TYPE, name); }) ||
    try_if(
      "select", [&]() { return parse_select_type(sk::SELECT_RANK, name); }) ||
    try_if("where", [&]() { return parse_where(name); }) ||
    try_if("forall", [&]() { return parse_forall(name); }) ||
    try_if("block", [&]() { return parse_block(sk::BLOCK, name); }) ||
    try_if("associate", [&]() { return parse_associate(name); }) ||
    try_if("critical", [&]() { return parse_block(sk::CRITICAL, name); }))
  {
    return result;
  }
  fail(error_message.empty() ? "expected a construct" : error_message);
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
    if(accept_keyword("concurrent") && peek() == '(')
    {
      loop.control = fortran_do_stmtt::controlt::CONCURRENT;
      parse_concurrent_header(loop.concurrent);
      parse_locality(loop);
      expect_end();
      stmt->data = std::move(loop);
      return stmt;
    }
    pos = saved;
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
  const bool stop = kind == sk::STOP || kind == sk::ERROR_STOP;
  if(!at_end() && !(stop && peek() == ','))
  {
    if(allow_expr)
      simple.expr = parse_expr();
    else if(allow_name)
      simple.name = expect_name();
  }
  if(stop && accept(','))
  {
    // R1160 stop-stmt: [, QUIET = scalar-logical-expr]
    expect_keyword("quiet");
    expect('=');
    simple.quiet = parse_expr();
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
             if(accept('('))
             {
               allocation.type.has_type_parameters = true;
               parse_type_parameter_values(allocation.type.type_parameters);
             }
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
        // R928 alloc-opt, R941 dealloc-opt
        const bool variable = *keyword == "stat" || *keyword == "errmsg";
        if(
          !variable && (kind != sk::ALLOCATE ||
                        (*keyword != "source" && *keyword != "mold")))
        {
          fail("specifier " + *keyword + "= is not allowed here");
        }
        auto option = make_expr(fortran_exprt::kindt::KEYWORD);
        option->location = location_at(saved);
        option->text = *keyword;
        option->operands.push_back(
          variable ? parse_designator() : parse_expr());
        allocation.options.push_back(std::move(option));
        continue;
      }
    }
    if(!allocation.options.empty())
      fail("objects must come before options");
    allocation.objects.push_back(parse_designator());
    // R938 pointer-object: a name or a structure component
    const auto object_kind = allocation.objects.back()->kind;
    if(
      kind == sk::NULLIFY && object_kind != fortran_exprt::kindt::NAME &&
      object_kind != fortran_exprt::kindt::COMPONENT)
    {
      fail("expected a pointer name or component");
    }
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
    if(peek() == '*' && (peek_next() == ',' || peek_next() == ')'))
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

namespace
{
/// What the value of an input/output specifier must be.
enum class io_valuet
{
  /// an expression
  EXPR,
  /// a variable (R902), i.e. a designator
  VARIABLE,
  /// a statement label (R611)
  LABEL,
  /// an expression or `*` (R1201, R1215)
  UNIT_OR_FORMAT,
  /// a namelist group name
  NAME
};

struct io_specifiert
{
  const char *keyword;
  io_valuet value;
};

using iv = io_valuet;

// R1213 io-control-spec
const io_specifiert data_transfer_specifiers[] = {
  {"unit", iv::UNIT_OR_FORMAT},
  {"fmt", iv::UNIT_OR_FORMAT},
  {"nml", iv::NAME},
  {"advance", iv::EXPR},
  {"asynchronous", iv::EXPR},
  {"blank", iv::EXPR},
  {"decimal", iv::EXPR},
  {"delim", iv::EXPR},
  {"end", iv::LABEL},
  {"eor", iv::LABEL},
  {"err", iv::LABEL},
  {"id", iv::VARIABLE},
  {"iomsg", iv::VARIABLE},
  {"iostat", iv::VARIABLE},
  {"pad", iv::EXPR},
  {"pos", iv::EXPR},
  {"rec", iv::EXPR},
  {"round", iv::EXPR},
  {"sign", iv::EXPR},
  {"size", iv::VARIABLE}};

// R1205 connect-spec, with the extensions CARRIAGECONTROL=, CONVERT=,
// DISPOSE= and NAME= (for FILE=) that Flang accepts
const io_specifiert open_specifiers[] = {
  {"unit", iv::UNIT_OR_FORMAT}, {"access", iv::EXPR},
  {"action", iv::EXPR},         {"asynchronous", iv::EXPR},
  {"blank", iv::EXPR},          {"decimal", iv::EXPR},
  {"delim", iv::EXPR},          {"encoding", iv::EXPR},
  {"err", iv::LABEL},           {"file", iv::EXPR},
  {"name", iv::EXPR},           {"form", iv::EXPR},
  {"iomsg", iv::VARIABLE},      {"iostat", iv::VARIABLE},
  {"newunit", iv::VARIABLE},    {"pad", iv::EXPR},
  {"position", iv::EXPR},       {"recl", iv::EXPR},
  {"round", iv::EXPR},          {"sign", iv::EXPR},
  {"status", iv::EXPR},         {"carriagecontrol", iv::EXPR},
  {"convert", iv::EXPR},        {"dispose", iv::EXPR}};

// R1209 close-spec
const io_specifiert close_specifiers[] = {
  {"unit", iv::UNIT_OR_FORMAT},
  {"err", iv::LABEL},
  {"iomsg", iv::VARIABLE},
  {"iostat", iv::VARIABLE},
  {"status", iv::EXPR},
  {"dispose", iv::EXPR}};

// R1231 inquire-spec: all but UNIT=, FILE=, ERR= and ID= return values
const io_specifiert inquire_specifiers[] = {
  {"unit", iv::UNIT_OR_FORMAT},
  {"file", iv::EXPR},
  {"err", iv::LABEL},
  {"id", iv::EXPR},
  {"access", iv::VARIABLE},
  {"action", iv::VARIABLE},
  {"asynchronous", iv::VARIABLE},
  {"blank", iv::VARIABLE},
  {"decimal", iv::VARIABLE},
  {"delim", iv::VARIABLE},
  {"direct", iv::VARIABLE},
  {"encoding", iv::VARIABLE},
  {"exist", iv::VARIABLE},
  {"form", iv::VARIABLE},
  {"formatted", iv::VARIABLE},
  {"iomsg", iv::VARIABLE},
  {"iostat", iv::VARIABLE},
  {"name", iv::VARIABLE},
  {"named", iv::VARIABLE},
  {"nextrec", iv::VARIABLE},
  {"number", iv::VARIABLE},
  {"opened", iv::VARIABLE},
  {"pad", iv::VARIABLE},
  {"pending", iv::VARIABLE},
  {"pos", iv::VARIABLE},
  {"position", iv::VARIABLE},
  {"read", iv::VARIABLE},
  {"readwrite", iv::VARIABLE},
  {"recl", iv::VARIABLE},
  {"round", iv::VARIABLE},
  {"sequential", iv::VARIABLE},
  {"sign", iv::VARIABLE},
  {"size", iv::VARIABLE},
  {"stream", iv::VARIABLE},
  {"unformatted", iv::VARIABLE},
  {"write", iv::VARIABLE},
  {"carriagecontrol", iv::VARIABLE},
  {"convert", iv::VARIABLE},
  {"iolength", iv::VARIABLE}};

// R1227 position-spec, R1229 flush-spec
const io_specifiert position_specifiers[] = {
  {"unit", iv::UNIT_OR_FORMAT},
  {"err", iv::LABEL},
  {"iomsg", iv::VARIABLE},
  {"iostat", iv::VARIABLE}};

// R1223 wait-spec
const io_specifiert wait_specifiers[] = {
  {"unit", iv::UNIT_OR_FORMAT},
  {"end", iv::LABEL},
  {"eor", iv::LABEL},
  {"err", iv::LABEL},
  {"id", iv::EXPR},
  {"iomsg", iv::VARIABLE},
  {"iostat", iv::VARIABLE}};

bool is_variable(const fortran_exprt &e)
{
  using kt = fortran_exprt::kindt;
  return e.kind == kt::NAME || e.kind == kt::PART_REF ||
         e.kind == kt::COMPONENT || e.kind == kt::SUBSTRING;
}

bool is_label(const fortran_exprt &e)
{
  return e.kind == fortran_exprt::kindt::INTEGER_LITERAL &&
         e.kind_param.empty() && e.text.size() <= 5;
}
} // namespace

/// Check the specifiers of an input/output statement against the
/// specifier list of its kind and the form their values must have.
void fortran_parsert::check_io_specifiers(
  fortran_stmt_kindt kind,
  const fortran_io_stmtt &io)
{
  using sk = fortran_stmt_kindt;
  const io_specifiert *begin = nullptr, *end = nullptr;
  auto use = [&](const auto &table)
  {
    begin = std::begin(table);
    end = std::end(table);
  };
  const bool data_transfer = kind == sk::READ || kind == sk::WRITE;
  if(data_transfer)
    use(data_transfer_specifiers);
  else if(kind == sk::OPEN)
    use(open_specifiers);
  else if(kind == sk::CLOSE)
    use(close_specifiers);
  else if(kind == sk::INQUIRE)
    use(inquire_specifiers);
  else if(kind == sk::WAIT)
    use(wait_specifiers);
  else
    use(position_specifiers);

  for(std::size_t i = 0; i < io.control.size(); ++i)
  {
    const fortran_exprt &spec = *io.control[i];
    io_valuet value_kind;
    const fortran_exprt *value = &spec;
    if(spec.kind == fortran_exprt::kindt::KEYWORD)
    {
      const io_specifiert *found = nullptr;
      for(const io_specifiert *s = begin; s != end; ++s)
        if(spec.text == s->keyword)
          found = s;
      if(found == nullptr)
        fail("specifier " + spec.text + "= is not allowed here");
      // C1222: no END=, EOR= or SIZE= in a WRITE statement
      if(
        kind == sk::WRITE &&
        (spec.text == "end" || spec.text == "eor" || spec.text == "size"))
      {
        fail("specifier " + spec.text + "= is not allowed in WRITE");
      }
      value_kind = found->value;
      value = spec.operands[0].get();
    }
    else if(i == 0)
      value_kind = io_valuet::UNIT_OR_FORMAT; // the unit
    else if(
      i == 1 && data_transfer &&
      io.control[0]->kind != fortran_exprt::kindt::KEYWORD)
    {
      value_kind = io_valuet::UNIT_OR_FORMAT; // the format or namelist
    }
    else
      fail("expected a keyword specifier");

    const bool star = value->kind == fortran_exprt::kindt::STAR;
    if(star && value_kind != io_valuet::UNIT_OR_FORMAT)
      fail("'*' is not allowed here");
    if(value_kind == io_valuet::VARIABLE && !is_variable(*value))
      fail("expected a variable");
    if(value_kind == io_valuet::LABEL && !is_label(*value))
      fail("expected a statement label");
    if(
      value_kind == io_valuet::NAME &&
      value->kind != fortran_exprt::kindt::NAME)
      fail("expected a namelist group name");
  }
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
  if(io.has_control_list)
    check_io_specifiers(kind, io);
  stmt->data = std::move(io);
  return stmt;
}

/// Image control statements (11.7): SYNC ALL (R1164), SYNC IMAGES (R1166),
/// SYNC MEMORY (R1168), SYNC TEAM (R1169), LOCK and UNLOCK (R1179,
/// R1181), EVENT POST and EVENT WAIT (R1170, R1172), FORM TEAM (R1175)
/// and FAIL IMAGE (R1163)
fortran_stmt_ptrt fortran_parsert::parse_image_control(fortran_stmt_kindt kind)
{
  using sk = fortran_stmt_kindt;
  static const std::pair<sk, const char *> keywords[] = {
    {sk::SYNC_ALL, "sync all"},
    {sk::SYNC_IMAGES, "sync images"},
    {sk::SYNC_MEMORY, "sync memory"},
    {sk::SYNC_TEAM, "sync team"},
    {sk::LOCK, "lock"},
    {sk::UNLOCK, "unlock"},
    {sk::EVENT_POST, "event post"},
    {sk::EVENT_WAIT, "event wait"},
    {sk::FORM_TEAM, "form team"},
    {sk::FAIL_IMAGE, "fail image"}};
  const char *keyword = nullptr;
  for(const auto &entry : keywords)
    if(entry.first == kind)
      keyword = entry.second;
  INVARIANT(keyword != nullptr, "image control statement has a keyword");

  auto stmt = make_stmt(kind);
  fortran_io_stmtt control;
  expect_keyword(keyword);
  const bool optional_list = kind == sk::SYNC_ALL || kind == sk::SYNC_MEMORY;
  if(kind != sk::FAIL_IMAGE)
  {
    if(peek() == '(' && peek_next() == ')' && optional_list)
    {
      pos += 2;
      control.has_control_list = true;
    }
    else if(peek() == '(' || !optional_list)
      parse_io_control(control);
  }
  expect_end();
  stmt->data = std::move(control);
  return stmt;
}
