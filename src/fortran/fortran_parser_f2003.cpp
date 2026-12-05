/*******************************************************************\

Module: Fortran Parser

Author: Kiro

\*******************************************************************/

/// \file
/// Fortran parser: derived-type definitions (7.5), enumerations (7.6),
/// and the constructs of Fortran 90 and later other than IF, DO and
/// SELECT CASE: WHERE and FORALL (10.2.3, 10.2.4), DO CONCURRENT
/// (11.1.7.2), BLOCK (11.1.4), ASSOCIATE (11.1.3), SELECT TYPE (11.1.11),
/// SELECT RANK (11.1.10) and CRITICAL (11.1.6); and submodules (14.2.3).

#include "fortran_parser_class.h"

#include <util/invariant.h>

// R727 derived-type-stmt
fortran_stmt_ptrt fortran_parsert::parse_type_definition()
{
  auto stmt = make_stmt(fortran_stmt_kindt::DERIVED_TYPE);
  fortran_type_deft def;
  expect_keyword("type");
  if(peek() == '(')
    fail("not a derived-type definition");
  while(accept(','))
  {
    // R728 type-attr-spec
    if(accept_keyword("abstract"))
      def.attributes.push_back("abstract");
    else if(accept_keyword("public"))
      def.attributes.push_back("public");
    else if(accept_keyword("private"))
      def.attributes.push_back("private");
    else if(accept_keyword("bind"))
    {
      expect('(');
      expect_keyword("c");
      expect(')');
      def.attributes.push_back("bind(c)");
    }
    else if(accept_keyword("extends"))
    {
      expect('(');
      def.attributes.push_back("extends(" + expect_name() + ")");
      expect(')');
    }
    else
      fail("expected a type attribute");
  }
  def.has_double_colon = accept("::");
  if(!def.attributes.empty() && !def.has_double_colon)
    fail("expected '::'");
  def.name = expect_name();
  if(accept('('))
  {
    do
      def.parameters.push_back(expect_name());
    while(accept(','));
    expect(')');
  }
  expect_end();
  stmt->data = std::move(def);
  return stmt;
}

/// Check the rules for type parameter definitions (R732, C737: KIND or
/// LEN, scalar, before the components) and procedure components (C761:
/// POINTER) of a derived-type definition.
void fortran_parsert::check_type_body_statement(
  const fortran_stmtt &stmt,
  bool &seen_component)
{
  using kt = fortran_attributet::kindt;
  auto error = [&](const char *message)
  {
    in_type_definition = false;
    throw fortran_syntax_errort{stmt.location, message};
  };
  if(stmt.kind == fortran_stmt_kindt::TYPE_DECLARATION)
  {
    const auto &decl = stmt.get<fortran_type_declt>();
    bool parameter = false;
    for(const auto &a : decl.attributes)
      parameter = parameter || a.kind == kt::KIND || a.kind == kt::LEN;
    if(!parameter)
    {
      // R740 component-array-spec: explicit or deferred shape; R744
      // component coarrays have a deferred coshape
      using dk = fortran_dimensiont::kindt;
      for(const auto &e : decl.entities)
      {
        bool explicit_shape = true, deferred = true;
        for(const auto &d : e.array_spec)
        {
          explicit_shape = explicit_shape && d.kind == dk::EXPLICIT;
          deferred = deferred && d.kind == dk::COLON && !d.lower;
        }
        if(!explicit_shape && !deferred)
          error("a component has an explicit or deferred shape");
        for(const auto &d : e.coarray_spec)
          if(d.kind != dk::COLON || d.lower)
            error("a coarray component has a deferred coshape");
      }
      seen_component = true;
      return;
    }
    if(seen_component)
      error("type parameter definitions must appear before components");
    if(decl.attributes.size() != 1)
      error("a type parameter definition has only KIND or LEN");
    for(const auto &e : decl.entities)
      if(!e.array_spec.empty() || !e.coarray_spec.empty())
        error("a type parameter is a scalar");
    return;
  }
  if(stmt.kind == fortran_stmt_kindt::PROCEDURE_DECLARATION)
  {
    bool pointer = false;
    for(const auto &a : stmt.get<fortran_procedure_stmtt>().attributes)
      pointer = pointer || a.kind == kt::POINTER;
    if(!pointer)
      error("a procedure component needs the POINTER attribute");
    seen_component = true;
  }
}

