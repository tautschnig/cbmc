/*******************************************************************\

Module: ANSI-C Language Conversion

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

/// \file
/// ANSI-C Language Conversion

#include "unescape_string.h"

#include <util/invariant.h>
#include <util/unicode.h>

#include <cctype>
#include <optional>
#include <type_traits>
#include <utility>

static void append_universal_char(
  unsigned int value,
  std::string &dest)
{
  std::basic_string<char32_t> value_str(1, value);

  // turn into utf-8
  const std::string utf8_value = utf32_native_endian_to_utf8(value_str);

  dest.append(utf8_value);
}

static void
append_universal_char(unsigned int value, std::basic_string<char16_t> &dest)
{
  // UTF-16 encodes a character beyond the Basic Multilingual Plane as a
  // surrogate pair
  if(value >= 0x10000 && value <= 0x10FFFF)
  {
    value -= 0x10000;
    dest.push_back(static_cast<char16_t>(0xD800 + (value >> 10)));
    dest.push_back(static_cast<char16_t>(0xDC00 + (value & 0x3FF)));
  }
  else
    dest.push_back(static_cast<char16_t>(value));
}

static void
append_universal_char(unsigned int value, std::basic_string<char32_t> &dest)
{
  dest.push_back(value);
}

/// Decode the UTF-8 encoded character that starts at \p src[\p i].
/// \param src: the body of a literal
/// \param i: the position of the first byte of the character
/// \return the code point and the number of bytes of its encoding, or an
///   empty optional if the bytes are not a well-formed UTF-8 sequence of two
///   or more bytes
static std::optional<std::pair<char32_t, std::size_t>>
decode_utf8(const std::string &src, std::size_t i)
{
  const unsigned char lead = src[i];
  std::size_t length;
  char32_t code_point;
  if(lead >= 0xC2 && lead <= 0xDF)
  {
    length = 2;
    code_point = lead & 0x1F;
  }
  else if(lead >= 0xE0 && lead <= 0xEF)
  {
    length = 3;
    code_point = lead & 0x0F;
  }
  else if(lead >= 0xF0 && lead <= 0xF4)
  {
    length = 4;
    code_point = lead & 0x07;
  }
  else
    return {};

  if(i + length > src.size())
    return {};

  for(std::size_t k = 1; k < length; ++k)
  {
    const unsigned char byte = src[i + k];
    if((byte & 0xC0) != 0x80)
      return {};
    code_point = (code_point << 6) | (byte & 0x3F);
  }

  // overlong encodings, surrogates, and values beyond U+10FFFF
  if(
    (length == 3 && code_point < 0x800) ||
    (length == 4 && code_point < 0x10000) ||
    (code_point >= 0xD800 && code_point <= 0xDFFF) || code_point > 0x10FFFF)
  {
    return {};
  }

  return {{code_point, length}};
}

template<typename T>
std::basic_string<T> unescape_string_templ(const std::string &src)
{
  std::basic_string<T> dest;

  dest.reserve(src.size()); // about that long, but may be shorter

  for(unsigned i=0; i<src.size(); i++)
  {
    T ch=(unsigned char)src[i];

    if(ch=='\\') // escape?
    {
      // go to next character
      i++;
      INVARIANT(i < src.size(), "backslash can't be last character");

      ch=(unsigned char)src[i];
      switch(ch)
      {
      case '\\': dest.push_back(ch); break;
      case 'n': dest.push_back('\n'); break; /* NL (0x0a) */
      case 't': dest.push_back('\t'); break; /* HT (0x09) */
      case 'v': dest.push_back('\v'); break; /* VT (0x0b) */
      case 'b': dest.push_back('\b'); break; /* BS (0x08) */
      case 'r': dest.push_back('\r'); break; /* CR (0x0d) */
      case 'f': dest.push_back('\f'); break; /* FF (0x0c) */
      case 'a': dest.push_back('\a'); break; /* BEL (0x07) */
      case '"': dest.push_back('"'); break;
      case '\'': dest.push_back('\''); break;

      case 'u': // universal character
      case 'U': // universal character
        i++;

        {
          std::string hex;

          const unsigned digits = (ch == 'u') ? 4u : 8u;
          hex.reserve(digits);

          for(unsigned count=digits;
              count!=0 && i<src.size();
              i++, count--)
            hex+=src[i];

          // go back
          i--;

          unsigned int result=hex_to_unsigned(hex.c_str(), hex.size());

          append_universal_char(result, dest);
        }

        break;

      case 'x': // hex
        i++;

        {
          std::string hex;

          while(i<src.size() && isxdigit(src[i]))
          {
            hex+=src[i];
            i++;
          }

          // go back
          i--;

          ch=hex_to_unsigned(hex.c_str(), hex.size());
        }

        // if T isn't sufficiently wide to hold unsigned values
        // the following might truncate; but then
        // universal characters in non-wide strings don't
        // really work; gcc just issues a warning.
        dest.push_back(ch);
        break;

      default:
        if(isdigit(ch)) // octal
        {
          std::string octal;

          while(i<src.size() && isdigit(src[i]))
          {
            octal+=src[i];
            i++;
          }

          // go back
          i--;

          ch=octal_to_unsigned(octal.c_str(), octal.size());
          dest.push_back(ch);
        }
        else
        {
          // Unknown escape sequence.
          // Both GCC and CL turn \% into %.
          dest.push_back(ch);
        }
      }
    }
    else if constexpr(!std::is_same_v<T, char>)
    {
      // The source is UTF-8 encoded, a character in a wide literal is a
      // single code point. Bytes that are not part of a well-formed UTF-8
      // sequence are taken as they are.
      if(const auto decoded = decode_utf8(src, i))
      {
        append_universal_char(decoded->first, dest);
        i += decoded->second - 1;
      }
      else
        dest.push_back(ch);
    }
    else
      dest.push_back(ch);
  }

  return dest;
}

std::string unescape_string(const std::string &src)
{
  return unescape_string_templ<char>(src);
}

std::basic_string<char32_t> unescape_wide_string(const std::string &src)
{
  return unescape_string_templ<char32_t>(src);
}

std::basic_string<char16_t> unescape_utf16_string(const std::string &src)
{
  return unescape_string_templ<char16_t>(src);
}

unsigned hex_to_unsigned(const char *hex, std::size_t digits)
{
  unsigned value=0;

  for(; digits!=0; digits--, hex++)
  {
    char ch=*hex;

    if(ch==0)
      break;

    value<<=4;

    if(isdigit(ch))
      value|=ch-'0';
    else if(isxdigit(ch))
      value|=10+tolower(ch)-'a';
  }

  return value;
}

unsigned octal_to_unsigned(const char *octal, std::size_t digits)
{
  unsigned value=0;

  for(; digits!=0; digits--, octal++)
  {
    char ch=*octal;

    if(ch==0)
      break;

    value<<=3;

    if(isdigit(ch))
      value|=ch-'0';
  }

  return value;
}
