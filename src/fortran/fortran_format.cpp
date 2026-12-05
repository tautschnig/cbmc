/*******************************************************************\

Module: Fortran Parser

Author: Kiro

\*******************************************************************/

/// \file
/// Syntax check of format specifications (F2023 13.2-13.3, R1302-R1321),
/// with the extensions Flang 20 accepts (flang/lib/Parser/io-parsers.cpp):
/// edit descriptors without a width (`I`, `F`, `E`, ...), `X` without a
/// count, the `$` and `\` control edit descriptors, and an optional comma
/// before an unlimited format item.

#include "fortran_format.h"

#include <cctype>

namespace
{
class format_checkert
{
public:
  format_checkert(
    const std::string &_text,
    std::size_t _begin,
    const fortran_source_statementt &_statement)
    : text(_text), pos(_begin), statement(_statement)
  {
  }

  /// \return an error message, or an empty string
  std::string check()
  {
    try
    {
      specification();
      skip_blanks();
      if(pos != text.size())
        throw std::string{"unexpected text after the format specification"};
    }
    catch(const std::string &message)
    {
      return message;
    }
    return "";
  }

protected:
  const std::string &text;
  std::size_t pos;
  const fortran_source_statementt &statement;

  void skip_blanks()
  {
    while(pos < text.size() && text[pos] == ' ')
      ++pos;
  }

  char peek()
  {
    skip_blanks();
    return pos < text.size() ? text[pos] : '\0';
  }

  bool accept(char c)
  {
    if(peek() != c)
      return false;
    ++pos;
    return true;
  }

  void expect(char c)
  {
    if(!accept(c))
      throw std::string{"expected '"} + c + "' in format specification";
  }

  bool digits()
  {
    skip_blanks();
    const std::size_t begin = pos;
    while(pos < text.size() &&
          std::isdigit(static_cast<unsigned char>(text[pos])))
      ++pos;
    return pos > begin;
  }

  void expect_digits()
  {
    if(!digits())
      throw std::string{"expected a number in format specification"};
  }

  /// a character string edit descriptor (R1321)
  bool char_string()
  {
    skip_blanks();
    std::size_t end;
    if(statement.is_hollerith_start(pos, end))
    {
      pos = end;
      return true;
    }
    const char quote = pos < text.size() ? text[pos] : '\0';
    if(quote != '\'' && quote != '"')
      return false;
    for(++pos; pos < text.size(); ++pos)
    {
      if(text[pos] == quote)
      {
        if(pos + 1 < text.size() && text[pos + 1] == quote)
        {
          ++pos;
          continue;
        }
        ++pos;
        return true;
      }
    }
    throw std::string{"unterminated character string in format"};
  }

  // R1302 format-specification
  void specification()
  {
    expect('(');
    if(accept(')'))
      return;
    if(peek() != '*')
    {
      items();
      // a comma may only precede an unlimited format item
      const std::size_t saved = pos;
      if(accept(',') && peek() != '*')
        pos = saved;
    }
    if(accept('*'))
    {
      // R1305 unlimited-format-item
      expect('(');
      items();
      expect(')');
    }
    expect(')');
  }

  // R1303 format-items: format-item [[,] format-item]...
  void items()
  {
    item();
    while(true)
    {
      const std::size_t saved = pos;
      const bool comma = accept(',');
      const char c = peek();
      if(c == '*' || c == '\0' || (c == ')' && !comma))
      {
        pos = saved;
        return;
      }
      if(c == ')')
        throw std::string{"missing format item after ','"};
      item();
    }
  }

  // R1304 format-item
  void item()
  {
    if(char_string())
      return;
    const char c = peek();
    if(c == '-' || c == '+')
    {
      // k P with a signed scale factor
      ++pos;
      expect_digits();
      if(!accept_letter('p'))
        throw std::string{"expected P after a scale factor"};
      return;
    }
    const bool repeat = digits();
    if(accept('('))
    {
      items();
      expect(')');
      return;
    }
    if(accept('/') || accept(':'))
      return;
    const char d = peek();
    if(d == '$' || d == '\\')
    {
      ++pos;
      return;
    }
    if(!std::isalpha(static_cast<unsigned char>(d)))
      throw std::string{"expected an edit descriptor"};
    edit_descriptor(repeat);
  }

  bool accept_letter(char c)
  {
    if(peek() != c)
      return false;
    ++pos;
    return true;
  }

  bool next_is(char c)
  {
    std::size_t i = pos + 1;
    while(i < text.size() && text[i] == ' ')
      ++i;
    return i < text.size() && text[i] == c;
  }

  // R1307 data-edit-desc, R1313 control-edit-desc
  void edit_descriptor(bool repeat)
  {
    const char c = peek();
    ++pos;
    switch(c)
    {
    case 'i':
    case 'o':
    case 'z':
      if(digits() && accept('.'))
        expect_digits();
      return;
    case 'b':
      if(!repeat && (accept_letter('n') || accept_letter('z')))
        return; // BN, BZ
      if(digits() && accept('.'))
        expect_digits();
      return;
    case 'f':
      if(digits())
      {
        expect('.');
        expect_digits();
      }
      return;
    case 'd':
      if(!repeat && (accept_letter('c') || accept_letter('p')))
        return; // DC, DP
      if(accept_letter('t'))
      {
        // DT [char-literal-constant] [( v-list )]
        char_string();
        if(accept('('))
        {
          do
          {
            accept('-') || accept('+');
            expect_digits();
          } while(accept(','));
          expect(')');
        }
        return;
      }
      if(digits())
      {
        expect('.');
        expect_digits();
      }
      return;
    case 'e':
      accept_letter('n') || accept_letter('s') || accept_letter('x');
      exponent_form();
      return;
    case 'g':
      if(digits() && accept('.'))
      {
        expect_digits();
        if(accept_letter('e'))
          expect_digits();
      }
      return;
    case 'l':
    case 'a':
      digits();
      return;
    case 'x':
      return; // n X, or X alone (extension)
    case 'p':
      if(!repeat)
        throw std::string{"P needs a scale factor"};
      return;
    case 't':
      accept_letter('l') || accept_letter('r');
      expect_digits();
      return;
    case 's':
      accept_letter('s') || accept_letter('p');
      return;
    case 'r':
      if(
        accept_letter('u') || accept_letter('d') || accept_letter('z') ||
        accept_letter('n') || accept_letter('c') || accept_letter('p'))
      {
        return;
      }
      break;
    default:
      break;
    }
    throw std::string{"unknown edit descriptor '"} + c + "'";
  }

  /// E w . d [E e], after E, EN, ES or EX
  void exponent_form()
  {
    if(!digits())
      return; // without a width (extension)
    expect('.');
    expect_digits();
    if(accept_letter('e'))
      expect_digits();
  }
};
} // namespace

std::string fortran_check_format(
  const std::string &text,
  std::size_t begin,
  const fortran_source_statementt &statement)
{
  format_checkert checker{text, begin, statement};
  return checker.check();
}
