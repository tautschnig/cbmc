/*******************************************************************\

Module: Fortran Parser

Author: Kiro

\*******************************************************************/

/// \file
/// Fortran parser: expressions (F2023 10.1.2), literal constants (7.4)
/// and designators (9.1).
///
/// Extensions accepted as Flang 20 accepts them
/// (flang/lib/Parser/expr-parsers.cpp), since gfortran and Flang both
/// accept them in legacy code:
/// - a sign after a binary operator: `a*-b` is `a*(-b)`; the signed
///   operand extends over `**` only, so `a*-b**2` is `a*(-(b**2))` and
///   `2**-1*3` is `(2**(-1))*3`, while after `+` or `-` the sign applies
///   to the next mult-operand: `a+-b*c` is `a+((-b)*c)`;
/// - repeated `.NOT.`;
/// - `<>` for `/=`.
///
/// `.XOR.` and the abbreviations `.N.`, `.A.`, `.O.`, `.X.`, `.T.`, `.F.`
/// are parsed as defined operators, as Flang does by default; semantic
/// analysis may give them their extension meanings when no such operator
/// is defined.
/// - `(x, y)` with arbitrary expressions as a complex constructor.

#include "fortran_parser_class.h"

#include <util/invariant.h>

#include <cctype>

static bool is_letter(char c)
{
  return std::isalpha(static_cast<unsigned char>(c)) != 0;
}

static bool is_digit(char c)
{
  return c >= '0' && c <= '9';
}

static bool is_name_char(char c)
{
  return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$';
}

fortran_expr_ptrt fortran_parsert::make_binary(
  fortran_binary_opt op,
  fortran_expr_ptrt lhs,
  fortran_expr_ptrt rhs)
{
  auto result = std::make_unique<fortran_exprt>(fortran_exprt::kindt::BINARY);
  result->location = lhs->location;
  result->binary_op = op;
  result->operands.push_back(std::move(lhs));
  result->operands.push_back(std::move(rhs));
  return result;
}

fortran_expr_ptrt
fortran_parsert::make_unary(fortran_unary_opt op, fortran_expr_ptrt operand)
{
  auto result = make_expr(fortran_exprt::kindt::UNARY);
  result->unary_op = op;
  result->operands.push_back(std::move(operand));
  return result;
}

/// Names of the intrinsic operators and logical literals, which a
/// defined operator cannot have (C1003).
static bool is_intrinsic_dot_name(const std::string &name)
{
  return name == "eq" || name == "ne" || name == "lt" || name == "le" ||
         name == "gt" || name == "ge" || name == "and" || name == "or" ||
         name == "not" || name == "eqv" || name == "neqv" || name == "true" ||
         name == "false";
}

// R1022 expr -> [expr defined-binary-op] level-5-expr
fortran_expr_ptrt fortran_parsert::parse_expr()
{
  auto result = parse_level5();
  while(true)
  {
    auto name = peek_dot_name();
    if(!name.has_value() || is_intrinsic_dot_name(*name))
      break;
    pos += name->size() + 2;
    auto rhs = parse_level5();
    result = make_binary(
      fortran_binary_opt::DEFINED, std::move(result), std::move(rhs));
    result->text = *name;
  }
  return result;
}

// R1017 level-5-expr -> [level-5-expr equiv-op] equiv-operand
fortran_expr_ptrt fortran_parsert::parse_level5()
{
  auto result = parse_equiv_operand();
  while(true)
  {
    auto name = peek_dot_name();
    fortran_binary_opt op;
    if(name == "eqv")
      op = fortran_binary_opt::EQV;
    else if(name == "neqv")
      op = fortran_binary_opt::NEQV;
    else
      break;
    pos += name->size() + 2;
    result = make_binary(op, std::move(result), parse_equiv_operand());
  }
  return result;
}

// R1016 equiv-operand -> [equiv-operand or-op] or-operand
fortran_expr_ptrt fortran_parsert::parse_equiv_operand()
{
  auto result = parse_or_operand();
  while(true)
  {
    auto name = peek_dot_name();
    if(name != "or")
      break;
    pos += name->size() + 2;
    result = make_binary(
      fortran_binary_opt::OR, std::move(result), parse_or_operand());
  }
  return result;
}

