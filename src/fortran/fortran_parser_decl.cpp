/*******************************************************************\

Module: Fortran Parser

Author: Kiro

\*******************************************************************/

/// \file
/// Fortran parser: program unit statements (clause 11.1, 14, 15.6),
/// declarations and specification statements (clause 8), interfaces
/// (15.4.3) and FORMAT statements (13.2).

#include "fortran_parser_class.h"

#include <util/invariant.h>

#include "fortran_format.h"

#include <cctype>
#include <functional>

static bool is_letter(char c)
{
  return std::isalpha(static_cast<unsigned char>(c)) != 0;
}

static bool is_digit(char c)
{
  return c >= '0' && c <= '9';
}

// R702 type-spec, R703 declaration-type-spec, R704 intrinsic-type-spec,
// with the `*n` size extension
bool fortran_parsert::parse_type_spec(
  fortran_type_spect &type,
  bool allow_selector)
{
  using kt = fortran_type_spect::kindt;
  type = fortran_type_spect{};
  if(accept_keyword("integer"))
    type.kind = kt::INTEGER;
  else if(accept_keyword("real"))
    type.kind = kt::REAL;
  else if(accept_keyword("double precision"))
    type.kind = kt::DOUBLE_PRECISION;
  else if(accept_keyword("double complex"))
    type.kind = kt::DOUBLE_COMPLEX;
  else if(accept_keyword("complex"))
    type.kind = kt::COMPLEX;
  else if(accept_keyword("logical"))
    type.kind = kt::LOGICAL;
  else if(accept_keyword("character"))
    type.kind = kt::CHARACTER;
  else if(accept_keyword("byte"))
    type.kind = kt::BYTE;
  else if(accept_keyword("unsigned"))
    type.kind = kt::UNSIGNED;
  else if(peek_keyword("type") || peek_keyword("class"))
  {
    const bool is_class = accept_keyword("class");
    if(!is_class)
      expect_keyword("type");
    expect('(');
    type.kind = is_class ? kt::CLASS : kt::DERIVED;
    if(accept('*'))
      type.derived_name = "*"; // TYPE(*), CLASS(*)
    else
    {
      type.derived_name = expect_name();
      if(accept('('))
      {
        type.has_type_parameters = true;
        parse_type_parameter_values(type.type_parameters);
      }
    }
    expect(')');
    return true;
  }
  else
    return false;

  if(type.kind == kt::CHARACTER)
  {
    if(peek() == '*' && peek_at(1) != '*')
    {
      ++pos;
      type.char_length = parse_char_length();
      type.star_length = true;
    }
    else if(allow_selector && peek() == '(')
      parse_char_selector(type);
    return true;
  }

  if(peek() == '*' && is_digit(peek_at(1)))
  {
    ++pos;
    const std::size_t begin = pos;
    while(pos < text->size() && is_digit((*text)[pos]))
      ++pos;
    type.star_size = text->substr(begin, pos - begin);
  }
  else if(
    allow_selector && peek() == '(' && type.kind != kt::DOUBLE_PRECISION &&
    type.kind != kt::DOUBLE_COMPLEX)
  {
    parse_kind_selector(type);
  }
  return true;
}

// R706 kind-selector
void fortran_parsert::parse_kind_selector(fortran_type_spect &type)
{
  expect('(');
  const std::size_t saved = pos;
  if(accept_keyword("kind") && peek() == '=' && peek_at(1) != '=')
    ++pos;
  else
    pos = saved;
  type.kind_selector = parse_expr();
  expect(')');
}

// R721 char-selector
void fortran_parsert::parse_char_selector(fortran_type_spect &type)
{
  expect('(');
  auto len_value = [&]() -> fortran_expr_ptrt
  {
    if(peek() == '*' && (peek_next() == ')' || peek_next() == ','))
    {
      auto star = make_expr(fortran_exprt::kindt::STAR);
      ++pos;
      return star;
    }
    if(peek() == ':' && (peek_next() == ')' || peek_next() == ','))
    {
      auto colon = make_expr(fortran_exprt::kindt::STAR);
      colon->text = ":";
      ++pos;
      return colon;
    }
    return parse_expr();
  };
  auto keyword = [&](const char *k)
  {
    const std::size_t saved = pos;
    if(accept_keyword(k) && peek() == '=' && peek_at(1) != '=')
    {
      ++pos;
      return true;
    }
    pos = saved;
    return false;
  };
  for(int i = 0; i < 2; ++i)
  {
    if(keyword("len"))
      type.char_length = len_value();
    else if(keyword("kind"))
      type.kind_selector = parse_expr();
    else if(i == 0)
      type.char_length = len_value();
    else
      type.kind_selector = parse_expr();
    if(!accept(','))
      break;
  }
  expect(')');
}