/// The statements of a derived-type definition (R726) after its TYPE
/// statement, up to and including END TYPE.
void fortran_parsert::parse_type_definition_body(fortran_stmtt &type_stmt)
{
  using sk = fortran_stmt_kindt;
  auto &def = type_stmt.get<fortran_type_deft>();
  bool after_contains = false;
  bool seen_component = false;
  in_type_definition = true;
  while(true)
  {
    if(!next_statement())
    {
      in_type_definition = false;
      throw fortran_syntax_errort{
        type_stmt.location, "derived-type definition lacks END TYPE"};
    }
    fortran_stmt_ptrt result;
    auto try_parse = [&](auto parser)
    { return attempt([&]() { result = parser(); }); };
    auto try_if = [&](const char *prefix, auto parser)
    { return starts_with(prefix) && try_parse(parser); };
    const auto end = [&]() { return parse_end_statement(); };
    const auto private_stmt = [&]()
    {
      auto s = parse_access_statement(sk::PRIVATE);
      if(!s->get<fortran_attribute_stmtt>().entities.empty())
        fail("expected PRIVATE without a list");
      return s;
    };
    const auto sequence = [&]()
    {
      auto s = make_stmt(sk::SEQUENCE);
      expect_keyword("sequence");
      expect_end();
      s->data = fortran_simple_stmtt{};
      return s;
    };
    const auto contains = [&]()
    { return parse_simple(sk::CONTAINS, false, false); };
    const auto component = [&]() { return parse_type_declaration(); };
    const auto procedure_component = [&]()
    { return parse_procedure_declaration(); };
    const auto binding = [&]() { return parse_type_bound_procedure(); };
    const auto generic = [&]() { return parse_generic_binding(); };
    const auto final = [&]()
    { return parse_attribute_statement(sk::FINAL, false); };
    bool parsed = try_if("end", end) || try_if("private", private_stmt);
    if(!parsed && !after_contains)
    {
      parsed = try_if("sequence", sequence) || try_if("contains", contains) ||
               try_if("procedure", procedure_component);
      for(const char *keyword :
          {"integer",
           "real",
           "double",
           "complex",
           "logical",
           "character",
           "byte",
           "unsigned",
           "type",
           "class"})
      {
        parsed = parsed || try_if(keyword, component);
      }
    }
    if(!parsed && after_contains)
    {
      parsed = try_if("procedure", binding) || try_if("generic", generic) ||
               try_if("final", final);
    }
    if(!parsed)
    {
      in_type_definition = false;
      throw fortran_syntax_errort{
        location_at(error_pos),
        error_message.empty() ? "unexpected statement in a type definition"
                              : error_message};
    }
    if(result->kind == sk::END)
    {
      const auto &end_stmt = result->get<fortran_end_stmtt>();
      if(end_stmt.kind != fortran_end_stmtt::kindt::TYPE)
      {
        in_type_definition = false;
        throw fortran_syntax_errort{result->location, "expected END TYPE"};
      }
      if(!end_stmt.name.empty() && end_stmt.name != def.name)
      {
        in_type_definition = false;
        throw fortran_syntax_errort{
          result->location, "END TYPE name does not match"};
      }
      def.end = std::move(result);
      in_type_definition = false;
      return;
    }
    if(result->kind == sk::CONTAINS)
      after_contains = true;
    check_type_body_statement(*result, seen_component);
    def.statements.push_back(std::move(result));
  }
}

// R749 type-bound-procedure-stmt
fortran_stmt_ptrt fortran_parsert::parse_type_bound_procedure()
{
  auto stmt = make_stmt(fortran_stmt_kindt::TYPE_BOUND_PROCEDURE);
  fortran_procedure_stmtt procedure;
  expect_keyword("procedure");
  if(accept('('))
  {
    procedure.interface = expect_name();
    expect(')');
  }
  while(accept(','))
    parse_attribute(procedure.attributes);
  procedure.has_double_colon = accept("::");
  do
  {
    fortran_entityt entity;
    entity.name = expect_name();
    if(accept("=>"))
    {
      auto target = make_expr(fortran_exprt::kindt::NAME);
      target->text = expect_name();
      entity.initializer = std::move(target);
      entity.is_pointer_init = true;
    }
    procedure.entities.push_back(std::move(entity));
  } while(accept(','));
  expect_end();
  stmt->data = std::move(procedure);
  return stmt;
}