// R1015 or-operand -> [or-operand and-op] and-operand
fortran_expr_ptrt fortran_parsert::parse_or_operand()
{
  auto result = parse_and_operand();
  while(true)
  {
    auto name = peek_dot_name();
    if(name != "and")
      break;
    pos += name->size() + 2;
    result = make_binary(
      fortran_binary_opt::AND, std::move(result), parse_and_operand());
  }
  return result;
}

// R1014 and-operand -> [not-op] level-4-expr
fortran_expr_ptrt fortran_parsert::parse_and_operand()
{
  auto name = peek_dot_name();
  if(name == "not")
  {
    auto result = make_expr(fortran_exprt::kindt::UNARY);
    pos += name->size() + 2;
    result->unary_op = fortran_unary_opt::NOT;
    result->operands.push_back(parse_and_operand());
    return result;
  }
  return parse_level4();
}

// R1012 level-4-expr -> [level-3-expr rel-op] level-3-expr
fortran_expr_ptrt fortran_parsert::parse_level4()
{
  auto result = parse_level3();
  std::optional<fortran_binary_opt> op;
  auto name = peek_dot_name();
  if(name.has_value())
  {
    if(*name == "eq")
      op = fortran_binary_opt::EQ;
    else if(*name == "ne")
      op = fortran_binary_opt::NE;
    else if(*name == "lt")
      op = fortran_binary_opt::LT;
    else if(*name == "le")
      op = fortran_binary_opt::LE;
    else if(*name == "gt")
      op = fortran_binary_opt::GT;
    else if(*name == "ge")
      op = fortran_binary_opt::GE;
    if(op.has_value())
      pos += name->size() + 2;
  }
  else
  {
    const char c = peek();
    const char d = peek_at(1);
    if(c == '=' && d == '=')
      op = fortran_binary_opt::EQ, pos += 2;
    else if(c == '/' && d == '=')
      op = fortran_binary_opt::NE, pos += 2;
    else if(c == '<' && d == '>')
      op = fortran_binary_opt::NE, pos += 2;
    else if(c == '<' && d == '=')
      op = fortran_binary_opt::LE, pos += 2;
    else if(c == '>' && d == '=')
      op = fortran_binary_opt::GE, pos += 2;
    else if(c == '<')
      op = fortran_binary_opt::LT, pos += 1;
    else if(c == '>')
      op = fortran_binary_opt::GT, pos += 1;
  }
  if(op.has_value())
    result = make_binary(*op, std::move(result), parse_level3());
  return result;
}

// R1010 level-3-expr -> [level-3-expr concat-op] level-2-expr
fortran_expr_ptrt fortran_parsert::parse_level3()
{
  auto result = parse_level2();
  while(peek() == '/' && peek_at(1) == '/')
  {
    pos += 2;
    result = make_binary(
      fortran_binary_opt::CONCAT, std::move(result), parse_level2());
  }
  return result;
}

// R1006 level-2-expr -> [[level-2-expr] add-op] add-operand
fortran_expr_ptrt fortran_parsert::parse_level2()
{
  fortran_expr_ptrt result;
  const char c = peek();
  if(c == '+' || c == '-')
  {
    auto unary = make_expr(fortran_exprt::kindt::UNARY);
    ++pos;
    unary->unary_op =
      c == '+' ? fortran_unary_opt::PLUS : fortran_unary_opt::MINUS;
    unary->operands.push_back(parse_add_operand());
    result = std::move(unary);
  }
  else
    result = parse_add_operand();
  while(true)
  {
    const char d = peek();
    if(d != '+' && d != '-')
      break;
    ++pos;
    result = make_binary(
      d == '+' ? fortran_binary_opt::ADD : fortran_binary_opt::SUBTRACT,
      std::move(result),
      parse_add_operand());
  }
  return result;
}

// R1005 add-operand -> [add-operand mult-op] mult-operand
fortran_expr_ptrt fortran_parsert::parse_add_operand()
{
  auto result = parse_signed_mult_operand();
  while(true)
  {
    const char c = peek();
    const char d = peek_at(1);
    if(c == '*' && d != '*')
    {
      ++pos;
      result = make_binary(
        fortran_binary_opt::MULTIPLY,
        std::move(result),
        parse_signed_mult_operand());
    }
    else if(c == '/' && d != '/' && d != '=' && d != ')')
    {
      ++pos;
      result = make_binary(
        fortran_binary_opt::DIVIDE,
        std::move(result),
        parse_signed_mult_operand());
    }
    else
      break;
  }
  return result;
}