// R723 char-length: after `*`
fortran_expr_ptrt fortran_parsert::parse_char_length()
{
  skip_blanks();
  if(accept('('))
  {
    fortran_expr_ptrt result;
    if(peek() == '*' && peek_next() == ')')
    {
      result = make_expr(fortran_exprt::kindt::STAR);
      ++pos;
    }
    else if(peek() == ':' && peek_next() == ')')
    {
      result = make_expr(fortran_exprt::kindt::STAR);
      result->text = ":";
      ++pos;
    }
    else
    {
      // keep the parentheses: `*(8)` and `*8` differ syntactically
      result = make_expr(fortran_exprt::kindt::PAREN);
      result->operands.push_back(parse_expr());
    }
    expect(')');
    return result;
  }
  if(!is_digit(peek()))
    fail("expected a length");
  auto result = make_expr(fortran_exprt::kindt::INTEGER_LITERAL);
  const std::size_t begin = pos;
  while(pos < text->size() && is_digit((*text)[pos]))
    ++pos;
  result->text = text->substr(begin, pos - begin);
  return result;
}

// R815 array-spec, after the opening parenthesis, including the
// closing one
fortran_array_spect fortran_parsert::parse_array_spec(bool coarray)
{
  const char close = coarray ? ']' : ')';
  fortran_array_spect result;
  do
  {
    fortran_dimensiont dimension;
    if(accept(".."))
      dimension.kind = fortran_dimensiont::kindt::ASSUMED_RANK;
    else if(peek() == '*' && (peek_next() == close || peek_next() == ','))
    {
      ++pos;
      dimension.kind = fortran_dimensiont::kindt::ASSUMED_SIZE;
    }
    else if(peek() == ':' && (peek_next() == close || peek_next() == ','))
    {
      ++pos;
      dimension.kind = fortran_dimensiont::kindt::COLON;
    }
    else
    {
      auto first = parse_expr();
      if(accept(':'))
      {
        dimension.lower = std::move(first);
        if(peek() == '*' && (peek_next() == close || peek_next() == ','))
        {
          ++pos;
          dimension.kind = fortran_dimensiont::kindt::ASSUMED_SIZE;
        }
        else if(peek() == ',' || peek() == close)
          dimension.kind = fortran_dimensiont::kindt::COLON;
        else
          dimension.upper = parse_expr();
      }
      else
        dimension.upper = std::move(first);
    }
    result.push_back(std::move(dimension));
  } while(accept(','));
  expect(close);

  // R815: explicit shape, possibly with an assumed-size last dimension;
  // assumed or deferred shape; implied shape; or assumed rank
  using dk = fortran_dimensiont::kindt;
  std::size_t explicit_dims = 0, colons = 0, stars = 0, ranks = 0;
  for(const auto &d : result)
  {
    explicit_dims += d.kind == dk::EXPLICIT;
    colons += d.kind == dk::COLON;
    stars += d.kind == dk::ASSUMED_SIZE;
    ranks += d.kind == dk::ASSUMED_RANK;
  }
  const std::size_t n = result.size();
  if(coarray)
  {
    // R811: deferred coshape, or explicit coshape ending in `*`
    const bool deferred = colons == n && !result.front().lower;
    if(
      !deferred &&
      !(explicit_dims == n - 1 && result.back().kind == dk::ASSUMED_SIZE))
    {
      fail("inconsistent coarray specification");
    }
    return result;
  }
  const bool consistent =
    explicit_dims == n || colons == n || stars == n || (ranks == 1 && n == 1) ||
    (explicit_dims == n - 1 && result.back().kind == dk::ASSUMED_SIZE);
  if(!consistent)
    fail("inconsistent array specification");
  return result;
}

// R803 entity-decl
fortran_entityt fortran_parsert::parse_entity(bool allow_init)
{
  fortran_entityt entity;
  entity.name = expect_name();
  if(peek() == '(' && peek_at(1) != '/')
  {
    ++pos;
    entity.array_spec = parse_array_spec(false);
  }
  if(accept('['))
    entity.coarray_spec = parse_array_spec(true);
  if(peek() == '*' && peek_at(1) != '*')
  {
    ++pos;
    entity.char_length = parse_char_length();
  }
  if(!allow_init)
    return entity;
  if(accept("=>"))
  {
    // R806 null-init or initial-data-target
    entity.is_pointer_init = true;
    entity.initializer = parse_designator();
    check_pointer_initialization(*entity.initializer, false);
  }
  else if(peek() == '=' && peek_at(1) != '=')
  {
    ++pos;
    entity.initializer = parse_expr();
  }
  else if(peek() == '/' && peek_at(1) != '/')
  {
    // DEC extension: INTEGER X /1/
    ++pos;
    do
      entity.data_values.push_back(parse_data_value());
    while(accept(','));
    expect('/');
  }
  return entity;
}

