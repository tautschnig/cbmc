/*******************************************************************\

Module: C Language Conversion

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

/// \file
/// C Language Conversion

#include "convert_character_literal.h"

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/config.h>

#include "unescape_string.h"

#include <climits>

exprt convert_character_literal(
  const std::string &src,
  bool force_integer_type,
  const source_locationt &source_location)
{
  PRECONDITION(src.size() >= 2);

  exprt result;

  if(src[0] == 'u' && src[1] == '8')
  {
    // C23 6.4.4.4: a UTF-8 character constant has type char8_t, which is
    // unsigned char, and its value must be encodable as a single UTF-8
    // code unit.
    PRECONDITION(src.size() >= 5);
    PRECONDITION(src[2] == '\'');
    PRECONDITION(src[src.size() - 1] == '\'');

    // unescape_string yields UTF-8 code units: a multi-byte source
    // character or a universal character name beyond U+007F yields more
    // than one code unit, just like more than one character does.
    const std::string value =
      unescape_string(std::string(src, 3, src.size() - 4));
    // the parser rejects empty character constants
    CHECK_RETURN(!value.empty());

    if(value.size() != 1)
    {
      throw invalid_source_file_exceptiont{
        "UTF-8 character constant must be a single character encodable in a "
        "single code unit",
        source_location};
    }

    result =
      from_integer(static_cast<unsigned char>(value[0]), unsigned_char_type());
  }
  else if(src[0] == 'L' || src[0] == 'u' || src[0] == 'U')
  {
    PRECONDITION(src[1] == '\'');
    PRECONDITION(src[src.size() - 1] == '\'');

    // UTF-16 encode u character constants and, where wchar_t has 16 bits,
    // L ones: a character beyond U+FFFF does not fit a single code unit
    const std::string body{src, 2, src.size() - 3};
    std::basic_string<char32_t> value;
    if(src[0] == 'u' || (src[0] == 'L' && config.ansi_c.wchar_t_width == 16))
    {
      const std::basic_string<char16_t> utf16 = unescape_utf16_string(body);
      value.assign(utf16.begin(), utf16.end());
    }
    else
      value = unescape_wide_string(body);
    // the parser rejects empty character constants
    CHECK_RETURN(!value.empty());

    // C11 6.4.4.4p9: L'x' has type wchar_t, u'x' has type char16_t, and U'x'
    // has type char32_t
    typet type;
    if(src[0] == 'L')
      type = wchar_t_type();
    else if(src[0] == 'u')
      type = char16_t_type();
    else
      type = char32_t_type();

    // C11 6.4.4.4p11: the value of a constant with more than one character
    // (or a character that needs more than one code unit) is
    // implementation-defined. GCC uses the last code unit, Visual Studio the
    // first one; both warn.
    const char32_t character =
      config.ansi_c.mode == configt::ansi_ct::flavourt::VISUAL_STUDIO
        ? value.front()
        : value.back();
    result = from_integer(character, type);
  }
  else
  {
    PRECONDITION(src[0] == '\'');
    PRECONDITION(src[src.size() - 1] == '\'');

    std::string value=
      unescape_string(std::string(src, 1, src.size()-2));
    // the parser rejects empty character constants
    CHECK_RETURN(!value.empty());

    if(value.size() == 1)
    {
      // C11 6.4.4.4p10 and p13: the value is that of a char object holding
      // the byte, e.g., '\xff' is -1 if char is signed and 255 if it is
      // unsigned. Use the target's char, not the host's: value[0] is a
      // host char.
      const constant_exprt char_value =
        from_integer(static_cast<unsigned char>(value[0]), char_type());
      if(force_integer_type)
      {
        result = from_integer(
          numeric_cast_v<mp_integer>(char_value), signed_int_type());
      }
      else
        result = char_value;
    }
    else if(value.size()>=2 && value.size()<=4)
    {
      mp_integer x=0;

      for(unsigned i=0; i<value.size(); i++)
      {
        mp_integer z=(unsigned char)(value[i]);
        z = z << ((value.size() - i - 1) * CHAR_BIT);
        x+=z;
      }

      // always integer, never char!
      result=from_integer(x, signed_int_type());
    }
    else
      throw invalid_source_file_exceptiont{
        "literals with " + std::to_string(value.size()) +
          " characters are not supported",
        source_location};
  }

  result.add_source_location() = source_location;
  return result;
}