/// Extension: a mult-operand with a sign (see the file comment).
fortran_expr_ptrt fortran_parsert::parse_signed_mult_operand()
{
  const char c = peek();
  if(c == '+' || c == '-')
  {
    auto unary = make_expr(fortran_exprt::kindt::UNARY);
    ++pos;
    unary->unary_op =
      c == '+' ? fortran_unary_opt::PLUS : fortran_unary_opt::MINUS;
    unary->operands.push_back(parse_mult_operand());
    return unary;
  }
  return parse_mult_operand();
}

// R1004 mult-operand -> level-1-expr [power-op mult-operand]
fortran_expr_ptrt fortran_parsert::parse_mult_operand()
{
  auto result = parse_level1();
  if(peek() == '*' && peek_at(1) == '*')
  {
    pos += 2;
    // right-associative
    result = make_binary(
      fortran_binary_opt::POWER,
      std::move(result),
      parse_signed_mult_operand());
  }
  return result;
}

// R1002 level-1-expr -> [defined-unary-op] primary
fortran_expr_ptrt fortran_parsert::parse_level1()
{
  auto name = peek_dot_name();
  if(name.has_value() && !is_intrinsic_dot_name(*name))
  {
    auto result = make_expr(fortran_exprt::kindt::UNARY);
    pos += name->size() + 2;
    result->unary_op = fortran_unary_opt::DEFINED;
    result->text = *name;
    result->operands.push_back(parse_primary());
    return result;
  }
  return parse_primary();
}

// R1001 primary
fortran_expr_ptrt fortran_parsert::parse_primary()
{
  const char c = peek();
  if(c == '(')
  {
    if(peek_at(1) == '/')
      return parse_array_constructor();
    auto result = make_expr(fortran_exprt::kindt::PAREN);
    ++pos;
    auto inner = parse_expr();
    if(accept(','))
    {
      // a complex literal constant (R718) or, as an extension, a complex
      // constructor
      result->kind = fortran_exprt::kindt::COMPLEX_LITERAL;
      result->operands.push_back(std::move(inner));
      result->operands.push_back(parse_expr());
      expect(')');
      return result;
    }
    expect(')');
    result->operands.push_back(std::move(inner));
    return result;
  }
  if(c == '[')
    return parse_array_constructor();
  if(c == '%')
  {
    if(auto legacy = parse_percent_function())
      return legacy;
  }
  if(auto literal = parse_literal())
  {
    // R909 a substring of a character literal, 'abc'(1:2)
    if(
      literal->kind == fortran_exprt::kindt::CHARACTER_LITERAL && peek() == '(')
    {
      const std::size_t saved = pos;
      fortran_expr_ptrt substring;
      if(attempt(
           [&]()
           {
             ++pos;
             auto range = parse_argument(false);
             if(range->kind != fortran_exprt::kindt::RANGE)
               fail("expected a substring range");
             expect(')');
             substring =
               std::make_unique<fortran_exprt>(fortran_exprt::kindt::SUBSTRING);
             substring->location = literal->location;
             substring->operands.push_back(std::move(literal));
             substring->operands.push_back(std::move(range));
           }))
      {
        return substring;
      }
      pos = saved;
    }
    return literal;
  }
  if(is_letter(c))
    return parse_designator();
  fail("expected an expression");
}

fortran_expr_ptrt fortran_parsert::parse_array_constructor()
{
  auto result = make_expr(fortran_exprt::kindt::ARRAY_CONSTRUCTOR);
  const bool bracket = accept('[');
  if(!bracket)
    expect("(/");
  auto at_close = [&]()
  { return bracket ? peek() == ']' : (peek() == '/' && peek_at(1) == ')'); };
  // [type-spec ::]
  {
    const std::size_t saved = pos;
    fortran_type_spect type;
    bool has_type = false;
    attempt(
      [&]()
      {
        if(!parse_type_spec(type, true))
          expect_name(); // a derived type
        if(!accept("::"))
          fail("no type-spec");
        has_type = true;
      });
    if(has_type)
      result->text = text->substr(saved, pos - saved - 2);
    else
      pos = saved;
  }
  if(at_close() && result->text.empty())
    fail("an empty array constructor needs a type-spec"); // R770
  if(!at_close())
  {
    do
    {
      fortran_expr_ptrt value;
      if(peek() == '(' && peek_at(1) != '/')
      {
        attempt(
          [&]()
          {
            value = parse_implied_do(
              [&]()
              {
                fortran_expr_ptrt item;
                if(
                  peek() == '(' && peek_at(1) != '/' &&
                  attempt(
                    [&]() {
                      item = parse_implied_do([&]() { return parse_expr(); });
                    }))
                {
                  return item;
                }
                return parse_expr();
              });
          });
      }
      if(!value)
        value = parse_expr();
      result->operands.push_back(std::move(value));
    } while(accept(','));
  }
  if(bracket)
    expect(']');
  else
    expect("/)");
  return result;
}