/// R806 null-init (`NULL()`) or initial-data-target, or for a procedure
/// pointer (R1517) `NULL()` or a procedure name
void fortran_parsert::check_pointer_initialization(
  const fortran_exprt &target,
  bool procedure)
{
  using kt = fortran_exprt::kindt;
  const bool null_reference = target.kind == kt::PART_REF &&
                              target.operands[0]->kind == kt::NAME &&
                              target.operands[0]->text == "null";
  if(null_reference && target.operands.size() == 1)
    return; // NULL()
  if(null_reference)
    fail("expected NULL() without arguments");
  if(procedure && target.kind != kt::NAME)
    fail("expected NULL() or a procedure name");
}

// R802 attr-spec
void fortran_parsert::parse_attribute(std::vector<fortran_attributet> &attrs)
{
  using kt = fortran_attributet::kindt;
  fortran_attributet attribute;
  static const std::pair<const char *, kt> simple[] = {
    {"allocatable", kt::ALLOCATABLE},
    {"asynchronous", kt::ASYNCHRONOUS},
    {"contiguous", kt::CONTIGUOUS},
    {"external", kt::EXTERNAL},
    {"intrinsic", kt::INTRINSIC},
    {"optional", kt::OPTIONAL},
    {"parameter", kt::PARAMETER},
    {"pointer", kt::POINTER},
    {"private", kt::PRIVATE},
    {"protected", kt::PROTECTED},
    {"public", kt::PUBLIC},
    {"save", kt::SAVE},
    {"target", kt::TARGET},
    {"value", kt::VALUE},
    {"volatile", kt::VOLATILE}};
  for(const auto &entry : simple)
  {
    if(accept_keyword(entry.first))
    {
      attribute.kind = entry.second;
      attrs.push_back(std::move(attribute));
      return;
    }
  }
  if(in_type_definition)
  {
    // R732 type-param-attr-spec, R742 proc-component-attr-spec, R752
    // binding-attr
    static const std::pair<const char *, kt> type_attributes[] = {
      {"kind", kt::KIND},
      {"len", kt::LEN},
      {"nopass", kt::NOPASS},
      {"non_overridable", kt::NON_OVERRIDABLE},
      {"deferred", kt::DEFERRED}};
    for(const auto &entry : type_attributes)
    {
      if(accept_keyword(entry.first))
      {
        attribute.kind = entry.second;
        attrs.push_back(std::move(attribute));
        return;
      }
    }
    if(accept_keyword("pass"))
    {
      attribute.kind = kt::PASS;
      if(accept('('))
      {
        attribute.intent = expect_name();
        expect(')');
      }
      attrs.push_back(std::move(attribute));
      return;
    }
  }
  if(accept_keyword("codimension"))
  {
    attribute.kind = kt::CODIMENSION;
    expect('[');
    attribute.array_spec = parse_array_spec(true);
  }
  else if(accept_keyword("dimension"))
  {
    attribute.kind = kt::DIMENSION;
    expect('(');
    attribute.array_spec = parse_array_spec(false);
  }
  else if(accept_keyword("intent"))
  {
    attribute.kind = kt::INTENT;
    expect('(');
    if(accept_keyword("in out") || accept_keyword("inout"))
      attribute.intent = "inout";
    else if(accept_keyword("in"))
      attribute.intent = "in";
    else if(accept_keyword("out"))
      attribute.intent = "out";
    else
      fail("expected IN, OUT or INOUT");
    expect(')');
  }
  else if(accept_keyword("bind"))
  {
    attribute.kind = kt::BIND;
    expect('(');
    expect_keyword("c");
    if(accept(','))
    {
      expect_keyword("name");
      expect('=');
      attribute.bind_name = parse_expr();
    }
    expect(')');
  }
  else
    fail("expected an attribute");
  attrs.push_back(std::move(attribute));
}

// R801 type-declaration-stmt
fortran_stmt_ptrt fortran_parsert::parse_type_declaration()
{
  auto stmt = make_stmt(fortran_stmt_kindt::TYPE_DECLARATION);
  fortran_type_declt decl;
  if(!parse_type_spec(decl.type, true))
    fail("expected a type");
  if(peek() == ',')
  {
    // `, attr-spec-list ::` or, after CHARACTER*n, the optional comma of
    // FORTRAN 77 (F77 8.4.2)
    const bool with_attributes = attempt(
      [&]()
      {
        while(accept(','))
          parse_attribute(decl.attributes);
        expect("::");
      });
    if(with_attributes)
      decl.has_double_colon = true;
    else
    {
      decl.attributes.clear();
      expect(',');
    }
  }
  if(!decl.has_double_colon && accept("::"))
    decl.has_double_colon = true;
  do
    decl.entities.push_back(parse_entity(true));
  while(accept(','));
  expect_end();
  stmt->data = std::move(decl);
  return stmt;
}

// R1536 dummy-arg-list in parentheses
void fortran_parsert::parse_dummy_list(fortran_unit_stmtt &unit)
{
  if(!accept('('))
    return;
  unit.has_dummy_list = true;
  if(accept(')'))
    return;
  do
  {
    if(accept('*'))
      unit.dummies.push_back("*");
    else
      unit.dummies.push_back(expect_name());
  } while(accept(','));
  expect(')');
}