// R751 type-bound-generic-stmt
fortran_stmt_ptrt fortran_parsert::parse_generic_binding()
{
  auto stmt = make_stmt(fortran_stmt_kindt::GENERIC);
  fortran_generic_stmtt generic;
  expect_keyword("generic");
  if(accept(','))
  {
    if(accept_keyword("public"))
      generic.access = "public";
    else if(accept_keyword("private"))
      generic.access = "private";
    else
      fail("expected PUBLIC or PRIVATE");
  }
  expect("::");
  generic.generic_spec = parse_generic_spec();
  expect("=>");
  do
    generic.bindings.push_back(expect_name());
  while(accept(','));
  expect_end();
  stmt->data = std::move(generic);
  return stmt;
}

// R759 enum-def-stmt
fortran_stmt_ptrt fortran_parsert::parse_enum()
{
  auto stmt = make_stmt(fortran_stmt_kindt::ENUM);
  fortran_type_deft def;
  expect_keyword("enum");
  expect(',');
  expect_keyword("bind");
  expect('(');
  expect_keyword("c");
  expect(')');
  def.attributes.push_back("bind(c)");
  expect_end();
  stmt->data = std::move(def);
  return stmt;
}

/// The ENUMERATOR statements (R761) of an enumeration and its END ENUM.
void fortran_parsert::parse_enum_body(fortran_stmtt &enum_stmt)
{
  auto &def = enum_stmt.get<fortran_type_deft>();
  while(true)
  {
    if(!next_statement())
      throw fortran_syntax_errort{
        enum_stmt.location, "enumeration lacks END ENUM"};
    fortran_stmt_ptrt result;
    if(attempt(
         [&]()
         {
           result = parse_end_statement();
           if(
             result->get<fortran_end_stmtt>().kind !=
             fortran_end_stmtt::kindt::ENUM)
           {
             fail("expected END ENUM");
           }
         }))
    {
      def.end = std::move(result);
      return;
    }
    auto enumerator = make_stmt(fortran_stmt_kindt::ENUMERATOR);
    fortran_attribute_stmtt list;
    if(!attempt(
         [&]()
         {
           expect_keyword("enumerator");
           accept("::");
           do
           {
             fortran_entityt entity;
             entity.name = expect_name();
             if(peek() == '=' && peek_at(1) != '=')
             {
               ++pos;
               entity.initializer = parse_expr();
             }
             list.entities.push_back(std::move(entity));
           } while(accept(','));
           expect_end();
         }))
    {
      throw fortran_syntax_errort{
        location_at(error_pos),
        error_message.empty() ? "expected ENUMERATOR" : error_message};
    }
    enumerator->data = std::move(list);
    def.statements.push_back(std::move(enumerator));
  }
}

// R1125 concurrent-header, after the keyword
void fortran_parsert::parse_concurrent_header(
  fortran_concurrent_headert &header)
{
  expect('(');
  // [integer-type-spec ::]
  {
    const std::size_t saved = pos;
    if(!attempt(
         [&]()
         {
           if(!parse_type_spec(header.type, true))
             fail("no type-spec");
           expect("::");
         }))
    {
      header.type = fortran_type_spect{};
      pos = saved;
    }
  }
  do
  {
    auto name = accept_keyword_equals();
    if(!name.has_value())
    {
      if(header.controls.empty())
        fail("expected an index name");
      header.mask = parse_expr();
      break;
    }
    fortran_concurrent_headert::controlt control;
    control.name = *name;
    control.lower = parse_expr();
    expect(':');
    control.upper = parse_expr();
    if(accept(':'))
      control.step = parse_expr();
    header.controls.push_back(std::move(control));
  } while(accept(','));
  expect(')');
}