fortran_expr_ptrt fortran_parsert::parse_io_item()
{
  if(peek() == '(' && peek_at(1) != '/')
  {
    fortran_expr_ptrt result;
    if(attempt(
         [&]()
         { result = parse_implied_do([&]() { return parse_io_item(); }); }))
    {
      return result;
    }
  }
  return parse_expr();
}

/// A literal constant (R605), or null if there is none here.
fortran_expr_ptrt fortran_parsert::parse_literal()
{
  const char c = peek();
  std::size_t hollerith_end;
  if(is_digit(c) && statement->is_hollerith_start(pos, hollerith_end))
  {
    auto result = make_expr(fortran_exprt::kindt::HOLLERITH_LITERAL);
    std::size_t h = pos;
    while(is_digit((*text)[h]))
      ++h;
    result->text = text->substr(h + 1, hollerith_end - h - 1);
    pos = hollerith_end;
    return result;
  }
  if(is_digit(c) || (c == '.' && is_digit(peek_at(1))))
    return parse_number();
  if(c == '\'' || c == '"')
    return parse_char_literal("");
  if(c == '.')
  {
    auto name = peek_dot_name();
    if(name == "true" || name == "false")
    {
      auto result = make_expr(fortran_exprt::kindt::LOGICAL_LITERAL);
      pos += name->size() + 2;
      result->text = (*name)[0] == 't' ? "true" : "false";
      if(peek() == '_' && is_name_char(peek_at(1)))
      {
        ++pos;
        const std::size_t begin = pos;
        while(pos < text->size() && is_name_char((*text)[pos]))
          ++pos;
        result->kind_param = text->substr(begin, pos - begin);
      }
      return result;
    }
    return nullptr;
  }
  // BOZ literal constant (R764): B'...', O'...', Z'...', and X'...'
  if(
    (c == 'b' || c == 'o' || c == 'z' || c == 'x') &&
    (peek_at(1) == '\'' || peek_at(1) == '"'))
  {
    auto result = make_expr(fortran_exprt::kindt::BOZ_LITERAL);
    const std::size_t begin = pos;
    const char quote = peek_at(1);
    pos += 2;
    while(pos < text->size() && (*text)[pos] != quote)
      ++pos;
    if(pos >= text->size())
      fail("unterminated BOZ literal");
    ++pos;
    result->text = text->substr(begin, pos - begin);
    return result;
  }
  // kind_'...': a character literal with a kind parameter
  if(is_letter(c))
  {
    std::size_t i = pos;
    while(i < text->size() && is_name_char((*text)[i]))
      ++i;
    if(
      i > pos + 1 && (*text)[i - 1] == '_' && i < text->size() &&
      ((*text)[i] == '\'' || (*text)[i] == '"'))
    {
      const std::string kind = text->substr(pos, i - pos - 1);
      pos = i;
      return parse_char_literal(kind);
    }
  }
  return nullptr;
}