// R1530 suffix, R1528 language-binding-spec
void fortran_parsert::parse_suffix(fortran_unit_stmtt &unit)
{
  for(int i = 0; i < 2; ++i)
  {
    if(unit.result.empty() && accept_keyword("result"))
    {
      expect('(');
      unit.result = expect_name();
      expect(')');
    }
    else if(!unit.has_bind && accept_keyword("bind"))
    {
      expect('(');
      expect_keyword("c");
      unit.has_bind = true;
      if(accept(','))
      {
        expect_keyword("name");
        expect('=');
        unit.bind_name = parse_expr();
      }
      expect(')');
    }
  }
}

/// PROGRAM, SUBROUTINE, FUNCTION, BLOCK DATA and MODULE statements if
/// `unit_header`, otherwise ENTRY.
fortran_stmt_ptrt fortran_parsert::parse_unit_statement(bool unit_header)
{
  if(!unit_header)
  {
    // R1541 entry-stmt
    auto stmt = make_stmt(fortran_stmt_kindt::ENTRY);
    expect_keyword("entry");
    fortran_unit_stmtt entry;
    entry.name = expect_name();
    parse_dummy_list(entry);
    if(entry.has_dummy_list)
      parse_suffix(entry); // R1541
    expect_end();
    stmt->data = std::move(entry);
    return stmt;
  }

  fortran_stmt_ptrt result;
  // R1526 prefix, R1530 function-stmt, R1535 subroutine-stmt
  if(attempt(
       [&]()
       {
         fortran_unit_stmtt unit;
         bool has_type = false;
         while(true)
         {
           if(accept_keyword("subroutine"))
           {
             if(has_type)
               fail("a subroutine has no type");
             result = make_stmt(fortran_stmt_kindt::SUBROUTINE);
             unit.name = expect_name();
             parse_dummy_list(unit);
             if(unit.has_dummy_list)
               parse_suffix(unit); // R1535
             if(!unit.result.empty())
               fail("a subroutine has no result");
             break;
           }
           if(accept_keyword("function"))
           {
             result = make_stmt(fortran_stmt_kindt::FUNCTION);
             unit.name = expect_name();
             if(peek() != '(')
               fail("expected '('");
             parse_dummy_list(unit);
             parse_suffix(unit);
             break;
           }
           bool matched = false;
           for(const char *spec :
               {"recursive",
                "non_recursive",
                "pure",
                "impure",
                "elemental",
                "module"})
           {
             if(accept_keyword(spec))
             {
               unit.prefix.specifiers.push_back(spec);
               matched = true;
               break;
             }
           }
           if(matched)
             continue;
           if(!has_type && parse_type_spec(unit.prefix.type, true))
           {
             has_type = true;
             unit.prefix.type_index = unit.prefix.specifiers.size();
             continue;
           }
           fail("expected SUBROUTINE or FUNCTION");
         }
         expect_end();
         result->data = std::move(unit);
       }))
  {
    return result;
  }

  if(accept_keyword("module procedure"))
  {
    // R1539 mp-subprogram-stmt
    auto stmt = make_stmt(fortran_stmt_kindt::MODULE_PROCEDURE);
    fortran_unit_stmtt unit;
    unit.name = expect_name();
    expect_end();
    stmt->data = std::move(unit);
    return stmt;
  }
  if(accept_keyword("submodule"))
  {
    // R1417 submodule-stmt
    auto stmt = make_stmt(fortran_stmt_kindt::SUBMODULE);
    fortran_unit_stmtt unit;
    expect('(');
    unit.parent = expect_name();
    if(accept(':'))
      unit.parent += ":" + expect_name();
    expect(')');
    unit.name = expect_name();
    expect_end();
    stmt->data = std::move(unit);
    return stmt;
  }
  if(accept_keyword("program"))
  {
    auto stmt = make_stmt(fortran_stmt_kindt::PROGRAM);
    fortran_unit_stmtt unit;
    unit.name = expect_name();
    expect_end();
    stmt->data = std::move(unit);
    return stmt;
  }
  if(accept_keyword("block data"))
  {
    auto stmt = make_stmt(fortran_stmt_kindt::BLOCK_DATA);
    fortran_unit_stmtt unit;
    if(auto name = accept_name())
      unit.name = *name;
    expect_end();
    stmt->data = std::move(unit);
    return stmt;
  }
  if(peek_keyword("module procedure"))
    fail("not a MODULE statement");
  if(accept_keyword("module"))
  {
    auto stmt = make_stmt(fortran_stmt_kindt::MODULE);
    fortran_unit_stmtt unit;
    unit.name = expect_name();
    expect_end();
    stmt->data = std::move(unit);
    return stmt;
  }
  fail("expected a program unit statement");
}

