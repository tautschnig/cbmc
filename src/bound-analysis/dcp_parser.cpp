/*******************************************************************\

Module: Textual format for difference constraint programs

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Textual format for difference constraint programs

#include "dcp_parser.h"

#include <util/message.h>

#include <cctype>
#include <istream>
#include <sstream>

namespace
{
struct tokent
{
  enum class kindt
  {
    NAME,
    NUMBER,
    PUNCTUATION
  };

  kindt kind;
  std::string text;
};

bool is_name_start(char c)
{
  return std::isalpha(static_cast<unsigned char>(c)) || c == '_';
}

bool is_name_char(char c)
{
  return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '@' ||
         c == '.';
}

/// Splits one line into tokens.
/// \return false and sets \p error if the line contains an invalid token
bool tokenize(
  const std::string &line,
  std::vector<tokent> &tokens,
  std::string &error)
{
  std::size_t i = 0;
  while(i < line.size())
  {
    const char c = line[i];
    if(c == '#')
      break;
    if(std::isspace(static_cast<unsigned char>(c)))
    {
      ++i;
      continue;
    }

    if(is_name_start(c))
    {
      std::size_t j = i + 1;
      while(j < line.size() && is_name_char(line[j]))
        ++j;
      tokens.push_back({tokent::kindt::NAME, line.substr(i, j - i)});
      i = j;
    }
    else if(c == '[')
    {
      const std::size_t j = line.find(']', i);
      if(j == std::string::npos)
      {
        error = "unterminated '['";
        return false;
      }
      tokens.push_back({tokent::kindt::NAME, line.substr(i, j - i + 1)});
      i = j + 1;
    }
    else if(std::isdigit(static_cast<unsigned char>(c)))
    {
      std::size_t j = i + 1;
      while(j < line.size() &&
            std::isdigit(static_cast<unsigned char>(line[j])))
        ++j;
      tokens.push_back({tokent::kindt::NUMBER, line.substr(i, j - i)});
      i = j;
    }
    else if(line.compare(i, 2, "->") == 0 || line.compare(i, 2, "<=") == 0)
    {
      tokens.push_back({tokent::kindt::PUNCTUATION, line.substr(i, 2)});
      i += 2;
    }
    else if(std::string{":{},'+-"}.find(c) != std::string::npos)
    {
      tokens.push_back({tokent::kindt::PUNCTUATION, std::string(1, c)});
      ++i;
    }
    else
    {
      error = std::string{"unexpected character '"} + c + "'";
      return false;
    }
  }

  return true;
}

/// Parser state for one input.
class dcp_parsert
{
public:
  explicit dcp_parsert(message_handlert &message_handler) : log(message_handler)
  {
  }

  std::optional<dcpt> parse(std::istream &in);

private:
  messaget log;
  dcpt dcp;
  std::size_t line_number = 0;
  std::vector<tokent> tokens;
  std::size_t pos = 0;

  bool error(const std::string &message)
  {
    log.error() << "line " << line_number << ": " << message << messaget::eom;
    return false;
  }

  bool at_end() const
  {
    return pos >= tokens.size();
  }

  bool is_punctuation(const char *text) const
  {
    return !at_end() && tokens[pos].kind == tokent::kindt::PUNCTUATION &&
           tokens[pos].text == text;
  }

  bool expect_punctuation(const char *text)
  {
    if(!is_punctuation(text))
      return error(std::string{"expected '"} + text + "'");
    ++pos;
    return true;
  }

  bool expect_name(std::string &name)
  {
    if(at_end() || tokens[pos].kind != tokent::kindt::NAME)
      return error("expected a name");
    name = tokens[pos++].text;
    return true;
  }

  bool parse_line();
  bool parse_declaration(bool variables);
  bool parse_transition();
  bool parse_constraint(difference_constraintt &constraint);
};

std::optional<dcpt> dcp_parsert::parse(std::istream &in)
{
  std::string line;
  while(std::getline(in, line))
  {
    ++line_number;
    tokens.clear();
    pos = 0;
    std::string tokenize_error;
    if(!tokenize(line, tokens, tokenize_error))
    {
      error(tokenize_error);
      return {};
    }
    if(!tokens.empty() && !parse_line())
      return {};
  }

  return std::move(dcp);
}

bool dcp_parsert::parse_line()
{
  const bool is_transition = tokens.size() >= 2 &&
                             tokens[1].kind == tokent::kindt::PUNCTUATION &&
                             tokens[1].text == ":";
  if(is_transition)
    return parse_transition();

  const std::string &keyword = tokens[0].text;
  ++pos;
  if(keyword == "var" || keyword == "const")
    return parse_declaration(keyword == "var");

  if(keyword == "entry" || keyword == "exit")
  {
    std::string name;
    if(!expect_name(name))
      return false;
    if(!at_end())
      return error("unexpected input after location name");
    const dcp_locationt location = dcp.add_location(name);
    if(keyword == "entry")
      dcp.set_entry(location);
    else
      dcp.set_exit(location);
    return true;
  }

  return error("unknown declaration '" + keyword + "'");
}

bool dcp_parsert::parse_declaration(bool variables)
{
  if(at_end())
    return error("expected at least one name");

  while(!at_end())
  {
    std::string name;
    if(!expect_name(name))
      return false;
    if(dcp.find_atom(name).has_value())
      return error("'" + name + "' is declared twice");
    if(variables)
      dcp.add_variable(name);
    else
      dcp.add_symbolic_constant(name);
  }

  return true;
}

bool dcp_parsert::parse_transition()
{
  std::string name, source, target;
  if(!expect_name(name) || !expect_punctuation(":"))
    return false;
  if(dcp.find_transition(name).has_value())
    return error("transition '" + name + "' is declared twice");
  if(
    !expect_name(source) || !expect_punctuation("->") || !expect_name(target) ||
    !expect_punctuation("{"))
  {
    return false;
  }

  std::vector<difference_constraintt> constraints;
  if(!is_punctuation("}"))
  {
    while(true)
    {
      difference_constraintt constraint;
      if(!parse_constraint(constraint))
        return false;
      constraints.push_back(constraint);
      if(is_punctuation("}"))
        break;
      if(!expect_punctuation(","))
        return false;
    }
  }

  if(!expect_punctuation("}"))
    return false;
  if(!at_end())
    return error("unexpected input after '}'");

  const dcp_locationt s = dcp.add_location(source);
  const dcp_locationt t = dcp.add_location(target);
  dcp.add_transition(name, s, t, std::move(constraints));
  return true;
}

bool dcp_parsert::parse_constraint(difference_constraintt &constraint)
{
  std::string lhs;
  if(!expect_name(lhs))
    return false;
  const auto lhs_atom = dcp.find_atom(lhs);
  if(!lhs_atom.has_value() || !dcp.is_variable(*lhs_atom))
    return error("'" + lhs + "' is not a declared variable");
  if(!expect_punctuation("'") || !expect_punctuation("<="))
    return false;

  constraint.lhs = *lhs_atom;
  constraint.offset = 0;
  constraint.symbolic_offset.reset();

  if(at_end())
    return error("expected an atom");
  if(tokens[pos].kind == tokent::kindt::NUMBER)
    constraint.rhs = dcp.literal(string2integer(tokens[pos].text));
  else if(tokens[pos].kind == tokent::kindt::NAME)
  {
    const auto rhs = dcp.find_atom(tokens[pos].text);
    if(!rhs.has_value())
      return error("'" + tokens[pos].text + "' is not declared");
    constraint.rhs = *rhs;
  }
  else
    return error("expected an atom");
  ++pos;

  while(is_punctuation("+") || is_punctuation("-"))
  {
    const bool plus = tokens[pos].text == "+";
    ++pos;
    if(at_end())
      return error("expected a number or a symbolic constant");
    if(tokens[pos].kind == tokent::kindt::NUMBER)
    {
      const mp_integer value = string2integer(tokens[pos].text);
      constraint.offset += plus ? value : -value;
    }
    else if(tokens[pos].kind == tokent::kindt::NAME)
    {
      const auto increment = dcp.find_atom(tokens[pos].text);
      if(
        !plus || !increment.has_value() ||
        dcp.atom(*increment).kind != dcp_atom_infot::kindt::SYMBOLIC_CONSTANT ||
        constraint.symbolic_offset.has_value())
      {
        return error(
          "a symbolic increment must be a single declared symbolic constant "
          "added with '+'");
      }
      constraint.symbolic_offset = *increment;
    }
    else
      return error("expected a number or a symbolic constant");
    ++pos;
  }

  if(constraint.symbolic_offset.has_value() && constraint.offset != 0)
  {
    return error(
      "a symbolic increment cannot be combined with an integer offset");
  }

  return true;
}
} // namespace

std::optional<dcpt>
parse_dcp(std::istream &in, message_handlert &message_handler)
{
  dcp_parsert parser{message_handler};
  return parser.parse(in);
}

std::optional<dcpt>
parse_dcp(const std::string &text, message_handlert &message_handler)
{
  std::istringstream in{text};
  return parse_dcp(in, message_handler);
}