/// An integer (R708) or real (R714) literal constant.
fortran_expr_ptrt fortran_parsert::parse_number()
{
  skip_blanks();
  auto result = make_expr(fortran_exprt::kindt::INTEGER_LITERAL);
  const std::size_t begin = pos;
  while(pos < text->size() && is_digit((*text)[pos]))
    ++pos;
  bool real = false;
  if(pos < text->size() && (*text)[pos] == '.')
  {
    // 1.eq.2 is an integer followed by an operator
    const std::size_t saved = pos;
    auto name = peek_dot_name();
    pos = saved;
    if(!name.has_value() || begin == pos)
    {
      real = true;
      ++pos;
      while(pos < text->size() && is_digit((*text)[pos]))
        ++pos;
    }
  }
  // exponent: E, D or (extension) Q, with an optional sign
  if(pos < text->size())
  {
    const char e = (*text)[pos];
    if(e == 'e' || e == 'd' || e == 'q')
    {
      std::size_t i = pos + 1;
      if(i < text->size() && ((*text)[i] == '+' || (*text)[i] == '-'))
        ++i;
      if(i < text->size() && is_digit((*text)[i]))
      {
        while(i < text->size() && is_digit((*text)[i]))
          ++i;
        pos = i;
        real = true;
      }
    }
  }
  result->text = text->substr(begin, pos - begin);
  if(real)
    result->kind = fortran_exprt::kindt::REAL_LITERAL;
  else if(
    pos < text->size() && (*text)[pos] == 'u' &&
    (pos + 1 >= text->size() || !is_name_char((*text)[pos + 1]) ||
     (*text)[pos + 1] == '_'))
  {
    // 1u, 1u_8: an unsigned literal (extension of gfortran and Flang)
    result->kind = fortran_exprt::kindt::UNSIGNED_LITERAL;
    ++pos;
  }
  if(pos + 1 < text->size() && (*text)[pos] == '_')
  {
    const char next = (*text)[pos + 1];
    if((next == '\'' || next == '"') && !real)
    {
      // 1_'...': a character literal with a kind parameter (R724)
      const std::string kind = text->substr(begin, pos - begin);
      pos += 1;
      return parse_char_literal(kind);
    }
    if(is_name_char(next))
    {
      // a kind parameter (R709)
      std::size_t i = pos + 1;
      while(i < text->size() && is_name_char((*text)[i]))
        ++i;
      result->kind_param = text->substr(pos + 1, i - pos - 1);
      pos = i;
    }
  }
  return result;
}

fortran_expr_ptrt
fortran_parsert::parse_char_literal(const std::string &kind_prefix)
{
  skip_blanks();
  auto result = make_expr(fortran_exprt::kindt::CHARACTER_LITERAL);
  result->kind_param = kind_prefix;
  const char quote = (*text)[pos];
  ++pos;
  while(true)
  {
    if(pos >= text->size())
      fail("unterminated character literal");
    const char c = (*text)[pos++];
    if(c == quote)
    {
      if(pos < text->size() && (*text)[pos] == quote)
      {
        result->text.push_back(quote);
        ++pos;
        continue;
      }
      break;
    }
    result->text.push_back(c);
  }
  return result;
}

fortran_expr_ptrt fortran_parsert::parse_designator()
{
  auto result = make_expr(fortran_exprt::kindt::NAME);
  result->text = expect_name();
  return continue_designator(std::move(result));
}

fortran_expr_ptrt fortran_parsert::continue_designator(fortran_expr_ptrt base)
{
  while(true)
  {
    const char c = peek();
    if(c == '(' && peek_at(1) != '/')
    {
      // after a PART_REF, a second list is a substring range (R908) or,
      // after a type name with type parameters, the component values of
      // a structure constructor (R756), `t(k)(a, b)`
      const bool after_part_ref = base->kind == fortran_exprt::kindt::PART_REF;
      auto ref =
        std::make_unique<fortran_exprt>(fortran_exprt::kindt::PART_REF);
      ref->location = base->location;
      ++pos;
      ref->operands.push_back(std::move(base));
      parse_arguments(ref->operands, false);
      const bool substring =
        after_part_ref && ref->operands.size() == 2 &&
        ref->operands[1]->kind == fortran_exprt::kindt::RANGE;
      if(substring)
        ref->kind = fortran_exprt::kindt::SUBSTRING;
      base = std::move(ref);
      if(after_part_ref)
        break;
    }
    else if(c == '[')
    {
      // R924 image-selector
      auto selector =
        std::make_unique<fortran_exprt>(fortran_exprt::kindt::IMAGE_SELECTOR);
      selector->location = base->location;
      ++pos;
      selector->operands.push_back(std::move(base));
      do
      {
        if(peek() == '*' && (peek_next() == ']' || peek_next() == ','))
        {
          // `[*]` of an allocation (R934)
          selector->operands.push_back(make_expr(fortran_exprt::kindt::STAR));
          ++pos;
          continue;
        }
        auto item = parse_argument(false);
        // R926 image-selector-spec: STAT= is a variable
        if(item->kind == fortran_exprt::kindt::KEYWORD && item->text == "stat")
        {
          const auto k = item->operands[0]->kind;
          if(
            k != fortran_exprt::kindt::NAME &&
            k != fortran_exprt::kindt::PART_REF &&
            k != fortran_exprt::kindt::COMPONENT)
          {
            fail("STAT= needs a variable");
          }
        }
        selector->operands.push_back(std::move(item));
      } while(accept(','));
      expect(']');
      base = std::move(selector);
    }
    else if(c == '%')
    {
      // a function reference has no components (R911, R1520)
      if(
        base->kind == fortran_exprt::kindt::PART_REF &&
        base->operands.size() == 1)
      {
        break;
      }
      const std::size_t saved = pos;
      ++pos;
      auto name = accept_name();
      if(!name.has_value())
      {
        pos = saved;
        break;
      }
      auto component =
        std::make_unique<fortran_exprt>(fortran_exprt::kindt::COMPONENT);
      component->location = base->location;
      component->text = *name;
      component->operands.push_back(std::move(base));
      base = std::move(component);
    }
    else
      break;
  }
  return base;
}