// END statements (R1103 and others)
fortran_stmt_ptrt fortran_parsert::parse_end_statement()
{
  using kt = fortran_end_stmtt::kindt;
  auto stmt = make_stmt(fortran_stmt_kindt::END);
  fortran_end_stmtt end;
  // the blank between END and the keyword is optional (6.3.2.2)
  static const std::pair<const char *, kt> kinds[] = {
    {"end program", kt::PROGRAM},
    {"end subroutine", kt::SUBROUTINE},
    {"end function", kt::FUNCTION},
    {"end block data", kt::BLOCK_DATA},
    {"end block", kt::BLOCK},
    {"end module", kt::MODULE},
    {"end submodule", kt::SUBMODULE},
    {"end procedure", kt::PROCEDURE},
    {"end associate", kt::ASSOCIATE},
    {"end critical", kt::CRITICAL},
    {"end enum", kt::ENUM},
    {"end interface", kt::INTERFACE},
    {"end if", kt::IF},
    {"end do", kt::DO},
    {"end select", kt::SELECT},
    {"end type", kt::TYPE},
    {"end where", kt::WHERE},
    {"end forall", kt::FORALL}};
  bool matched = false;
  for(const auto &entry : kinds)
  {
    if(accept_keyword(entry.first))
    {
      end.kind = entry.second;
      matched = true;
      break;
    }
  }
  if(!matched)
  {
    expect_keyword("end");
    end.kind = kt::UNIT;
  }
  else if(end.kind == kt::INTERFACE)
  {
    if(!at_end())
      end.name = parse_generic_spec();
  }
  else if(auto name = accept_name())
    end.name = *name;
  expect_end();
  stmt->data = std::move(end);
  return stmt;
}

// R863 implicit-stmt
fortran_stmt_ptrt fortran_parsert::parse_implicit()
{
  auto stmt = make_stmt(fortran_stmt_kindt::IMPLICIT);
  fortran_implicit_stmtt implicit;
  expect_keyword("implicit");
  if(accept_keyword("none"))
  {
    implicit.is_none = true;
    if(accept('('))
    {
      if(!accept(')'))
      {
        do
        {
          if(accept_keyword("type"))
            implicit.none_specs.push_back("type");
          else if(accept_keyword("external"))
            implicit.none_specs.push_back("external");
          else
            fail("expected TYPE or EXTERNAL");
        } while(accept(','));
        expect(')');
      }
    }
    expect_end();
    stmt->data = std::move(implicit);
    return stmt;
  }

  auto letter_specs = [&](fortran_implicit_stmtt::spect &spec)
  {
    expect('(');
    do
    {
      skip_blanks();
      if(pos >= text->size() || !is_letter((*text)[pos]))
        fail("expected a letter");
      const char first = (*text)[pos++];
      if(pos < text->size() && is_letter((*text)[pos]))
        fail("expected a single letter");
      char last = first;
      if(accept('-'))
      {
        skip_blanks();
        if(pos >= text->size() || !is_letter((*text)[pos]))
          fail("expected a letter");
        last = (*text)[pos++];
        if(pos < text->size() && is_letter((*text)[pos]))
          fail("expected a single letter");
      }
      spec.letters.emplace_back(first, last);
    } while(accept(','));
    expect(')');
    const char c = peek();
    if(c != ',' && c != '\0')
      fail("expected ',' or the end of the statement");
  };

  do
  {
    fortran_implicit_stmtt::spect spec;
    // IMPLICIT REAL(8) (A-H) has a kind selector, IMPLICIT REAL (A-H)
    // does not: try with one first
    if(!attempt(
         [&]()
         {
           if(!parse_type_spec(spec.type, true))
             fail("expected a type");
           letter_specs(spec);
         }))
    {
      spec = fortran_implicit_stmtt::spect{};
      if(!parse_type_spec(spec.type, false))
        fail("expected a type");
      letter_specs(spec);
    }
    implicit.specs.push_back(std::move(spec));
  } while(accept(','));
  expect_end();
  stmt->data = std::move(implicit);
  return stmt;
}

// R851 parameter-stmt
fortran_stmt_ptrt fortran_parsert::parse_parameter()
{
  auto stmt = make_stmt(fortran_stmt_kindt::PARAMETER);
  fortran_parameter_stmtt parameter;
  expect_keyword("parameter");
  expect('(');
  do
  {
    std::string name = expect_name();
    expect('=');
    parameter.definitions.emplace_back(name, parse_expr());
  } while(accept(','));
  expect(')');
  expect_end();
  stmt->data = std::move(parameter);
  return stmt;
}