/// R1130 concurrent-locality: `LOCAL(...)`, `LOCAL_INIT(...)`,
/// `SHARED(...)`, `DEFAULT(NONE)`, `REDUCE(op : ...)`
void fortran_parsert::parse_locality(fortran_do_stmtt &loop)
{
  while(!at_end())
  {
    std::string kind;
    if(accept_keyword("local_init"))
      kind = "local_init";
    else if(accept_keyword("local"))
      kind = "local";
    else if(accept_keyword("shared"))
      kind = "shared";
    else if(accept_keyword("default"))
    {
      expect('(');
      expect_keyword("none");
      expect(')');
      loop.locality.emplace_back("default(none)", std::vector<std::string>{});
      continue;
    }
    else if(accept_keyword("reduce"))
    {
      expect('(');
      std::string op;
      while(!at_end() && peek() != ':')
        op.push_back((*text)[pos++]);
      expect(':');
      kind = "reduce(" + op + ")";
      std::vector<std::string> names;
      do
        names.push_back(expect_name());
      while(accept(','));
      expect(')');
      loop.locality.emplace_back(kind, std::move(names));
      continue;
    }
    else
      fail("expected a locality specifier");
    expect('(');
    std::vector<std::string> names;
    do
      names.push_back(expect_name());
    while(accept(','));
    expect(')');
    loop.locality.emplace_back(kind, std::move(names));
  }
}

// R1043 where-construct-stmt, R1041 where-stmt
fortran_stmt_ptrt
fortran_parsert::parse_where(const std::string &construct_name)
{
  auto stmt = make_stmt(fortran_stmt_kindt::WHERE_CONSTRUCT);
  fortran_if_stmtt where;
  where.construct_name = construct_name;
  expect_keyword("where");
  expect('(');
  where.condition = parse_expr();
  expect(')');
  if(!at_end())
  {
    if(!construct_name.empty())
      fail("expected the end of the statement");
    stmt->kind = fortran_stmt_kindt::WHERE;
    skip_blanks();
    const std::size_t action_start = pos;
    where.action = parse_assignment();
    if(where.action->kind != fortran_stmt_kindt::ASSIGNMENT)
      fail("expected an assignment");
    where.action->label.clear();
    where.action->location = location_at(action_start);
  }
  stmt->data = std::move(where);
  return stmt;
}

// R1048 masked-elsewhere-stmt, R1049 elsewhere-stmt
fortran_stmt_ptrt fortran_parsert::parse_elsewhere()
{
  auto stmt = make_stmt(fortran_stmt_kindt::ELSEWHERE);
  fortran_if_stmtt elsewhere;
  expect_keyword("else where");
  if(accept('('))
  {
    elsewhere.condition = parse_expr();
    expect(')');
  }
  if(auto name = accept_name())
    elsewhere.construct_name = *name;
  expect_end();
  stmt->data = std::move(elsewhere);
  return stmt;
}

// R1051 forall-construct-stmt, R1055 forall-stmt
fortran_stmt_ptrt
fortran_parsert::parse_forall(const std::string &construct_name)
{
  auto stmt = make_stmt(fortran_stmt_kindt::FORALL_CONSTRUCT);
  fortran_forall_stmtt forall;
  forall.construct_name = construct_name;
  expect_keyword("forall");
  parse_concurrent_header(forall.header);
  if(!at_end())
  {
    if(!construct_name.empty())
      fail("expected the end of the statement");
    stmt->kind = fortran_stmt_kindt::FORALL;
    skip_blanks();
    const std::size_t action_start = pos;
    forall.action = parse_assignment();
    forall.action->label.clear();
    forall.action->location = location_at(action_start);
  }
  stmt->data = std::move(forall);
  return stmt;
}

/// BLOCK (R1108) and CRITICAL (R1118) statements
fortran_stmt_ptrt fortran_parsert::parse_block(
  fortran_stmt_kindt kind,
  const std::string &construct_name)
{
  auto stmt = make_stmt(kind);
  fortran_simple_stmtt block;
  block.name = construct_name;
  expect_keyword(kind == fortran_stmt_kindt::BLOCK ? "block" : "critical");
  expect_end();
  stmt->data = std::move(block);
  return stmt;
}