void fortran_parsert::parse_arguments(
  fortran_exprst &arguments,
  bool allow_alt_return)
{
  if(accept(')'))
    return;
  do
    arguments.push_back(parse_argument(allow_alt_return));
  while(accept(','));
  expect(')');
}

// R1523 actual-arg-spec, R920 section-subscript
fortran_expr_ptrt fortran_parsert::parse_argument(bool allow_alt_return)
{
  if(auto legacy = parse_percent_function())
    return legacy;
  if(allow_alt_return && (peek() == '*' || peek() == '&'))
  {
    auto result = make_expr(fortran_exprt::kindt::ALT_RETURN);
    ++pos;
    result->text = expect_label();
    return result;
  }
  {
    const std::size_t saved = pos;
    auto keyword = accept_keyword_equals();
    if(keyword.has_value())
    {
      auto result = make_expr(fortran_exprt::kindt::KEYWORD);
      result->location = location_at(saved);
      result->text = *keyword;
      result->operands.push_back(parse_expr());
      return result;
    }
  }
  if(peek() == ':')
    return parse_range_rest(nullptr);
  auto value = parse_expr();
  if(peek() == ':')
    return parse_range_rest(std::move(value));
  return value;
}

/// `: [upper] [: stride]` after an optional lower bound
fortran_expr_ptrt fortran_parsert::parse_range_rest(fortran_expr_ptrt lower)
{
  auto result = make_expr(fortran_exprt::kindt::RANGE);
  expect(':');
  result->operands.push_back(std::move(lower));
  auto bound = [&]() -> fortran_expr_ptrt
  {
    const char c = peek();
    if(c == ',' || c == ')' || c == ']' || c == ':' || c == '\0')
      return nullptr;
    if(c == '*' && (peek_next() == ']' || peek_next() == ','))
    {
      // the last upper cobound of an allocation, `[1:*]` (R934)
      auto star = make_expr(fortran_exprt::kindt::STAR);
      ++pos;
      return star;
    }
    return parse_expr();
  };
  result->operands.push_back(bound());
  if(accept(':'))
    result->operands.push_back(bound());
  else
    result->operands.push_back(nullptr);
  return result;
}

/// `%VAL(x)`, `%REF(x)` and `%LOC(x)`, legacy extensions that Flang and
/// gfortran accept; a PART_REF whose base name includes the `%`. Null if
/// there is none here.
fortran_expr_ptrt fortran_parsert::parse_percent_function()
{
  if(peek() != '%')
    return nullptr;
  const std::size_t saved = pos;
  ++pos;
  for(const char *name : {"val", "ref", "loc"})
  {
    if(accept_keyword(name) && peek() == '(')
    {
      auto function = make_expr(fortran_exprt::kindt::NAME);
      function->text = std::string{"%"} + name;
      auto ref = make_expr(fortran_exprt::kindt::PART_REF);
      ++pos;
      ref->operands.push_back(std::move(function));
      parse_arguments(ref->operands, false);
      return ref;
    }
  }
  pos = saved;
  return nullptr;
}