/// Attribute statements: `keyword [::] list` (R813-R836), and EXTERNAL
/// (R1511), INTRINSIC (R1519), SAVE (R856), IMPORT (R867).
fortran_stmt_ptrt
fortran_parsert::parse_attribute_statement(fortran_stmt_kindt kind, bool arrays)
{
  using sk = fortran_stmt_kindt;
  static const std::pair<sk, const char *> keywords[] = {
    {sk::DIMENSION, "dimension"},
    {sk::EXTERNAL, "external"},
    {sk::INTRINSIC, "intrinsic"},
    {sk::SAVE, "save"},
    {sk::ALLOCATABLE, "allocatable"},
    {sk::POINTER, "pointer"},
    {sk::TARGET, "target"},
    {sk::INTENT, "intent"},
    {sk::OPTIONAL, "optional"},
    {sk::VALUE, "value"},
    {sk::VOLATILE, "volatile"},
    {sk::PROTECTED, "protected"},
    {sk::ASYNCHRONOUS, "asynchronous"},
    {sk::CONTIGUOUS, "contiguous"},
    {sk::IMPORT, "import"},
    {sk::FINAL, "final"},
    {sk::CODIMENSION, "codimension"}};
  const char *keyword = nullptr;
  for(const auto &entry : keywords)
    if(entry.first == kind)
      keyword = entry.second;
  INVARIANT(keyword != nullptr, "attribute statement has a keyword");

  auto stmt = make_stmt(kind);
  fortran_attribute_stmtt attributes;
  expect_keyword(keyword);
  if(kind == sk::INTENT)
  {
    expect('(');
    if(accept_keyword("in out") || accept_keyword("inout"))
      attributes.intent = "inout";
    else if(accept_keyword("in"))
      attributes.intent = "in";
    else if(accept_keyword("out"))
      attributes.intent = "out";
    else
      fail("expected IN, OUT or INOUT");
    expect(')');
  }
  const bool double_colon = accept("::");
  if((kind == sk::SAVE || kind == sk::IMPORT) && !double_colon && at_end())
  {
    stmt->data = std::move(attributes);
    return stmt;
  }
  do
  {
    fortran_entityt entity;
    if(kind == sk::SAVE && accept('/'))
    {
      entity.name = expect_name();
      entity.is_common_block = true;
      expect('/');
    }
    else
    {
      entity.name = expect_name();
      if(arrays && peek() == '(')
      {
        ++pos;
        entity.array_spec = parse_array_spec(false);
      }
      else if(kind == sk::DIMENSION)
        fail("expected an array specification");
      if(
        (kind == sk::CODIMENSION || kind == sk::ALLOCATABLE ||
         kind == sk::TARGET) &&
        accept('['))
      {
        entity.coarray_spec = parse_array_spec(true);
      }
      else if(kind == sk::CODIMENSION)
        fail("expected a coarray specification");
    }
    attributes.entities.push_back(std::move(entity));
  } while(accept(','));
  expect_end();
  stmt->data = std::move(attributes);
  return stmt;
}

// R873 common-stmt
fortran_stmt_ptrt fortran_parsert::parse_common()
{
  auto stmt = make_stmt(fortran_stmt_kindt::COMMON);
  fortran_common_stmtt common;
  expect_keyword("common");
  auto block_name = [&](fortran_common_stmtt::blockt &block)
  {
    if(accept("//"))
      return true;
    if(accept('/'))
    {
      block.name = expect_name();
      expect('/');
      return true;
    }
    return false;
  };
  fortran_common_stmtt::blockt block;
  block_name(block);
  while(true)
  {
    fortran_entityt object;
    object.name = expect_name();
    if(peek() == '(')
    {
      ++pos;
      object.array_spec = parse_array_spec(false);
    }
    block.objects.push_back(std::move(object));
    if(accept(','))
    {
      if(peek() != '/')
        continue;
    }
    fortran_common_stmtt::blockt next;
    if(block_name(next))
    {
      common.blocks.push_back(std::move(block));
      block = std::move(next);
      continue;
    }
    break;
  }
  common.blocks.push_back(std::move(block));
  expect_end();
  stmt->data = std::move(common);
  return stmt;
}

// R870 equivalence-stmt
fortran_stmt_ptrt fortran_parsert::parse_equivalence()
{
  auto stmt = make_stmt(fortran_stmt_kindt::EQUIVALENCE);
  fortran_equivalence_stmtt equivalence;
  expect_keyword("equivalence");
  do
  {
    expect('(');
    fortran_exprst set;
    do
      set.push_back(parse_designator());
    while(accept(','));
    expect(')');
    equivalence.sets.push_back(std::move(set));
  } while(accept(','));
  expect_end();
  stmt->data = std::move(equivalence);
  return stmt;
}

// R844 data-stmt-value: [data-stmt-repeat *] data-stmt-constant
fortran_data_valuet fortran_parsert::parse_data_value()
{
  fortran_data_valuet result;
  {
    const std::size_t saved = pos;
    fortran_expr_ptrt candidate;
    const char c = peek();
    std::size_t hollerith_end;
    if(is_digit(c) && !statement->is_hollerith_start(pos, hollerith_end))
    {
      candidate = make_expr(fortran_exprt::kindt::INTEGER_LITERAL);
      const std::size_t begin = pos;
      while(pos < text->size() && is_digit((*text)[pos]))
        ++pos;
      candidate->text = text->substr(begin, pos - begin);
    }
    else if(is_letter(c))
    {
      candidate = make_expr(fortran_exprt::kindt::NAME);
      candidate->text = expect_name();
    }
    if(candidate && peek() == '*' && peek_at(1) != '*')
    {
      ++pos;
      result.repeat = std::move(candidate);
    }
    else
      pos = saved;
  }
  const char c = peek();
  if(c == '+' || c == '-')
  {
    ++pos;
    result.value = make_unary(
      c == '+' ? fortran_unary_opt::PLUS : fortran_unary_opt::MINUS,
      parse_primary());
  }
  else
    result.value = parse_primary();
  return result;
}

