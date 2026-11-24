/*******************************************************************\

Module: Input files named in GNU ld linker scripts

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Input files named in GNU ld linker scripts that are used as libraries

#include "linker_script_inputs.h"

#include <istream>

namespace
{
/// Splits a linker script into tokens: names (file names, keywords and other
/// words), quoted strings, and the punctuation characters `(`, `)`, `{`,
/// `}`, `,` and `;`. Comments (`/* ... */`) are skipped.
class linker_script_tokenizert
{
public:
  /// A linker script used as a library is at most a few hundred bytes;
  /// longer inputs are not taken to be a linker script.
  static constexpr std::size_t max_size = 1 << 20;

  explicit linker_script_tokenizert(std::istream &in)
  {
    std::size_t size = 0;
    char c;
    while(in.get(c))
    {
      // A NUL or other control character means this is not a text file.
      const unsigned char u = static_cast<unsigned char>(c);
      if(
        (u < 0x20 && c != '\t' && c != '\n' && c != '\r' && c != '\f' &&
         c != '\v') ||
        ++size > max_size)
      {
        error = true;
        return;
      }
      text.push_back(c);
    }
  }

  /// Read the next token into \p token.
  /// \return false at the end of the script or on a lexical error (see
  ///   \ref error)
  bool next(std::string &token, bool &quoted)
  {
    quoted = false;
    token.clear();

    if(error)
      return false;

    while(pos < text.size())
    {
      const char c = text[pos];
      if(is_space(c))
        ++pos;
      else if(text.compare(pos, 2, "/*") == 0)
      {
        const std::size_t end = text.find("*/", pos + 2);
        if(end == std::string::npos)
        {
          error = true;
          return false;
        }
        pos = end + 2;
      }
      else
        break;
    }

    if(pos >= text.size())
      return false;

    const char c = text[pos];
    if(is_punctuation(c))
    {
      token = c;
      ++pos;
      return true;
    }

    if(c == '"')
    {
      const std::size_t end = text.find('"', pos + 1);
      if(end == std::string::npos)
      {
        error = true;
        return false;
      }
      token = text.substr(pos + 1, end - pos - 1);
      quoted = true;
      pos = end + 1;
      return true;
    }

    const std::size_t start = pos;
    while(pos < text.size() && !is_space(text[pos]) &&
          !is_punctuation(text[pos]) && text[pos] != '"' &&
          text.compare(pos, 2, "/*") != 0)
    {
      ++pos;
    }
    token = text.substr(start, pos - start);
    return true;
  }

  bool error = false;

private:
  std::string text;
  std::size_t pos = 0;

  static bool is_space(char c)
  {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' ||
           c == '\v';
  }

  static bool is_punctuation(char c)
  {
    return c == '(' || c == ')' || c == '{' || c == '}' || c == ',' || c == ';';
  }
};

/// Parses linker scripts for their `INPUT` and `GROUP` commands.
class linker_script_input_parsert
{
public:
  explicit linker_script_input_parsert(std::istream &in) : tokenizer(in)
  {
  }

  std::optional<std::vector<linker_script_inputt>> operator()()
  {
    bool have_input_command = false;
    std::size_t brace_depth = 0;

    while(next())
    {
      if(!quoted && token == "{")
        ++brace_depth;
      else if(!quoted && token == "}")
      {
        if(brace_depth == 0)
          return {};
        --brace_depth;
      }
      else if(!quoted && token == "(")
      {
        // the arguments of a command that does not name input files, such as
        // OUTPUT_FORMAT(...)
        if(!skip_parenthesised())
          return {};
      }
      else if(
        brace_depth == 0 && !quoted && (token == "INPUT" || token == "GROUP"))
      {
        const bool in_group = token == "GROUP";
        if(!next() || quoted || token != "(" || !parse_list(in_group, false))
          return {};
        have_input_command = true;
      }
    }

    if(tokenizer.error || brace_depth != 0 || !have_input_command)
      return {};

    return std::move(inputs);
  }

private:
  linker_script_tokenizert tokenizer;
  std::string token;
  bool quoted = false;
  std::vector<linker_script_inputt> inputs;

  bool next()
  {
    return tokenizer.next(token, quoted);
  }

  /// Skip to the parenthesis that closes the one just read.
  bool skip_parenthesised()
  {
    std::size_t depth = 1;
    while(next())
    {
      if(!quoted && token == "(")
        ++depth;
      else if(!quoted && token == ")" && --depth == 0)
        return true;
    }
    return false;
  }

  /// Read the file list of `INPUT(...)`, `GROUP(...)` or `AS_NEEDED(...)`
  /// up to and including its closing parenthesis.
  bool parse_list(bool in_group, bool as_needed)
  {
    while(next())
    {
      if(!quoted && token == ")")
        return true;
      else if(!quoted && token == ",")
        continue;
      else if(!quoted && token == "AS_NEEDED")
      {
        if(!next() || quoted || token != "(" || !parse_list(in_group, true))
          return false;
      }
      else if(
        !quoted &&
        (token == "(" || token == "{" || token == "}" || token == ";"))
      {
        return false;
      }
      else
      {
        linker_script_inputt input;
        input.in_group = in_group;
        input.as_needed = as_needed;
        if(!quoted && token.size() > 2 && token.compare(0, 2, "-l") == 0)
        {
          input.is_library = true;
          input.name = token.substr(2);
        }
        else
          input.name = token;
        inputs.push_back(std::move(input));
      }
    }

    return false;
  }
};
} // namespace

std::optional<std::vector<linker_script_inputt>>
parse_linker_script_inputs(std::istream &script)
{
  return linker_script_input_parsert{script}();
}