// R1103 associate-stmt
fortran_stmt_ptrt
fortran_parsert::parse_associate(const std::string &construct_name)
{
  auto stmt = make_stmt(fortran_stmt_kindt::ASSOCIATE);
  fortran_associate_stmtt associate;
  associate.construct_name = construct_name;
  expect_keyword("associate");
  expect('(');
  do
  {
    std::string name = expect_name();
    expect("=>");
    associate.associations.emplace_back(name, parse_expr());
  } while(accept(','));
  expect(')');
  expect_end();
  stmt->data = std::move(associate);
  return stmt;
}

// R1153 select-type-stmt, R1149 select-rank-stmt
fortran_stmt_ptrt fortran_parsert::parse_select_type(
  fortran_stmt_kindt kind,
  const std::string &construct_name)
{
  auto stmt = make_stmt(kind);
  fortran_associate_stmtt select;
  select.construct_name = construct_name;
  expect_keyword(
    kind == fortran_stmt_kindt::SELECT_TYPE ? "select type" : "select rank");
  expect('(');
  std::string name;
  {
    const std::size_t saved = pos;
    auto candidate = accept_name();
    if(candidate.has_value() && accept("=>"))
      name = *candidate;
    else
      pos = saved;
  }
  select.associations.emplace_back(name, parse_expr());
  expect(')');
  expect_end();
  stmt->data = std::move(select);
  return stmt;
}

// R1154 type-guard-stmt
fortran_stmt_ptrt fortran_parsert::parse_type_guard()
{
  using gk = fortran_type_guard_stmtt::kindt;
  auto stmt = make_stmt(fortran_stmt_kindt::TYPE_GUARD);
  fortran_type_guard_stmtt guard;
  if(accept_keyword("type is"))
  {
    guard.kind = gk::TYPE_IS;
    expect('(');
    if(!parse_type_spec(guard.type, true))
    {
      guard.type.kind = fortran_type_spect::kindt::DERIVED;
      guard.type.derived_name = expect_name();
      if(accept('('))
      {
        guard.type.has_type_parameters = true;
        parse_type_parameter_values(guard.type.type_parameters);
      }
    }
    expect(')');
  }
  else if(accept_keyword("class is"))
  {
    guard.kind = gk::CLASS_IS;
    expect('(');
    guard.type.kind = fortran_type_spect::kindt::DERIVED;
    guard.type.derived_name = expect_name();
    if(accept('('))
    {
      guard.type.has_type_parameters = true;
      parse_type_parameter_values(guard.type.type_parameters);
    }
    expect(')');
  }
  else
  {
    expect_keyword("class default");
    guard.kind = gk::CLASS_DEFAULT;
  }
  if(auto name = accept_name())
    guard.construct_name = *name;
  expect_end();
  stmt->data = std::move(guard);
  return stmt;
}

// R1150 select-rank-case-stmt
fortran_stmt_ptrt fortran_parsert::parse_rank_case()
{
  auto stmt = make_stmt(fortran_stmt_kindt::RANK_CASE);
  fortran_case_stmtt rank;
  expect_keyword("rank");
  if(accept_keyword("default"))
    rank.is_default = true;
  else
  {
    expect('(');
    if(peek() == '*' && peek_next() == ')')
    {
      rank.exprs.push_back(make_expr(fortran_exprt::kindt::STAR));
      ++pos;
    }
    else
      rank.exprs.push_back(parse_expr());
    expect(')');
  }
  if(auto name = accept_name())
    rank.construct_name = *name;
  expect_end();
  stmt->data = std::move(rank);
  return stmt;
}

// R754 type-param-spec-list, after the opening parenthesis
void fortran_parsert::parse_type_parameter_values(fortran_exprst &values)
{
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
    else if(peek() == ':' && (peek_next() == ',' || peek_next() == ')'))
    {
      value = make_expr(fortran_exprt::kindt::STAR);
      value->text = ":";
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
      values.push_back(std::move(spec));
    }
    else
      values.push_back(std::move(value));
  } while(accept(','));
  expect(')');
}
