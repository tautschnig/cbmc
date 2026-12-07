/*******************************************************************\

Module: Fortran Source Form

Author: Kiro

\*******************************************************************/

/// \file
/// Source-form processing (F2023 6.3, 6.4).
///
/// Fixed form (6.3.3): columns 1-5 hold a label, a character other than
/// blank or zero in column 6 marks a continuation line, the statement is
/// in columns 7-72 and anything beyond column 72 is ignored. Outside
/// character context, blanks are insignificant (6.3.3.1p2) and are
/// removed here. Lines with C, c, * or ! in column 1, lines whose first
/// non-blank character is ! (not in column 6), and blank lines are
/// comment lines (6.3.3.2). As compilers do, a D in column 1 also marks
/// a comment (a debugging line) and a tab in columns 1-6 ends the label
/// field (a continuation line if the tab is followed by a digit 1-9).
///
/// Free form (6.3.2): ! starts a comment outside character context, &
/// as the last non-blank character continues the statement on the next
/// non-comment line, where a leading & is skipped (6.3.2.4); a label is
/// a leading digit string.
///
/// In both forms ; separates statements.
///
/// Hollerith constants (FORTRAN 66, removed in FORTRAN 77, F77 A2(3),
/// but accepted by compilers) are recognised here because their
/// characters, blanks included, must be kept as written. A digit string
/// followed by H starts one unless it follows a name (`DO 10 H = ...` in
/// fixed form) or a `*` in a statement without a `/` before it
/// (`CHARACTER*2 H`, but `DATA C /N*2H  /`); these are the rules Flang
/// uses (flang/lib/Parser/prescan.cpp). Within parentheses, a letter
/// that directly follows a digit string is a token of its own, so that
/// in `FORMAT(3I9HHOLLERITH)` the 9 starts a Hollerith constant.

#include "fortran_source.h"

#include <util/invariant.h>

#include <algorithm>
#include <cctype>
#include <filesystem>