// R837 data-stmt
fortran_stmt_ptrt fortran_parsert::parse_data()
{
  auto stmt = make_stmt(fortran_stmt_kindt::DATA);
  fortran_data_stmtt data;
  expect_keyword("data");
  std::function<fortran_expr_ptrt()> data_object = [&]() -> fortran_expr_ptrt
  {
    if(peek() == '(')
      return parse_implied_do(data_object);
    return parse_designator();
  };
  while(true)
  {
    fortran_data_stmtt::sett set;
    do
      set.objects.push_back(data_object());
    while(accept(','));
    expect('/');
    do
      set.values.push_back(parse_data_value());
    while(accept(','));
    expect('/');
    data.sets.push_back(std::move(set));
    if(at_end())
      break;
    accept(',');
  }
  stmt->data = std::move(data);
  return stmt;
}

// R868 namelist-stmt
fortran_stmt_ptrt fortran_parsert::parse_namelist()
{
  auto stmt = make_stmt(fortran_stmt_kindt::NAMELIST);
  fortran_namelist_stmtt namelist;
  expect_keyword("namelist");
  while(true)
  {
    expect('/');
    std::string group = expect_name();
    expect('/');
    std::vector<std::string> names;
    do
    {
      names.push_back(expect_name());
    } while(accept(',') && peek() != '/');
    namelist.groups.emplace_back(group, std::move(names));
    if(at_end())
      break;
  }
  stmt->data = std::move(namelist);
  return stmt;
}

// R1301 format-stmt
fortran_stmt_ptrt fortran_parsert::parse_format()
{
  auto stmt = make_stmt(fortran_stmt_kindt::FORMAT);
  expect_keyword("format");
  skip_blanks();
  if(peek() != '(' || text->back() != ')')
    fail("expected a format specification in parentheses");
  const std::string error = fortran_check_format(*text, pos, *statement);
  if(!error.empty())
    fail(error);
  fortran_format_stmtt format;
  format.specification = text->substr(pos);
  pos = text->size();
  stmt->data = std::move(format);
  return stmt;
}

/// R1508 generic-spec, as lower-case text without blanks
std::string fortran_parsert::parse_generic_spec()
{
  for(const char *keyword : {"operator", "assignment", "read", "write"})
  {
    const std::size_t saved = pos;
    if(accept_keyword(keyword) && accept('('))
    {
      std::string spec = std::string{keyword} + "(";
      while(true)
      {
        skip_blanks();
        if(pos >= text->size())
          fail("expected ')'");
        const char c = (*text)[pos++];
        if(c == ')')
          break;
        spec.push_back(c);
      }
      return spec + ")";
    }
    pos = saved;
  }
  return expect_name();
}

// R1409 use-stmt
fortran_stmt_ptrt fortran_parsert::parse_use()
{
  auto stmt = make_stmt(fortran_stmt_kindt::USE);
  fortran_use_stmtt use;
  expect_keyword("use");
  if(accept(','))
  {
    if(accept_keyword("non_intrinsic"))
      use.nature = "non_intrinsic";
    else if(accept_keyword("intrinsic"))
      use.nature = "intrinsic";
    else
      fail("expected INTRINSIC or NON_INTRINSIC");
    expect("::");
  }
  else
    accept("::");
  use.module = expect_name();
  auto item = [&]()
  {
    std::string first = parse_generic_spec();
    std::string second;
    if(accept("=>"))
      second = parse_generic_spec();
    use.items.emplace_back(first, second);
  };
  if(accept(','))
  {
    const std::size_t saved = pos;
    if(accept_keyword("only") && accept(':'))
    {
      use.only = true;
      if(!at_end())
      {
        do
          item();
        while(accept(','));
      }
    }
    else
    {
      pos = saved;
      do
      {
        item();
        if(use.items.back().second.empty())
          fail("expected '=>'");
      } while(accept(','));
    }
  }
  expect_end();
  stmt->data = std::move(use);
  return stmt;
}

// R1503 interface-stmt
fortran_stmt_ptrt fortran_parsert::parse_interface()
{
  auto stmt = make_stmt(fortran_stmt_kindt::INTERFACE);
  fortran_interface_blockt block;
  if(accept_keyword("abstract interface"))
    block.is_abstract = true;
  else
    expect_keyword("interface");
  if(!at_end())
    block.generic_spec = parse_generic_spec();
  expect_end();
  stmt->data = std::move(block);
  return stmt;
}