fortran_source_formt fortran_source_form_from_path(const std::string &path)
{
  const auto dot = path.rfind('.');
  if(dot == std::string::npos)
    return fortran_source_formt::FREE;
  std::string suffix = path.substr(dot + 1);
  std::transform(
    suffix.begin(),
    suffix.end(),
    suffix.begin(),
    [](char c)
    { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
  if(
    suffix == "f" || suffix == "for" || suffix == "ftn" || suffix == "f77" ||
    suffix == "fpp")
  {
    return fortran_source_formt::FIXED;
  }
  return fortran_source_formt::FREE;
}

bool fortran_source_statementt::is_hollerith_start(
  std::size_t offset,
  std::size_t &end) const
{
  for(const auto &span : holleriths)
  {
    if(span.first == offset)
    {
      end = span.second;
      return true;
    }
  }
  return false;
}

source_locationt
fortran_prescan_resultt::location(const fortran_positiont &position) const
{
  source_locationt result;
  if(position.file < files.size())
    result.set_file(files[position.file]);
  if(!working_directory.empty())
    result.set_working_directory(working_directory);
  result.set_line(position.line);
  result.set_column(position.column);
  return result;
}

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
  return is_letter(c) || is_digit(c) || c == '_' || c == '$';
}

static char to_lower(char c)
{
  return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

namespace
{
/// The maximum nesting depth of INCLUDE lines.
const unsigned max_include_depth = 50;

/// Fixed-form statement field: columns 7-72.
const std::size_t fixed_form_last_column = 72;

class prescannert
{
public:
  prescannert(
    fortran_prescan_resultt &_result,
    const fortran_include_loadert &_load_include,
    unsigned _depth)
    : result(_result), load_include(_load_include), depth(_depth)
  {
  }

  void scan(
    const std::string &text,
    const std::string &path,
    fortran_source_formt form);

protected:
  fortran_prescan_resultt &result;
  const fortran_include_loadert &load_include;
  unsigned depth;

  std::uint32_t file_index = 0;
  std::string path;
  fortran_source_formt form = fortran_source_formt::FIXED;

  // the statement being built
  bool in_statement = false;
  fortran_source_statementt current;

  // character context, carried across continuation lines
  enum class contextt
  {
    NONE,
    QUOTE,
    HOLLERITH
  };
  contextt context = contextt::NONE;
  char quote = '\'';
  /// free form: a quote was followed by a continuation `&`; it is the
  /// first of a doubled quote if the next line continues with a quote
  bool quote_maybe_closed = false;
  std::size_t hollerith_left = 0;
  std::size_t hollerith_begin = 0;

  // token state for recognising Hollerith constants
  bool in_name = false;
  bool prevent_hollerith = false;
  bool slash_seen = false;
  int paren_depth = 0;

  // free form: a blank is pending between two tokens
  bool pending_blank = false;

  source_locationt location(std::uint32_t line, std::uint32_t column) const
  {
    return result.location(fortran_positiont{file_index, line, column});
  }

  [[noreturn]] void
  error(std::uint32_t line, std::uint32_t column, const std::string &message)
  {
    throw fortran_source_errort{location(line, column), message};
  }

  void warning(std::uint32_t line, std::uint32_t column, const std::string &m)
  {
    result.warnings.emplace_back(
      fortran_positiont{file_index, line, column}, m);
  }

  void begin_statement(
    const std::string &label,
    std::uint32_t line,
    std::uint32_t column);
  void end_statement();
  void emit(char c, std::uint32_t line, std::uint32_t column);

  /// Cook the characters line[begin, end) of physical line `line_no`,
  /// appending them to the current statement.
  /// \return true if a free-form continuation `&` ended the text
  bool cook(
    const std::string &line,
    std::size_t begin,
    std::size_t end,
    std::uint32_t line_no);

  /// for each line, the file (an index into result.files) and line
  /// number it comes from, after C preprocessor line markers
  std::vector<std::pair<std::uint32_t, std::uint32_t>> origins;
  /// Record the origin of each line; line markers (`# 12 "file"`, `#line
  /// 12`) become empty lines.
  void read_line_markers(std::vector<std::string> &lines);

  void scan_fixed(const std::vector<std::string> &lines);
  void scan_free(const std::vector<std::string> &lines);
  bool try_include(const fortran_source_statementt &);
};
} // namespace

void prescannert::begin_statement(
  const std::string &label,
  std::uint32_t line,
  std::uint32_t column)
{
  end_statement();
  in_statement = true;
  current = fortran_source_statementt{};
  current.label = label;
  current.start = fortran_positiont{file_index, line, column};
  current.form = form;
  context = contextt::NONE;
  quote_maybe_closed = false;
  in_name = false;
  prevent_hollerith = false;
  slash_seen = false;
  paren_depth = 0;
  pending_blank = false;
}

void prescannert::end_statement()
{
  if(!in_statement)
    return;
  in_statement = false;
  if(context == contextt::QUOTE)
  {
    const auto &p = current.start;
    error(p.line, p.column, "unterminated character literal");
  }
  if(context == contextt::HOLLERITH)
  {
    // compilers pad a Hollerith constant cut short by the end of the
    // statement
    const auto &p = current.start;
    warning(p.line, p.column, "Hollerith constant is shorter than its count");
    current.holleriths.emplace_back(hollerith_begin, current.text.size());
    context = contextt::NONE;
  }
  if(current.text.empty())
  {
    if(!current.label.empty())
    {
      const auto &p = current.start;
      error(p.line, p.column, "statement label without a statement");
    }
    return;
  }
  if(try_include(current))
    return;
  result.statements.push_back(std::move(current));
}

void prescannert::emit(char c, std::uint32_t line, std::uint32_t column)
{
  if(pending_blank)
  {
    pending_blank = false;
    if(!current.text.empty())
    {
      current.text.push_back(' ');
      current.positions.push_back(
        fortran_positiont{file_index, line, column > 1 ? column - 1 : column});
    }
  }
  current.text.push_back(c);
  current.positions.push_back(fortran_positiont{file_index, line, column});
}

bool prescannert::cook(
  const std::string &line,
  std::size_t begin,
  std::size_t end,
  std::uint32_t line_no)
{
  const bool fixed = form == fortran_source_formt::FIXED;
  std::size_t i = begin;

  auto column = [](std::size_t index)
  { return static_cast<std::uint32_t>(index + 1); };

  while(i < end)
  {
    const char c = line[i];

    if(context == contextt::QUOTE)
    {
      if(!fixed && c == '&')
      {
        // a & followed only by blanks continues the character context
        std::size_t j = i + 1;
        while(j < end && (line[j] == ' ' || line[j] == '\t'))
          ++j;
        if(j == end)
          return true;
      }
      emit(c, line_no, column(i));
      if(c == quote)
      {
        if(i + 1 < end && line[i + 1] == quote)
        {
          emit(line[i + 1], line_no, column(i + 1));
          i += 2;
          continue;
        }
        if(!fixed && i + 1 < end && line[i + 1] == '&')
        {
          // 'abc'& followed by a line starting with ' is a doubled
          // quote across the continuation, as in gfortran and Flang
          std::size_t j = i + 2;
          while(j < end && (line[j] == ' ' || line[j] == '\t'))
            ++j;
          if(j == end || line[j] == '!')
          {
            quote_maybe_closed = true;
            return true;
          }
        }
        context = contextt::NONE;
        prevent_hollerith = false;
      }
      ++i;
      continue;
    }

    if(context == contextt::HOLLERITH)
    {
      if(!fixed && c == '&')
      {
        std::size_t j = i + 1;
        while(j < end && (line[j] == ' ' || line[j] == '\t'))
          ++j;
        if(j == end)
          return true;
      }
      emit(c, line_no, column(i));
      ++i;
      if(--hollerith_left == 0)
      {
        current.holleriths.emplace_back(hollerith_begin, current.text.size());
        context = contextt::NONE;
        prevent_hollerith = false;
      }
      continue;
    }

    // outside character context
    if(c == ' ' || c == '\t' || c == '\f')
    {
      if(!fixed)
      {
        pending_blank = true;
        in_name = false;
      }
      ++i;
      continue;
    }

    if(c == '!')
      return false; // comment to the end of the line

    if(!fixed && c == '&')
    {
      std::size_t j = i + 1;
      while(j < end && (line[j] == ' ' || line[j] == '\t'))
        ++j;
      if(j == end || line[j] == '!')
        return true;
    }

    if(c == ';')
    {
      // statement separator: the rest of the line is a new statement
      end_statement();
      std::size_t j = i + 1;
      while(j < end && (line[j] == ' ' || line[j] == '\t'))
        ++j;
      begin_statement("", line_no, column(j));
      i = j;
      continue;
    }

    if(c == '\'' || c == '"')
    {
      emit(c, line_no, column(i));
      context = contextt::QUOTE;
      quote = c;
      in_name = false;
      ++i;
      continue;
    }

    if(is_letter(c) || (in_name && is_name_char(c)))
    {
      emit(to_lower(c), line_no, column(i));
      in_name = true;
      prevent_hollerith = true;
      ++i;
      continue;
    }

    if(is_digit(c))
    {
      // a digit string, possibly the count of a Hollerith constant
      if(pending_blank)
      {
        pending_blank = false;
        if(!current.text.empty())
        {
          current.text.push_back(' ');
          current.positions.push_back(
            fortran_positiont{file_index, line_no, column(i)});
        }
      }
      std::size_t n = 0;
      const std::size_t digits_begin = current.text.size();
      bool counting = true;
      while(i < end)
      {
        if(is_digit(line[i]))
        {
          if(counting)
          {
            n = n * 10 + static_cast<std::size_t>(line[i] - '0');
            if(n > 100000)
              counting = false;
          }
          emit(line[i], line_no, column(i));
          ++i;
        }
        else if(fixed && (line[i] == ' ' || line[i] == '\t'))
          ++i;
        else
          break;
      }
      if(
        i < end && (line[i] == 'h' || line[i] == 'H') && counting && n > 0 &&
        !prevent_hollerith)
      {
        emit('h', line_no, column(i));
        ++i;
        context = contextt::HOLLERITH;
        hollerith_left = n;
        hollerith_begin = digits_begin;
        in_name = false;
        continue;
      }
      if(i < end && is_letter(line[i]) && paren_depth > 0 && !prevent_hollerith)
      {
        const char e = to_lower(line[i]);
        // an exponent (1E5, 1D0, 1Q0) or kind is part of the number;
        // anything else is a letter on its own, as in FORMAT(3I9H...)
        std::size_t j = i + 1;
        while(fixed && j < end && line[j] == ' ')
          ++j;
        const bool exponent =
          (e == 'e' || e == 'd' || e == 'q') && j < end &&
          (is_digit(line[j]) || ((line[j] == '+' || line[j] == '-') &&
                                 j + 1 < end && is_digit(line[j + 1])));
        if(!exponent)
        {
          emit(e, line_no, column(i));
          ++i;
          in_name = false;
          prevent_hollerith = false;
          continue;
        }
      }
      in_name = false;
      prevent_hollerith = false;
      continue;
    }

    // punctuation
    in_name = false;
    if(c == '*')
    {
      emit(c, line_no, column(i));
      ++i;
      if(i < end && line[i] == '*')
      {
        emit('*', line_no, column(i));
        ++i;
        prevent_hollerith = false;
      }
      else
        prevent_hollerith = !slash_seen;
      continue;
    }
    if(c == '(')
      ++paren_depth;
    else if(c == ')' && paren_depth > 0)
      --paren_depth;
    else if(c == '/')
      slash_seen = true;
    prevent_hollerith = false;
    emit(c, line_no, column(i));
    ++i;
  }

  if(fixed && context != contextt::NONE)
  {
    // a character context continued on the next line includes the
    // blanks up to column 72
    for(std::size_t col = std::max(end, begin); col < fixed_form_last_column;
        ++col)
    {
      emit(' ', line_no, column(col));
      if(context == contextt::HOLLERITH && --hollerith_left == 0)
      {
        current.holleriths.emplace_back(hollerith_begin, current.text.size());
        context = contextt::NONE;
        prevent_hollerith = false;
        break;
      }
    }
  }
  return false;
}

static std::vector<std::string> split_lines(const std::string &text)
{
  std::vector<std::string> lines;
  std::size_t begin = 0;
  while(begin <= text.size())
  {
    std::size_t end = text.find('\n', begin);
    if(end == std::string::npos)
    {
      if(begin < text.size())
        lines.push_back(text.substr(begin));
      break;
    }
    std::size_t line_end = end;
    if(line_end > begin && text[line_end - 1] == '\r')
      --line_end;
    lines.push_back(text.substr(begin, line_end - begin));
    begin = end + 1;
  }
  return lines;
}

void prescannert::read_line_markers(std::vector<std::string> &lines)
{
  origins.resize(lines.size());
  std::uint32_t file = file_index;
  std::uint32_t next_line = 1;
  for(std::size_t index = 0; index < lines.size(); ++index)
  {
    std::string &line = lines[index];
    std::size_t i = 1;
    if(line.empty() || line[0] != '#')
    {
      origins[index] = {file, next_line++};
      continue;
    }
    while(i < line.size() && (line[i] == ' ' || line[i] == '\t'))
      ++i;
    if(line.compare(i, 4, "line") == 0)
    {
      i += 4;
      while(i < line.size() && (line[i] == ' ' || line[i] == '\t'))
        ++i;
    }
    if(i >= line.size() || !is_digit(line[i]))
    {
      origins[index] = {file, next_line++}; // another directive
      continue;
    }
    std::uint32_t number = 0;
    while(i < line.size() && is_digit(line[i]))
      number = number * 10 + static_cast<std::uint32_t>(line[i++] - '0');
    while(i < line.size() && (line[i] == ' ' || line[i] == '\t'))
      ++i;
    if(i < line.size() && line[i] == '"')
    {
      const std::size_t end = line.find('"', i + 1);
      const std::string name = line.substr(i + 1, end - i - 1);
      const auto found =
        std::find(result.files.begin(), result.files.end(), name);
      file = static_cast<std::uint32_t>(found - result.files.begin());
      if(found == result.files.end())
        result.files.push_back(name);
    }
    origins[index] = {file, 0};
    next_line = number;
    line.clear();
  }
}

void prescannert::scan_fixed(const std::vector<std::string> &lines)
{
  for(std::size_t index = 0; index < lines.size(); ++index)
  {
    const std::string &line = lines[index];
    file_index = origins[index].first;
    const auto line_no = origins[index].second;

    if(line.empty())
      continue;
    const char first = line[0];
    if(
      first == 'c' || first == 'C' || first == '*' || first == '!' ||
      first == 'd' || first == 'D')
      continue;
    if(first == '#')
      error(line_no, 1, "preprocessor directive in a file not preprocessed");

    // label field and continuation mark; a tab ends the label field
    std::string label;
    bool continuation = false;
    std::size_t text_begin = 6;
    bool blank_label_field = true;
    for(std::size_t col = 0; col < 6 && col < line.size(); ++col)
    {
      const char c = line[col];
      if(c == '\t')
      {
        text_begin = col + 1;
        if(
          text_begin < line.size() && line[text_begin] >= '1' &&
          line[text_begin] <= '9')
        {
          continuation = true;
          ++text_begin;
        }
        break;
      }
      if(col == 5)
      {
        continuation = c != ' ' && c != '0';
        break;
      }
      if(c == ' ')
        continue;
      if(c == '!')
      {
        // the line is a comment unless it has a label or continuation
        label.clear();
        blank_label_field = false;
        text_begin = std::string::npos;
        break;
      }
      if(!is_digit(c))
        error(
          line_no,
          static_cast<std::uint32_t>(col + 1),
          std::string{"invalid character '"} + c + "' in label field");
      label.push_back(c);
      blank_label_field = false;
    }
    if(text_begin == std::string::npos)
      continue; // comment line

    const std::size_t text_end = std::min(line.size(), fixed_form_last_column);
    const std::size_t begin = std::min(text_begin, text_end);

    // a line with only blanks and comments in columns 7-72 is a comment
    // line (but not if it continues a character context)
    if(context == contextt::NONE || !continuation)
    {
      std::size_t j = begin;
      while(j < text_end && (line[j] == ' ' || line[j] == '\t'))
        ++j;
      if((j == text_end || line[j] == '!') && blank_label_field)
        continue;
    }

    if(continuation)
    {
      if(!in_statement)
        error(line_no, 6, "continuation line without an initial line");
      if(!label.empty())
        warning(line_no, 1, "label on a continuation line is ignored");
      cook(line, begin, text_end, line_no);
    }
    else
    {
      // strip leading zeros of the label
      while(label.size() > 1 && label[0] == '0')
        label.erase(0, 1);
      if(label == "0")
        error(line_no, 1, "statement label must not be zero");
      begin_statement(
        label, line_no, static_cast<std::uint32_t>(text_begin + 1));
      cook(line, begin, text_end, line_no);
    }
  }
  end_statement();
}

void prescannert::scan_free(const std::vector<std::string> &lines)
{
  bool continued = false;
  for(std::size_t index = 0; index < lines.size(); ++index)
  {
    const std::string &line = lines[index];
    file_index = origins[index].first;
    const auto line_no = origins[index].second;

    std::size_t i = 0;
    while(i < line.size() && (line[i] == ' ' || line[i] == '\t'))
      ++i;

    if(!continued || context == contextt::NONE || quote_maybe_closed)
    {
      // comment lines and blank lines
      if(i == line.size() || line[i] == '!')
        continue;
    }
    if(!continued && i < line.size() && line[i] == '#' && i == 0)
      error(line_no, 1, "preprocessor directive in a file not preprocessed");

    if(continued && quote_maybe_closed)
    {
      quote_maybe_closed = false;
      std::size_t j = i;
      if(j < line.size() && line[j] == '&')
        ++j;
      if(j < line.size() && line[j] == quote)
      {
        emit(quote, line_no, static_cast<std::uint32_t>(j + 1));
        i = j + 1;
        continued = cook(line, i, line.size(), line_no);
        if(!continued)
          end_statement();
        continue;
      }
      context = contextt::NONE;
      prevent_hollerith = false;
    }
    if(continued)
    {
      if(i < line.size() && line[i] == '&')
        ++i;
      else if(context == contextt::NONE)
        pending_blank = true; // the lines are separate tokens
      // else: a character context continued without the & that 6.3.2.4
      // requires; like Flang, continue at the first non-blank character
    }
    else
    {
      std::string label;
      std::size_t j = i;
      while(j < line.size() && is_digit(line[j]) && j - i < 6)
        ++j;
      if(
        j > i && (j == line.size() || line[j] == ' ' || line[j] == '\t' ||
                  line[j] == ';'))
      {
        label = line.substr(i, j - i);
        while(label.size() > 1 && label[0] == '0')
          label.erase(0, 1);
        if(label == "0")
          error(line_no, static_cast<std::uint32_t>(i + 1), "label is zero");
        i = j;
        while(i < line.size() && (line[i] == ' ' || line[i] == '\t'))
          ++i;
      }
      begin_statement(label, line_no, static_cast<std::uint32_t>(i + 1));
    }
    continued = cook(line, i, line.size(), line_no);
    if(!continued)
      end_statement();
  }
  end_statement();
}

bool prescannert::try_include(const fortran_source_statementt &statement)
{
  // INCLUDE char-literal-constant (6.4), lower case after cooking
  const std::string &t = statement.text;
  std::size_t i = 0;
  if(t.compare(0, 7, "include") != 0)
    return false;
  // an INCLUDE line is not continued (6.4p3)
  if(
    statement.positions.front().line != statement.positions.back().line ||
    statement.positions.front().file != statement.positions.back().file)
  {
    return false;
  }
  i = 7;
  if(i < t.size() && t[i] == ' ')
    ++i;
  if(i >= t.size() || (t[i] != '\'' && t[i] != '"'))
    return false;
  const char q = t[i];
  std::string name;
  std::size_t j = i + 1;
  for(; j < t.size(); ++j)
  {
    if(t[j] == q)
    {
      if(j + 1 < t.size() && t[j + 1] == q)
      {
        name.push_back(q);
        ++j;
        continue;
      }
      break;
    }
    name.push_back(t[j]);
  }
  if(j + 1 != t.size())
    return false;
  // trailing blanks inside the literal of a fixed-form line are padding
  while(!name.empty() && name.back() == ' ')
    name.pop_back();

  const auto &p = statement.start;
  if(!statement.label.empty())
    error(p.line, p.column, "an INCLUDE line must not have a label");
  if(!load_include)
    error(p.line, p.column, "INCLUDE lines are not supported here");
  if(depth >= max_include_depth)
    error(p.line, p.column, "INCLUDE lines nested too deeply");
  auto loaded = load_include(name, path);
  if(!loaded.has_value())
    error(p.line, p.column, "cannot open INCLUDE file '" + name + "'");

  prescannert nested{result, load_include, depth + 1};
  nested.scan(loaded->second, loaded->first, form);
  return true;
}

void prescannert::scan(
  const std::string &text,
  const std::string &_path,
  fortran_source_formt _form)
{
  path = _path;
  form = _form;
  file_index = static_cast<std::uint32_t>(result.files.size());
  result.files.push_back(path);
  auto lines = split_lines(text);
  read_line_markers(lines);
  if(form == fortran_source_formt::FIXED)
    scan_fixed(lines);
  else
    scan_free(lines);
}

fortran_prescan_resultt fortran_prescan(
  const std::string &text,
  const std::string &path,
  fortran_source_formt form,
  const fortran_include_loadert &load_include)
{
  fortran_prescan_resultt result;
  // as parsert::set_file does for the C front-end
  result.working_directory = std::filesystem::current_path().string();
  prescannert scanner{result, load_include, 0};
  scanner.scan(text, path, form);
  return result;
}