// R1512 procedure-declaration-stmt
fortran_stmt_ptrt fortran_parsert::parse_procedure_declaration()
{
  auto stmt = make_stmt(fortran_stmt_kindt::PROCEDURE_DECLARATION);
  fortran_procedure_stmtt procedure;
  expect_keyword("procedure");
  expect('(');
  if(!accept(')'))
  {
    const std::size_t begin = pos;
    int depth = 1;
    while(pos < text->size() && depth > 0)
    {
      const char c = (*text)[pos++];
      if(c == '(')
        ++depth;
      else if(c == ')')
        --depth;
    }
    if(depth != 0)
      fail("expected ')'");
    procedure.interface = text->substr(begin, pos - begin - 1);
  }
  while(accept(','))
  {
    parse_attribute(procedure.attributes);
    // R1514 proc-attr-spec
    using kt = fortran_attributet::kindt;
    const kt kind = procedure.attributes.back().kind;
    const bool allowed =
      in_type_definition
        ? (kind == kt::PUBLIC || kind == kt::PRIVATE || kind == kt::POINTER ||
           kind == kt::PASS || kind == kt::NOPASS)
        : (kind == kt::PUBLIC || kind == kt::PRIVATE || kind == kt::BIND ||
           kind == kt::INTENT || kind == kt::OPTIONAL || kind == kt::POINTER ||
           kind == kt::PROTECTED || kind == kt::SAVE);
    if(!allowed)
      fail("attribute not allowed for a procedure");
  }
  procedure.has_double_colon = accept("::");
  do
  {
    fortran_entityt entity;
    entity.name = expect_name();
    if(accept("=>"))
    {
      // R1517 proc-pointer-init: null-init or a procedure name
      entity.is_pointer_init = true;
      entity.initializer = parse_designator();
      check_pointer_initialization(*entity.initializer, true);
    }
    procedure.entities.push_back(std::move(entity));
  } while(accept(','));
  expect_end();
  stmt->data = std::move(procedure);
  return stmt;
}

// R1506 procedure-stmt, in an interface block
fortran_stmt_ptrt fortran_parsert::parse_procedure_statement()
{
  auto stmt = make_stmt(fortran_stmt_kindt::PROCEDURE);
  fortran_procedure_stmtt procedure;
  procedure.is_module = accept_keyword("module");
  expect_keyword("procedure");
  if(peek() == '(')
    fail("not a procedure statement");
  procedure.has_double_colon = accept("::");
  do
  {
    fortran_entityt entity;
    entity.name = expect_name();
    procedure.entities.push_back(std::move(entity));
  } while(accept(','));
  expect_end();
  stmt->data = std::move(procedure);
  return stmt;
}

// R827 access-stmt
fortran_stmt_ptrt
fortran_parsert::parse_access_statement(fortran_stmt_kindt kind)
{
  auto stmt = make_stmt(kind);
  fortran_attribute_stmtt access;
  expect_keyword(kind == fortran_stmt_kindt::PUBLIC ? "public" : "private");
  const bool double_colon = accept("::");
  if(!double_colon && at_end())
  {
    stmt->data = std::move(access);
    return stmt;
  }
  do
  {
    fortran_entityt entity;
    entity.name = parse_generic_spec();
    access.entities.push_back(std::move(entity));
  } while(accept(','));
  expect_end();
  stmt->data = std::move(access);
  return stmt;
}

// R833 bind-stmt
fortran_stmt_ptrt fortran_parsert::parse_bind_statement()
{
  auto stmt = make_stmt(fortran_stmt_kindt::BIND);
  fortran_attribute_stmtt bind;
  expect_keyword("bind");
  expect('(');
  expect_keyword("c");
  if(accept(','))
  {
    expect_keyword("name");
    expect('=');
    bind.bind_name = parse_expr();
  }
  expect(')');
  accept("::");
  do
  {
    fortran_entityt entity;
    if(accept('/'))
    {
      entity.name = expect_name();
      entity.is_common_block = true;
      expect('/');
    }
    else
      entity.name = expect_name();
    bind.entities.push_back(std::move(entity));
  } while(accept(','));
  expect_end();
  stmt->data = std::move(bind);
  return stmt;
}

/// Cray pointer statement (extension): `POINTER (p, pointee) [, ...]`
fortran_stmt_ptrt fortran_parsert::parse_cray_pointer()
{
  auto stmt = make_stmt(fortran_stmt_kindt::CRAY_POINTER);
  fortran_cray_pointer_stmtt cray;
  expect_keyword("pointer");
  do
  {
    expect('(');
    std::string pointer = expect_name();
    expect(',');
    fortran_entityt pointee;
    pointee.name = expect_name();
    if(accept('('))
      pointee.array_spec = parse_array_spec(false);
    expect(')');
    cray.pairs.emplace_back(pointer, std::move(pointee));
  } while(accept(','));
  expect_end();
  stmt->data = std::move(cray);
  return stmt;
}
