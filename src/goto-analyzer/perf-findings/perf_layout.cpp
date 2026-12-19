/*******************************************************************\

Module: Performance findings: layout with instance counts (L)

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: layout with instance counts (L): L-pad, L-chunk,
/// L-cap and P-max on the memory facts (perf_memory_facts.h).

#include "perf_layout.h"

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/expr_util.h>
#include <util/json.h>
#include <util/message.h>
#include <util/namespace.h>
#include <util/pointer_offset_size.h>
#include <util/replace_expr.h>
#include <util/simplify_expr.h>
#include <util/std_expr.h>
#include <util/symbol.h>

#include <goto-programs/goto_model.h>

#include <ansi-c/padding.h>

#include "perf_address_space.h"
#include "perf_findings.h"
#include "perf_memory_facts.h"
#include "perf_memory_probe.h"
#include "perf_util.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <sstream>

namespace
{
/// What writes a character buffer or a string member of a struct.
struct member_writest
{
  /// Copies of strings that are not literals (strcpy, strlcpy, memcpy,
  /// snprintf with `%s` or a format that is not a literal).
  std::size_t string_copies = 0;
  /// Copies of bytes (memcpy, memmove) from a pointer that is not a
  /// string literal.
  std::size_t byte_copies = 0;
  /// Copies of string literals and formats without conversions.
  std::size_t literals = 0;
  /// Formatters of fixed-width values (inet_ntop, strftime, printf with
  /// only numeric conversions).
  std::size_t formatted = 0;
  /// Reads of input into it (read, recv, fread, fgets, ...).
  std::size_t input = 0;
  /// Passed as a writable pointer to another function.
  std::size_t passed = 0;
  /// Stores of elements (`b[i] = c`).
  std::size_t element_stores = 0;
  /// The first writers, as `callee in function at file:line`.
  std::vector<std::string> where;

  // What the full-size rules (F-FULL) need: which writers use the buffer at
  // its size, fill it to its capacity, or fill it as a table.

  /// Reads into the buffer whose size argument is the buffer's size
  /// (`sizeof` the member or its sizing constant, also less a few bytes or
  /// less the bytes already filled), and writes of its whole size (a
  /// write-combining flush).
  std::size_t full_reads = 0;
  /// The first of them, as `callee in function at file:line with size S`.
  std::vector<std::string> full_where;
  /// The members `fill` of the same struct at which byte copies write
  /// (`p->buf + p->fill`, `&p->buf[p->fill]`), with the first such write.
  std::map<irep_idt, std::string> fill_members;
  /// Element stores of characters loaded from another array or pointer in
  /// a loop whose bound is not a constant: a string copied by hand.
  std::size_t char_copies = 0;
  /// Element stores of the constant zero (string terminators and resets,
  /// `b[0] = '\0'`), counted also as element stores.
  std::size_t zero_stores = 0;
  /// Calls that set bytes of the buffer (memset and bzero) or copy the
  /// whole buffer (memcpy and memmove of its size), counted also as byte
  /// copies or calls that may write it.
  std::size_t value_sets = 0;
  /// Calls of functions of the model that only read the buffer, counted
  /// also as calls that may write it.
  std::size_t read_only = 0;

  /// Add the facts of the full-size rules to the JSON object \p j of the
  /// buffer: `fullSize` (reads or writes of its size, with the size
  /// argument), `fills` (byte copies at a fill member), `charCopies`,
  /// `zeroStores`, `valueSets`, `readOnlyCalls` (where not zero or empty).
  void full_size_facts(json_objectt &j) const
  {
    if(!full_where.empty())
    {
      json_arrayt a;
      for(const auto &f : full_where)
        a.push_back(json_stringt{f});
      j["fullSize"] = std::move(a);
    }
    if(!fill_members.empty())
    {
      json_arrayt a;
      for(const auto &f : fill_members)
        a.push_back(json_stringt{id2string(f.first) + ": " + f.second});
      j["fills"] = std::move(a);
    }
    const auto count = [&j](const char *key, std::size_t n)
    {
      if(n != 0)
        j[key] = json_numbert{std::to_string(n)};
    };
    count("elementStores", element_stores);
    count("charCopies", char_copies);
    count("zeroStores", zero_stores);
    count("valueSets", value_sets);
    count("readOnlyCalls", read_only);
  }

  /// \return true if the only writers are element stores that are not
  ///   characters copied from another object (and not all of the constant
  ///   zero, which terminate or reset strings), plus memset, copies of the
  ///   whole buffer and calls that only read it: a table filled by element
  ///   stores
  bool table_only() const
  {
    return element_stores > zero_stores && char_copies == 0 &&
           string_copies == 0 && formatted == 0 && input == 0 &&
           byte_copies + passed == value_sets + read_only;
  }

  bool any() const
  {
    return string_copies + byte_copies + formatted + input + passed +
             element_stores !=
           0;
  }

  /// \return a description of the writers
  std::string text() const
  {
    std::vector<std::string> parts;
    const auto add = [&parts](std::size_t n, const char *what)
    {
      if(n != 0)
        parts.push_back(std::to_string(n) + " " + what);
    };
    add(string_copies, "string copies");
    add(byte_copies, "byte copies");
    add(formatted, "formatted stores");
    add(input, "reads of input");
    add(passed, "calls that may write it");
    add(element_stores, "element stores");
    add(literals, "copies of literals");
    std::string result;
    for(const auto &p : parts)
      result += (result.empty() ? "" : ", ") + p;
    if(result.empty())
      result = "no writer found in the model";
    if(!where.empty())
    {
      result += " (";
      for(std::size_t i = 0; i < where.size(); ++i)
        result += (i == 0 ? "" : "; ") + where[i];
      result += ")";
    }
    return result;
  }
};

/// A string copy: the destination and the source or format argument.
struct copyt
{
  std::size_t destination;
  std::size_t source;
  /// The source is a printf format.
  bool format;
  /// A copy of bytes (memcpy and relatives), not of a string.
  bool bytes = false;
};

const std::map<std::string, copyt> &copy_functions()
{
  static const std::map<std::string, copyt> table{
    {"strcpy", {0, 1, false}},
    {"strncpy", {0, 1, false}},
    {"strlcpy", {0, 1, false}},
    {"stpcpy", {0, 1, false}},
    {"stpncpy", {0, 1, false}},
    {"strcat", {0, 1, false}},
    {"strncat", {0, 1, false}},
    {"strlcat", {0, 1, false}},
    {"memcpy", {0, 1, false, true}},
    {"memmove", {0, 1, false, true}},
    {"mempcpy", {0, 1, false, true}},
    {"g_strlcpy", {0, 1, false}},
    {"g_strlcat", {0, 1, false}},
    {"apr_cpystrn", {0, 1, false}},
    {"ngx_cpystrn", {0, 1, false}},
    {"__builtin___strcpy_chk", {0, 1, false}},
    {"__builtin___strncpy_chk", {0, 1, false}},
    {"__builtin___stpcpy_chk", {0, 1, false}},
    {"__builtin___stpncpy_chk", {0, 1, false}},
    {"__builtin___strcat_chk", {0, 1, false}},
    {"__builtin___strncat_chk", {0, 1, false}},
    {"__builtin___memcpy_chk", {0, 1, false, true}},
    {"__builtin___memmove_chk", {0, 1, false, true}},
    {"__builtin___mempcpy_chk", {0, 1, false, true}},
    {"__strcpy_chk", {0, 1, false}},
    {"__strncpy_chk", {0, 1, false}},
    {"__stpcpy_chk", {0, 1, false}},
    {"__strcat_chk", {0, 1, false}},
    {"__strncat_chk", {0, 1, false}},
    {"__strlcpy_chk", {0, 1, false}},
    {"__strlcat_chk", {0, 1, false}},
    {"__memcpy_chk", {0, 1, false, true}},
    {"__memmove_chk", {0, 1, false, true}},
    {"__mempcpy_chk", {0, 1, false, true}},
    {"sprintf", {0, 1, true}},
    {"snprintf", {0, 2, true}},
    {"vsprintf", {0, 1, true}},
    {"vsnprintf", {0, 2, true}},
    {"g_snprintf", {0, 2, true}},
    {"apr_snprintf", {0, 2, true}},
    {"__builtin___sprintf_chk", {0, 3, true}},
    {"__builtin___snprintf_chk", {0, 4, true}},
    {"__builtin___vsprintf_chk", {0, 3, true}},
    {"__builtin___vsnprintf_chk", {0, 4, true}},
    {"__sprintf_chk", {0, 3, true}},
    {"__snprintf_chk", {0, 4, true}},
    {"__vsprintf_chk", {0, 3, true}},
    {"__vsnprintf_chk", {0, 4, true}}};
  return table;
}

/// Formatters of fixed-width values into a buffer argument.
const std::map<std::string, std::vector<std::size_t>> &formatters()
{
  static const std::map<std::string, std::vector<std::size_t>> table{
    {"inet_ntop", {2}},
    {"inet_net_ntop", {2}},
    {"getnameinfo", {2, 4}},
    {"strftime", {0}},
    {"ether_ntoa_r", {1}},
    {"uuid_unparse", {1}},
    {"uuid_unparse_lower", {1}},
    {"uuid_unparse_upper", {1}},
    {"ctime_r", {1}},
    {"asctime_r", {1}}};
  return table;
}

/// Functions that read input into a buffer argument.
const std::map<std::string, std::size_t> &input_functions()
{
  static const std::map<std::string, std::size_t> table{
    {"read", 1},
    {"pread", 1},
    {"pread64", 1},
    {"recv", 1},
    {"recvfrom", 1},
    {"fread", 0},
    {"fread_unlocked", 0},
    {"fgets", 0},
    {"fgets_unlocked", 0},
    {"SSL_read", 1},
    {"BIO_read", 1},
    {"gnutls_record_recv", 1},
    {"gzread", 1},
    {"readlink", 1},
    {"gethostname", 0},
    {"getcwd", 0},
    {"realpath", 1},
    {"getlogin_r", 0},
    {"ttyname_r", 1},
    {"__read_chk", 1},
    {"__pread_chk", 1},
    {"__pread64_chk", 1},
    {"__recv_chk", 1},
    {"__recvfrom_chk", 1},
    {"__fread_chk", 0},
    {"__fread_unlocked_chk", 0},
    {"__fgets_chk", 0},
    {"__fgets_unlocked_chk", 0},
    {"__readlink_chk", 1},
    {"__gethostname_chk", 0},
    {"__getcwd_chk", 0},
    {"__realpath_chk", 1},
    {"__getlogin_r_chk", 0},
    {"__ttyname_r_chk", 1}};
  return table;
}

/// \return true if \p name reads input into a buffer up to a size that it
///   is given (read, recv, fread and relatives; not line, name or path
///   readers such as fgets, readlink or getcwd, which store strings)
bool bulk_input_function(const std::string &name)
{
  static const std::set<std::string> strings{
    "fgets",
    "fgets_unlocked",
    "readlink",
    "gethostname",
    "getcwd",
    "realpath",
    "getlogin_r",
    "ttyname_r",
    "__fgets_chk",
    "__fgets_unlocked_chk",
    "__readlink_chk",
    "__gethostname_chk",
    "__getcwd_chk",
    "__realpath_chk",
    "__getlogin_r_chk",
    "__ttyname_r_chk"};
  return input_functions().count(name) != 0 && strings.count(name) == 0;
}

/// \return true if the name \p name of a function, or of the function
///   pointer called, says that it reads, receives or decompresses into a
///   buffer (`wandio_read`, `stream_read`, `strmread`, `v4l1_read`,
///   `g_input_stream_read_async`, `gzread`, `inflate`): a word that is
///   `read` or ends in it (not `thread`), that starts or ends with `recv`,
///   or `receive`, `inflate`, `decompress` or `uncompress`, without a word
///   that names a line, link, directory, name, string or text
bool read_like_name(const std::string &name)
{
  static const std::set<std::string> excluded{
    "line", "lines", "link", "dir", "str", "string", "name", "names", "text"};
  static const std::set<std::string> words{
    "receive", "inflate", "decompress", "uncompress"};
  bool found = false;
  for(const auto &w : perf_aspace_name_words(name))
  {
    if(excluded.count(w) != 0)
      return false;
    const bool read = w.size() >= 4 && w.compare(w.size() - 4, 4, "read") == 0;
    const bool thread =
      w.size() >= 6 && w.compare(w.size() - 6, 6, "thread") == 0;
    found |= (read && !thread) || w.rfind("recv", 0) == 0 ||
             (w.size() >= 4 && w.compare(w.size() - 4, 4, "recv") == 0) ||
             words.count(w) != 0;
  }
  return found;
}

/// \return true if \p name writes a buffer argument out (write, send,
///   fwrite and relatives)
bool output_function(const std::string &name)
{
  static const std::set<std::string> table{
    "write",
    "pwrite",
    "pwrite64",
    "fwrite",
    "fwrite_unlocked",
    "send",
    "sendto",
    "gzwrite",
    "SSL_write",
    "BIO_write"};
  return table.count(name) != 0;
}

/// \return true if \p name sets or copies bytes to its first argument,
///   with the size as argument \p size (memset, bzero, memcpy, memmove and
///   their fortified forms; copy_functions has the copies)
bool sets_bytes(const std::string &name, std::size_t &size)
{
  static const std::map<std::string, std::size_t> table{
    {"memset", 2},
    {"__builtin___memset_chk", 2},
    {"__memset_chk", 2},
    {"bzero", 1},
    {"explicit_bzero", 1},
    {"memcpy", 2},
    {"memmove", 2},
    {"__builtin___memcpy_chk", 2},
    {"__builtin___memmove_chk", 2},
    {"__memcpy_chk", 2},
    {"__memmove_chk", 2}};
  const auto entry = table.find(name);
  if(entry == table.end())
    return false;
  size = entry->second;
  return true;
}

/// \return true if \p expr, or \p expr simplified with \p ns, has a
///   constant of at least \p low and at most \p high bytes (the sizeof of a
///   member is a constant in the model; a sizing macro can be a product of
///   constants)
bool has_constant_between(
  const exprt &expr,
  const mp_integer &low,
  const mp_integer &high,
  const namespacet &ns)
{
  bool found = false;
  const exprt simplified = simplify_expr(expr, ns);
  for(const exprt *x : {&expr, &simplified})
  {
    x->visit_pre(
      [&found, &low, &high](const exprt &e)
      {
        if(e.is_constant() && e.type().id() != ID_pointer)
        {
          const auto v = numeric_cast<mp_integer>(to_constant_expr(e));
          found |= v.has_value() && *v >= low && *v <= high;
        }
      });
  }
  return found;
}

/// \return the size argument \p expr of a read or write of a buffer of
///   \p high bytes as text: the constant of \p low to \p high bytes in it
///   (or in \p expr simplified with \p ns), whether it is the buffer's
///   `sizeof`, and whether bytes held are subtracted (the argument is not a
///   constant)
std::string size_argument_text(
  const exprt &expr,
  const mp_integer &low,
  const mp_integer &high,
  const namespacet &ns)
{
  std::string result;
  const exprt simplified = simplify_expr(expr, ns);
  for(const exprt *x : {&expr, &simplified})
  {
    x->visit_pre(
      [&result, &low, &high](const exprt &e)
      {
        if(!result.empty() || !e.is_constant() || e.type().id() == ID_pointer)
          return;
        const auto v = numeric_cast<mp_integer>(to_constant_expr(e));
        if(v.has_value() && *v >= low && *v <= high)
        {
          result = integer2string(*v);
          if(e.find(ID_C_c_sizeof_type).is_not_nil())
            result += " (sizeof the buffer)";
        }
      });
  }
  if(!skip_typecast(simplified).is_constant())
    result += " less a variable";
  return result;
}

/// \return true if \p expr mentions the symbol \p identifier
bool mentions(const exprt &expr, const irep_idt &identifier)
{
  bool found = false;
  expr.visit_pre(
    [&found, &identifier](const exprt &e)
    {
      found |=
        e.id() == ID_symbol && to_symbol_expr(e).get_identifier() == identifier;
    });
  return found;
}

/// \return true if \p name reads its string arguments only
bool reads_strings(const std::string &name)
{
  static const std::set<std::string> table{
    "strlen",         "strnlen",       "strcmp",        "strncmp",
    "strcasecmp",     "strncasecmp",   "strchr",        "strrchr",
    "strstr",         "strcasestr",    "strspn",        "strcspn",
    "strpbrk",        "memcmp",        "memchr",        "printf",
    "fprintf",        "dprintf",       "vfprintf",      "vprintf",
    "puts",           "fputs",         "write",         "send",
    "sendto",         "syslog",        "vsyslog",       "strdup",
    "strndup",        "atoi",          "atol",          "atoll",
    "strtol",         "strtoul",       "strtoll",       "strtoull",
    "strtod",         "sscanf",        "inet_pton",     "inet_aton",
    "inet_addr",      "getaddrinfo",   "open",          "fopen",
    "stat",           "lstat",         "access",        "unlink",
    "fwrite",         "__printf_chk",  "__fprintf_chk", "__syslog_chk",
    "__vfprintf_chk", "__vsyslog_chk", "__dprintf_chk", "free"};
  return table.count(name) != 0;
}

/// Functions that move raw bytes of an object to or from a file or socket.
bool raw_io_function(const std::string &name)
{
  static const std::set<std::string> table{
    "write",
    "fwrite",
    "send",
    "sendto",
    "read",
    "fread",
    "recv",
    "recvfrom",
    "pread",
    "pwrite",
    "pread64",
    "pwrite64",
    "gzread",
    "gzwrite",
    "SSL_read",
    "SSL_write",
    "BIO_read",
    "BIO_write",
    "__read_chk",
    "__fread_chk",
    "__recv_chk",
    "__recvfrom_chk",
    "__pread_chk",
    "__pread64_chk",
    "fwrite_unlocked",
    "fread_unlocked",
    "__fread_unlocked_chk"};
  return table.count(name) != 0;
}

/// \return the kind of the conversions of the printf format \p format:
///   `string` if it has a `%s` conversion, `formatted` if it has only other
///   conversions, `literal` if it has none
std::string format_kind(const std::string &format)
{
  bool other = false;
  for(std::size_t i = 0; i < format.size(); ++i)
  {
    if(format[i] != '%')
      continue;
    std::size_t j = i + 1;
    if(j < format.size() && format[j] == '%')
    {
      i = j;
      continue;
    }
    while(j < format.size() && std::string{"-+ #0123456789.*'hlLqjztI"}.find(
                                 format[j]) != std::string::npos)
    {
      ++j;
    }
    if(j < format.size() && (format[j] == 's' || format[j] == 'm'))
      return "string";
    other = true;
    i = j;
  }
  return other ? "formatted" : "literal";
}

/// A struct member: the struct tag and the member's name.
using member_keyt = std::pair<irep_idt, irep_idt>;

/// \return the struct member whose storage \p expr points into or is (a
///   character array member, `&o->b[i]`, `o->b + n`), or whose value it is
///   (a pointer member, `o->p`)
std::optional<member_keyt> string_member(const exprt &expr)
{
  const exprt *e = &skip_typecast(expr);
  for(int i = 0; i < 4 && (e->id() == ID_plus || e->id() == ID_minus); ++i)
  {
    const exprt *pointer = nullptr;
    for(const auto &op : e->operands())
    {
      if(op.type().id() == ID_pointer)
      {
        pointer = &op;
        break;
      }
    }
    if(pointer == nullptr)
      return {};
    e = &skip_typecast(*pointer);
  }
  if(e->id() == ID_address_of)
    e = &to_address_of_expr(*e).object();
  while(e->id() == ID_index)
    e = &to_index_expr(*e).array();
  if(e->id() != ID_member)
    return {};
  const member_exprt &m = to_member_expr(*e);
  if(m.compound().type().id() != ID_struct_tag)
    return {};
  return member_keyt{
    to_struct_tag_type(m.compound().type()).get_identifier(),
    m.get_component_name()};
}

/// \return the member `fill` of the struct whose character buffer the
///   pointer \p destination points into, if it points at the offset that
///   `fill` holds: `o->buf + o->fill` or `&o->buf[o->fill]` (also an index
///   of a row of a nested array)
std::optional<irep_idt> fill_member(const exprt &destination)
{
  const auto member = string_member(destination);
  if(!member.has_value())
    return {};
  const auto fill_of = [&member](const exprt &offset) -> std::optional<irep_idt>
  {
    const exprt &o = skip_typecast(offset);
    if(
      o.id() == ID_member &&
      to_member_expr(o).compound().type().id() == ID_struct_tag &&
      to_struct_tag_type(to_member_expr(o).compound().type())
          .get_identifier() == member->first &&
      to_member_expr(o).get_component_name() != member->second)
    {
      return to_member_expr(o).get_component_name();
    }
    return {};
  };
  const exprt *e = &skip_typecast(destination);
  if(e->id() == ID_plus)
  {
    for(const auto &op : e->operands())
    {
      if(op.type().id() != ID_pointer)
      {
        if(const auto f = fill_of(op))
          return f;
      }
    }
    return {};
  }
  if(e->id() == ID_address_of)
  {
    for(e = &to_address_of_expr(*e).object(); e->id() == ID_index;
        e = &to_index_expr(*e).array())
    {
      if(const auto f = fill_of(to_index_expr(*e).index()))
        return f;
    }
  }
  return {};
}

/// \return true if the pointer \p destination is the start of a struct
///   member (`o->buf`, `&o->buf[0]`, `&o->buf`)
bool member_start(const exprt &destination)
{
  const exprt *e = &skip_typecast(destination);
  if(e->id() == ID_member)
    return true;
  if(e->id() != ID_address_of)
    return false;
  e = &to_address_of_expr(*e).object();
  while(e->id() == ID_index &&
        skip_typecast(to_index_expr(*e).index()).is_zero())
  {
    e = &to_index_expr(*e).array();
  }
  return e->id() == ID_member;
}

/// \return the struct tags that \p expr takes the size of (`sizeof(T)`,
///   `sizeof o` for an object of struct type)
void sizeof_tags(const exprt &expr, std::set<irep_idt> &tags)
{
  const irept &t = expr.find(ID_C_c_sizeof_type);
  if(t.is_not_nil() && static_cast<const typet &>(t).id() == ID_struct_tag)
    tags.insert(
      to_struct_tag_type(static_cast<const typet &>(t)).get_identifier());
  for(const auto &op : expr.operands())
    sizeof_tags(op, tags);
}

/// \return the base names of \p text's last variable: the part after the
///   last ` <- `, without parenthesised additions
std::string leaf_name(const std::string &text)
{
  std::string leaf = text;
  const auto arrow = leaf.rfind(" <- ");
  if(arrow != std::string::npos)
    leaf = leaf.substr(arrow + 4);
  const auto paren = leaf.find(" (");
  if(paren != std::string::npos)
    leaf = leaf.substr(0, paren);
  const auto call = leaf.find('(');
  if(call != std::string::npos)
    leaf = leaf.substr(0, call);
  const auto dot = leaf.rfind('.');
  if(dot != std::string::npos)
    leaf = leaf.substr(dot + 1);
  return leaf;
}

/// \return true if the source file \p file is in a test directory
///   (`test`, `tests`, `testbed`, `testsuite`, `unittests`): test programs,
///   whose allocations are not a program's memory (F-TEST)
bool in_test_directory(const std::string &file)
{
  static const std::set<std::string> directories{
    "test", "tests", "testbed", "testsuite", "unittests", "unit-tests"};
  std::size_t start = 0;
  while(true)
  {
    const std::size_t slash = file.find('/', start);
    if(slash == std::string::npos)
      return false;
    if(directories.count(file.substr(start, slash - start)) != 0)
      return true;
    start = slash + 1;
  }
}

/// \return true if the source file \p file is vendored code (a directory
///   named ThirdParty, third_party, thirdparty, 3rdparty, 3rd-party,
///   vendor or vendored in its path) or a header of the build environment
///   (under /usr/include)
bool foreign_file(const std::string &file)
{
  if(file.rfind("/usr/include/", 0) == 0)
    return true;
  static const std::set<std::string> directories{
    "ThirdParty",
    "third_party",
    "thirdparty",
    "3rdparty",
    "3rd-party",
    "vendor",
    "vendored"};
  std::size_t start = 0;
  while(true)
  {
    const std::size_t slash = file.find('/', start);
    if(slash == std::string::npos)
      return false;
    if(directories.count(file.substr(start, slash - start)) != 0)
      return true;
    start = slash + 1;
  }
}

/// \return true if \p source is a descriptor limit
bool descriptor_limit(const std::string &source)
{
  return source == "RLIMIT_NOFILE" || source == "_SC_OPEN_MAX" ||
         source == "getdtablesize";
}

/// \return true if \p name has a word that names a number of slots
bool count_word(const std::string &name)
{
  static const std::set<std::string> words{
    "num",     "number",   "max",      "maximum",  "count",     "cnt",
    "limit",   "slots",    "slot",     "conns",    "conn",      "connections",
    "clients", "workers",  "backends", "procs",    "processes", "threads",
    "ports",   "fds",      "files",    "sessions", "entries",   "nr",
    "size",    "capacity", "handlers", "peers",    "children",  "servers"};
  for(const auto &w : perf_aspace_name_words(name))
  {
    if(words.count(w) != 0)
      return true;
  }
  return false;
}

/// \return \p n with thousands separators
std::string with_commas(const mp_integer &n)
{
  std::string digits = integer2string(n < 0 ? -n : n);
  std::string result;
  for(std::size_t i = 0; i < digits.size(); ++i)
  {
    if(i != 0 && (digits.size() - i) % 3 == 0)
      result += ',';
    result += digits[i];
  }
  return n < 0 ? "-" + result : result;
}

std::string with_commas(double n)
{
  return with_commas(mp_integer{static_cast<long long>(n + 0.5)});
}

/// A nominal number of live instances of an allocation site.
struct instancest
{
  double count = 1;
  std::string text;
  /// The evidence grows with the input or a configuration value.
  bool grows = false;
  /// Few instances: one-off, set-up, a small loop, freed in place.
  bool few = false;
  /// Freed in the allocating function.
  bool transient = false;
};

/// A P-max entry chosen for a site: the maximum, its value and the bytes
/// per slot.
struct pmax_choicet
{
  perf_pmaxt pmax;
  /// The variable whose value is the maximum (its base name).
  std::string leaf;
  /// The nominal value of the maximum, and how it was found.
  double value = 1000;
  std::string value_text;
  /// Bytes per slot, if known.
  std::optional<mp_integer> slot_bytes;
  /// A descriptor limit or a variable named for a maximum.
  bool strong = false;
  /// The maximum counts slots (an array's count, a product in the size, the
  /// bound of a loop that allocates per iteration), not bytes.
  bool slots = false;
  /// The value was found in the model (an initial value or a constant
  /// assigned).
  bool known = false;

  /// \return the maximum as text: `the descriptor limit (via)` or `the
  ///   maximum name (source)`
  std::string text() const
  {
    return descriptor_limit(pmax.source)
             ? "the descriptor limit (" + pmax.via + ")"
             : "the maximum " + leaf + " (" + pmax.source + ")";
  }
};

/// The L detector of one model.
class layout_detectort
{
public:
  layout_detectort(
    const goto_modelt &goto_model,
    const namespacet &ns,
    perf_memory_factst &facts,
    std::vector<perf_string_representationt> strings,
    const std::optional<std::set<irep_idt>> &exported)
    : goto_model{goto_model},
      ns{ns},
      facts{facts},
      strings{std::move(strings)},
      exported{exported}
  {
  }

  void operator()(
    std::vector<perf_findingt> &findings,
    std::vector<perf_findingt> &dropped);

  std::size_t candidates = 0;
  std::size_t trip_counts = 0;

private:
  const goto_modelt &goto_model;
  const namespacet &ns;
  perf_memory_factst &facts;
  std::vector<perf_string_representationt> strings;
  /// The functions the ELF file exports, if known.
  const std::optional<std::set<irep_idt>> &exported;
  /// The struct and union tags of the model's interface, once computed.
  std::optional<std::set<irep_idt>> interface;
  /// \return true if \p tag is in the interface of the model: a type of a
  ///   parameter or the result of an exported function (the ELF file's
  ///   exports, or the public functions of a library if those are not
  ///   known), also through pointers, arrays and the members of structs
  ///   and unions there; nothing for a program whose exports are not known
  std::optional<bool> in_interface(const irep_idt &tag);

  /// display name of a struct tag -> tag
  std::map<std::string, irep_idt> tags_by_name;
  /// the writers of character buffers and string members
  std::map<member_keyt, member_writest> writes;
  /// types read or written as raw bytes, with the first call
  std::map<irep_idt, std::string> raw_io;
  /// the largest constant assigned to a variable or member, by base name,
  /// and where
  std::map<std::string, std::pair<mp_integer, std::string>> defaults;
  /// the trip counts computed, by site
  std::set<std::size_t> computed;
  /// functions that call pthread_getspecific, and the direct callers
  /// Functions of a vendored library renamed for its host package, and in
  /// programs functions of headers under /usr/include, that the model's
  /// own code does not reach (F-UNREACHED): their allocation sites are not
  /// counted.
  std::set<irep_idt> unreached;
  void compute_unreached();
  std::set<irep_idt> per_thread;
  std::map<irep_idt, std::set<irep_idt>> callers;

  /// The model has PostgreSQL's frontend memory functions (palloc is
  /// malloc there: src/common/fe_memutils.c).
  bool frontend_palloc = false;

  /// \return the allocator family of \p site, with palloc as glibc in
  ///   PostgreSQL's frontend programs
  perf_allocatort family_of(const perf_allocation_sitet &site) const
  {
    return site.family == perf_allocatort::PALLOC && frontend_palloc
             ? perf_allocatort::GLIBC
             : site.family;
  }

  /// \return true if \p member is a pointer to characters
  bool char_pointer_member(const member_keyt &member) const;
  /// \return why the site has one live instance (per program or thread),
  ///   or empty
  std::string singleton(const perf_allocation_sitet &site) const;

  void scan();
  void scan_call(const irep_idt &function, const goto_programt::instructiont &);
  void note_write(
    const member_keyt &member,
    std::size_t member_writest::*counter,
    const std::string &callee,
    const irep_idt &function,
    const source_locationt &location);

  /// A loop of a function: the location numbers of its head and of its
  /// backward goto, and whether its bound is a constant (the loop's
  /// condition compares with a positive constant and nothing else leaves
  /// it: a walk over a fixed number of elements).
  struct loopt
  {
    unsigned head;
    unsigned back;
    bool constant_bound;
  };
  /// the loops of each function, computed when an element store needs them
  std::map<irep_idt, std::vector<loopt>> loops;
  /// whether a function only reads through a parameter
  std::map<std::pair<irep_idt, std::size_t>, bool> read_only_parameters;

  /// \return the bytes of the character buffer \p member, if it is one
  std::optional<mp_integer> buffer_bytes(const member_keyt &member) const;
  /// \return the loops of \p function (with body \p body)
  const std::vector<loopt> &
  loops_of(const irep_idt &function, const goto_programt &body);
  /// \return true if the element store \p t of \p function stores a
  ///   character loaded from another array or pointer than \p member in a
  ///   loop whose bound is not a constant (a string copied by hand)
  bool char_copy(
    const irep_idt &function,
    const goto_programt &body,
    const goto_programt::instructiont &t,
    const member_keyt &member);
  /// \return true if \p function has a body that neither writes through
  ///   its parameter \p index nor lets the pointer escape (into a variable,
  ///   a return value or a call of a function that may write), following
  ///   calls \p depth levels down
  bool reads_only(const irep_idt &function, std::size_t index, int depth);
  /// How many calls down reads_only follows a parameter.
  static const int read_only_depth = 2;
  /// Note in writes what the call \p t of \p function does with the
  /// character buffer \p member, its argument \p index, for the full-size
  /// rules: a read of the buffer's size, a write of its whole size, a set
  /// or copy of the whole buffer, a byte copy at a fill member.
  void note_full_use(
    const irep_idt &function,
    const goto_programt::instructiont &t,
    const std::string &name,
    std::size_t index,
    const member_keyt &member);
  /// \return true if every allocation site of the struct \p tag comes
  ///   after a test in its function that compares the member \p fill with
  ///   the capacity \p bytes (within 16 bytes): the next chunk is allocated
  ///   only when the previous one is full; \p where gets the first test
  bool fill_guarded(
    const irep_idt &tag,
    const irep_idt &fill,
    const mp_integer &bytes,
    std::string &where);
  /// \return why the character buffer \p buffer of \p layout is used at its
  ///   full size (read or flushed at its size, a chunk allocated only when
  ///   the previous one is full, a table filled by element stores), or
  ///   empty
  std::string
  full_use(const perf_type_layoutt &layout, const perf_inline_buffert &buffer);
  const perf_allocation_sitet &site(std::size_t id);
  instancest instances(std::size_t id, const std::optional<pmax_choicet> &pmax);
  /// Sites whose owner instances are being computed (owner_instances).
  std::set<std::size_t> owner_stack;
  /// Set \p r to the instances of the owner of the lazily initialised
  /// object of site \p s (perf_allocation_sitet::lazy): one in all for a
  /// global, one per instance of the struct whose member it is stored
  /// into (the most of that struct's allocation sites, else of its static
  /// instances, else one).
  void owner_instances(const perf_allocation_sitet &s, instancest &r);
  std::optional<pmax_choicet> choose_pmax(const perf_allocation_sitet &site);
  /// \return true if the object of \p site outlives the iteration of a loop
  ///   around its allocation: it is an element of an array or container,
  ///   it is kept in a global, or a store keeps it (into an object reached
  ///   from a parameter, a global or a callee's object, or a member of an
  ///   allocated object that outlives it, followed up to four owners from
  ///   \p depth); not if it is freed in the call without being returned,
  ///   or stored only into locals and members of objects that die
  bool outlives(const perf_allocation_sitet &site, std::size_t depth);
  /// \return the allocation site of \p function (a display name) whose
  ///   object is of the struct \p tag or has a member of that struct, other
  ///   than \p site; null if none
  const perf_allocation_sitet *owner_site(
    const perf_allocation_sitet &site,
    const std::string &function,
    const std::string &tag);
  std::optional<mp_integer> element_bytes(const perf_allocation_sitet &site);
  std::optional<mp_integer>
  default_of(const std::string &name, std::string &where);

  std::vector<std::string>
  type_notes(const perf_type_layoutt &layout, double &factor);
  /// \return true if \p s allocates the struct of \p layout with
  ///   variable-length data after it (F-VARLENA): a size that is
  ///   `sizeof(T)` (or a constant from the last member's offset up to the
  ///   struct's size, `offsetof(T, last)`, for a site typed as T) plus or
  ///   minus a term that is not constant (`sizeof(T) + len`,
  ///   `sizeof *u - sizeof u->text + l`)
  bool variable_tail(
    const perf_allocation_sitet &s,
    const perf_type_layoutt &layout) const;
  /// The size of a struct with the members that can be narrowed narrowed,
  /// and reordered, and those members as text (narrowed()).
  std::map<irep_idt, std::pair<mp_integer, std::string>> narrowed_sizes;
  /// \return the size of the struct of \p layout with its members that
  ///   can be narrowed narrowed (F-NARROW: enums to 8 bits, int-sized
  ///   Booleans to 8 bits, other 32-bit integers to 16 bits; never the
  ///   first member, which is a NodeTag, an Expr or a base struct,
  ///   pointers, Oids, typmods, ParseLoc or locations), in the order of
  ///   perf_member_order, and the narrowed members as text
  const std::pair<mp_integer, std::string> &
  narrowed(const perf_type_layoutt &layout);

  /// \return the fix text of a reorder: the members in the proposed order
  ///   of \p layout (perf_type_layoutt::best_order)
  std::string
  member_order(const perf_type_layoutt &layout, std::size_t kept = 0) const;

  /// The struct pointer casts of the model: tag -> the other struct tags
  /// it is cast to or from, with the first such cast.
  std::map<irep_idt, std::map<irep_idt, std::string>> casts;
  /// Note in casts the struct pointer casts of \p expr in \p function.
  void note_casts(
    const irep_idt &function,
    const exprt &expr,
    const source_locationt &location);
  /// \return how many leading members of the struct of \p layout a reorder
  ///   must keep in place: the common initial sequence with a struct that
  ///   it is cast to or from (PostgreSQL's nodes and Node, a NodeTag), or
  ///   one if its first member is a struct it is cast to (a base struct
  ///   as first member); \p why gets the cast
  std::size_t kept_members(const perf_type_layoutt &layout, std::string &why);

  void layout_findings(
    const perf_type_layoutt &layout,
    std::vector<perf_findingt> &findings,
    std::vector<perf_findingt> &dropped);
  void reserve_findings(std::vector<perf_findingt> &findings);
  void pmax_findings(std::vector<perf_findingt> &findings);
};

void layout_detectort::note_write(
  const member_keyt &member,
  std::size_t member_writest::*counter,
  const std::string &callee,
  const irep_idt &function,
  const source_locationt &location)
{
  member_writest &w = writes[member];
  ++(w.*counter);
  if(w.where.size() < 2 && counter != &member_writest::literals)
  {
    w.where.push_back(
      callee + " in " + perf_aspace_display_name(function) + " at " +
      perf_aspace_location_text(location));
  }
}

std::optional<mp_integer>
layout_detectort::buffer_bytes(const member_keyt &member) const
{
  const perf_type_layoutt *l = facts.layout(member.first);
  if(l == nullptr)
    return {};
  for(const auto &b : l->buffers)
  {
    if(b.member == member.second)
      return b.bytes;
  }
  return {};
}

const std::vector<layout_detectort::loopt> &
layout_detectort::loops_of(const irep_idt &function, const goto_programt &body)
{
  const auto known = loops.find(function);
  if(known != loops.end())
    return known->second;
  std::vector<loopt> &result = loops[function];
  for(auto b = body.instructions.begin(); b != body.instructions.end(); ++b)
  {
    if(!b->is_backwards_goto())
      continue;
    const auto h = b->get_target();
    loopt l{h->location_number, b->location_number, false};
    // the loop's condition: a goto at the head that leaves the loop (for
    // and while loops), else that of the backward goto (do-while)
    exprt condition = b->condition();
    if(h->is_goto() && h->get_target()->location_number > l.back)
      condition = h->condition();
    bool exits = false;
    for(auto i = std::next(h); i != b && !exits; ++i)
    {
      exits |= i->is_goto() && (i->get_target()->location_number > l.back ||
                                i->get_target()->location_number < l.head);
    }
    while(condition.id() == ID_not)
      condition = to_not_expr(condition).op();
    const irep_idt &id = condition.id();
    if(
      !exits && (id == ID_lt || id == ID_le || id == ID_gt || id == ID_ge ||
                 id == ID_notequal || id == ID_equal))
    {
      for(const auto &op : condition.operands())
      {
        const exprt &c = skip_typecast(op);
        if(c.is_constant())
        {
          const auto v = numeric_cast<mp_integer>(to_constant_expr(c));
          l.constant_bound |= v.has_value() && *v > 0;
        }
      }
    }
    result.push_back(l);
  }
  return result;
}

bool layout_detectort::char_copy(
  const irep_idt &function,
  const goto_programt &body,
  const goto_programt::instructiont &t,
  const member_keyt &member)
{
  const exprt &rhs = skip_typecast(t.assign_rhs());
  if(rhs.id() != ID_index && rhs.id() != ID_dereference)
    return false;
  if(
    (rhs.type().id() != ID_signedbv && rhs.type().id() != ID_unsignedbv) ||
    to_bitvector_type(rhs.type()).get_width() != 8)
  {
    return false;
  }
  // a window that copies from itself (LZ77 `slide[w++] = slide[d++]`)
  const auto source = string_member(rhs);
  if(source.has_value() && *source == member)
    return false;
  const loopt *inner = nullptr;
  for(const auto &l : loops_of(function, body))
  {
    if(
      l.head <= t.location_number && t.location_number <= l.back &&
      (inner == nullptr || l.back - l.head < inner->back - inner->head))
    {
      inner = &l;
    }
  }
  return inner == nullptr || !inner->constant_bound;
}

bool layout_detectort::reads_only(
  const irep_idt &function,
  std::size_t index,
  int depth)
{
  if(depth < 0)
    return false;
  const auto key = std::make_pair(function, index);
  const auto known = read_only_parameters.find(key);
  if(known != read_only_parameters.end())
    return known->second;
  // calls that recurse into the same function see `false`
  read_only_parameters[key] = false;
  const auto f = goto_model.goto_functions.function_map.find(function);
  if(
    f == goto_model.goto_functions.function_map.end() ||
    !f->second.body_available() ||
    index >= f->second.parameter_identifiers.size() ||
    f->second.parameter_identifiers[index].empty())
  {
    return false;
  }
  const irep_idt &p = f->second.parameter_identifiers[index];
  bool result = true;
  for(const auto &t : f->second.body.instructions)
  {
    if(t.is_assign())
    {
      result = !mentions(t.assign_lhs(), p) &&
               !(t.assign_rhs().type().id() == ID_pointer &&
                 mentions(t.assign_rhs(), p));
    }
    else if(t.is_set_return_value())
    {
      result =
        !(t.return_value().type().id() == ID_pointer &&
          mentions(t.return_value(), p));
    }
    else if(t.is_function_call())
    {
      result = !mentions(t.call_lhs(), p);
      const std::string callee =
        perf_aspace_display_name(perf_callee_name(t.call_function()));
      const auto &arguments = t.call_arguments();
      for(std::size_t j = 0; j < arguments.size() && result; ++j)
      {
        if(arguments[j].type().id() != ID_pointer || !mentions(arguments[j], p))
        {
          continue;
        }
        result =
          reads_strings(callee) ||
          (t.call_function().id() == ID_symbol &&
           reads_only(
             to_symbol_expr(t.call_function()).get_identifier(), j, depth - 1));
      }
    }
    if(!result)
      break;
  }
  read_only_parameters[key] = result;
  return result;
}

void layout_detectort::note_full_use(
  const irep_idt &function,
  const goto_programt::instructiont &t,
  const std::string &name,
  std::size_t index,
  const member_keyt &member)
{
  const auto bytes = buffer_bytes(member);
  if(!bytes.has_value())
    return;
  const auto &arguments = t.call_arguments();
  const std::string where = perf_aspace_display_name(function) + " at " +
                            perf_aspace_location_text(t.source_location());
  // the name of the function, or of the function pointer member called
  std::string called = name;
  const exprt &f = skip_typecast(t.call_function());
  if(called.empty() && f.id() == ID_dereference)
  {
    const exprt &pointer = skip_typecast(to_dereference_expr(f).pointer());
    if(pointer.id() == ID_member)
      called = id2string(to_member_expr(pointer).get_component_name());
  }
  // a parameter that points to const is read, not filled
  // (inflateSetDictionary reads the window it is given)
  bool constant = false;
  if(f.id() == ID_symbol)
  {
    const symbolt *callee =
      goto_model.symbol_table.lookup(to_symbol_expr(f).get_identifier());
    if(callee != nullptr && callee->type.id() == ID_code)
    {
      const auto &parameters = to_code_type(callee->type).parameters();
      constant = index < parameters.size() &&
                 parameters[index].type().id() == ID_pointer &&
                 to_pointer_type(parameters[index].type())
                   .base_type()
                   .get_bool(ID_C_constant);
    }
  }
  const auto input = input_functions().find(name);
  const bool reader =
    (input != input_functions().end() && input->second == index &&
     bulk_input_function(name)) ||
    (input == input_functions().end() && !constant &&
     copy_functions().count(name) == 0 && read_like_name(called));
  const bool output = output_function(name);
  member_writest &w = writes[member];
  if(reader || output)
  {
    // the size argument: the buffer's size for reads, also less a few
    // bytes (a terminator, a margin), its whole size for writes
    // (a slack of up to 64 bytes, at most a sixteenth: gzip's inflate
    // buffers have INBUF_EXTRA bytes after the INBUFSIZ that it reads)
    const mp_integer low =
      output ? *bytes : *bytes - std::min(mp_integer{64}, *bytes / 16);
    for(std::size_t j = 0; j < arguments.size(); ++j)
    {
      if(
        j == index || arguments[j].type().id() == ID_pointer ||
        !has_constant_between(arguments[j], low, *bytes, ns))
      {
        continue;
      }
      ++w.full_reads;
      if(w.full_where.size() < 2)
      {
        w.full_where.push_back(
          (called.empty() ? std::string{"a call"} : called) + " in " + where +
          " with size " + size_argument_text(arguments[j], low, *bytes, ns));
      }
      break;
    }
  }
  // memset of any part (values, not strings), memcpy of the whole buffer
  std::size_t size = 0;
  if(
    index == 0 && sets_bytes(name, size) && size < arguments.size() &&
    (copy_functions().count(name) == 0 ||
     (member_start(arguments[0]) &&
      has_constant_between(arguments[size], *bytes, *bytes, ns))))
  {
    ++w.value_sets;
  }
  const auto copy = copy_functions().find(name);
  if(copy != copy_functions().end() && copy->second.destination == index)
  {
    if(const auto fill = fill_member(arguments[index]))
      w.fill_members.emplace(*fill, name + " in " + where);
  }
}

bool layout_detectort::fill_guarded(
  const irep_idt &tag,
  const irep_idt &fill,
  const mp_integer &bytes,
  std::string &where)
{
  const auto tests_fill = [&tag, &fill](const exprt &condition)
  {
    bool found = false;
    condition.visit_pre(
      [&found, &tag, &fill](const exprt &e)
      {
        found |= e.id() == ID_member &&
                 to_member_expr(e).get_component_name() == fill &&
                 to_member_expr(e).compound().type().id() == ID_struct_tag &&
                 to_struct_tag_type(to_member_expr(e).compound().type())
                     .get_identifier() == tag;
      });
    return found;
  };
  std::size_t guarded = 0;
  for(const auto *s : facts.sites_of(tag))
  {
    if(s->copy)
      continue;
    const auto f = goto_model.goto_functions.function_map.find(s->function);
    if(f == goto_model.goto_functions.function_map.end())
      return false;
    bool found = false;
    for(const auto &t : f->second.body.instructions)
    {
      if(t.location_number >= s->at->location_number)
        break;
      if(
        t.is_goto() && tests_fill(t.condition()) &&
        has_constant_between(t.condition(), bytes - 16, bytes, ns))
      {
        found = true;
        if(where.empty())
        {
          where = perf_aspace_display_name(s->function) + " at " +
                  perf_aspace_location_text(t.source_location());
        }
        break;
      }
    }
    if(!found)
      return false;
    ++guarded;
  }
  return guarded != 0;
}

std::string layout_detectort::full_use(
  const perf_type_layoutt &layout,
  const perf_inline_buffert &buffer)
{
  const auto entry = writes.find({layout.tag, buffer.member});
  if(entry == writes.end())
    return {};
  const member_writest &w = entry->second;
  if(w.string_copies != 0 || w.formatted != 0 || w.char_copies != 0)
    return {};
  if(w.full_reads != 0)
  {
    std::string text;
    for(const auto &f : w.full_where)
      text += (text.empty() ? "" : "; ") + f;
    return "read or written at its size (" + text + ")";
  }
  if(w.table_only())
  {
    return "a table filled by " + std::to_string(w.element_stores) +
           " element stores of values, not of characters copied from "
           "another object" +
           (w.value_sets != 0
              ? std::string{", and set by memset or copied whole"}
              : std::string{});
  }
  for(const auto &fill : w.fill_members)
  {
    std::string where;
    if(fill_guarded(layout.tag, fill.first, buffer.bytes, where))
    {
      return "a chunk filled to its capacity: written at " +
             id2string(buffer.member) + " + " + id2string(fill.first) + " (" +
             fill.second + "), allocated only after " + id2string(fill.first) +
             " is compared with the capacity (" + where + ")";
    }
  }
  return {};
}

void layout_detectort::scan_call(
  const irep_idt &function,
  const goto_programt::instructiont &t)
{
  const std::string name =
    perf_aspace_display_name(perf_callee_name(t.call_function()));
  const auto &arguments = t.call_arguments();
  if(raw_io_function(name))
  {
    std::set<irep_idt> tags;
    for(const auto &a : arguments)
      sizeof_tags(a, tags);
    for(const auto &tag : tags)
    {
      raw_io.emplace(
        tag,
        name + " in " + perf_aspace_display_name(function) + " at " +
          perf_aspace_location_text(t.source_location()));
    }
  }
  const auto copy = copy_functions().find(name);
  const auto formatter = formatters().find(name);
  const auto input = input_functions().find(name);
  const symbolt *callee = nullptr;
  if(t.call_function().id() == ID_symbol)
    callee = goto_model.symbol_table.lookup(
      to_symbol_expr(t.call_function()).get_identifier());
  for(std::size_t i = 0; i < arguments.size(); ++i)
  {
    const auto member = string_member(arguments[i]);
    if(!member.has_value())
      continue;
    const source_locationt &location = t.source_location();
    note_full_use(function, t, name, i, *member);
    if(copy != copy_functions().end() && i == copy->second.destination)
    {
      if(copy->second.source >= arguments.size())
        note_write(
          *member, &member_writest::string_copies, name, function, location);
      else
      {
        const auto literal =
          perf_string_literal(arguments[copy->second.source]);
        const std::string kind = !literal.has_value() && copy->second.bytes
                                   ? std::string{"bytes"}
                                 : !literal.has_value() ? std::string{"string"}
                                 : copy->second.format  ? format_kind(*literal)
                                                       : std::string{"literal"};
        note_write(
          *member,
          kind == "string"      ? &member_writest::string_copies
          : kind == "bytes"     ? &member_writest::byte_copies
          : kind == "formatted" ? &member_writest::formatted
                                : &member_writest::literals,
          name,
          function,
          location);
      }
      continue;
    }
    if(
      formatter != formatters().end() &&
      std::find(formatter->second.begin(), formatter->second.end(), i) !=
        formatter->second.end())
    {
      note_write(*member, &member_writest::formatted, name, function, location);
      continue;
    }
    if(input != input_functions().end() && i == input->second)
    {
      note_write(*member, &member_writest::input, name, function, location);
      continue;
    }
    if(
      copy != copy_functions().end() || formatter != formatters().end() ||
      input != input_functions().end() || reads_strings(name))
    {
      continue;
    }
    // another function: a writer if the parameter is not a pointer to const
    bool writable = true;
    if(callee != nullptr && callee->type.id() == ID_code)
    {
      const auto &parameters = to_code_type(callee->type).parameters();
      if(i < parameters.size())
      {
        const typet &p = parameters[i].type();
        writable = p.id() == ID_pointer &&
                   !to_pointer_type(p).base_type().get_bool(ID_C_constant);
      }
    }
    if(writable)
    {
      note_write(*member, &member_writest::passed, name, function, location);
      // a character of the buffer passed by value cannot write it
      if(
        arguments[i].type().id() != ID_pointer ||
        (callee != nullptr && reads_only(callee->name, i, read_only_depth)))
      {
        ++writes[*member].read_only;
      }
    }
  }
}

void layout_detectort::compute_unreached()
{
  const auto &functions = goto_model.goto_functions.function_map;
  const auto file_of = [this](const irep_idt &f)
  {
    const symbolt *s = goto_model.symbol_table.lookup(f);
    return s == nullptr ? std::string{} : id2string(s->location.get_file());
  };
  // only if some allocation site is in such code: functions of a vendored
  // library renamed for its host package (a prefix of the function's name
  // is a directory of its path: vtkcgns_ in ThirdParty/cgns/vtkcgns/src),
  // and, in programs, functions of headers under /usr/include; other
  // vendored code may be called from code that the model lacks (C++
  // sources that goto-cc did not build), so it is counted
  std::set<irep_idt> foreign;
  for(const auto &site : facts.sites())
  {
    const std::string file = file_of(site.function);
    if(!foreign_file(file))
      continue;
    if(file.rfind("/usr/include/", 0) == 0)
    {
      if(facts.program())
        foreign.insert(site.function);
      continue;
    }
    const std::string name = perf_aspace_display_name(site.function);
    const auto underscore = name.find('_');
    if(
      underscore != std::string::npos && underscore != 0 &&
      file.find("/" + name.substr(0, underscore) + "/") != std::string::npos)
    {
      foreign.insert(site.function);
    }
  }
  if(foreign.empty())
    return;
  // the functions that the model's own code reaches: direct calls and
  // functions whose address is taken (calls through pointers)
  std::set<irep_idt> reached;
  std::vector<irep_idt> work;
  for(const auto &f : functions)
  {
    if(
      f.second.body_available() &&
      id2string(f.first).rfind(CPROVER_PREFIX, 0) != 0 &&
      !foreign_file(file_of(f.first)) && reached.insert(f.first).second)
    {
      work.push_back(f.first);
    }
  }
  while(!work.empty())
  {
    const auto f = functions.find(work.back());
    work.pop_back();
    if(f == functions.end() || !f->second.body_available())
      continue;
    for(const auto &t : f->second.body.instructions)
    {
      t.apply(
        [&reached, &work](const exprt &e)
        {
          e.visit_pre(
            [&reached, &work](const exprt &x)
            {
              if(
                x.id() == ID_symbol && x.type().id() == ID_code &&
                reached.insert(to_symbol_expr(x).get_identifier()).second)
              {
                work.push_back(to_symbol_expr(x).get_identifier());
              }
            });
        });
      if(t.is_function_call())
      {
        t.call_function().visit_pre(
          [&reached, &work](const exprt &x)
          {
            if(
              x.id() == ID_symbol && x.type().id() == ID_code &&
              reached.insert(to_symbol_expr(x).get_identifier()).second)
            {
              work.push_back(to_symbol_expr(x).get_identifier());
            }
          });
      }
    }
  }
  // function addresses in the initial values of globals (dispatch tables)
  for(const auto &entry : goto_model.symbol_table.symbols)
  {
    if(!entry.second.is_static_lifetime || entry.second.value.is_nil())
      continue;
    entry.second.value.visit_pre(
      [&reached](const exprt &x)
      {
        if(x.id() == ID_symbol && x.type().id() == ID_code)
          reached.insert(to_symbol_expr(x).get_identifier());
      });
  }
  for(const auto &f : foreign)
  {
    if(reached.count(f) == 0)
      unreached.insert(f);
  }
}

void layout_detectort::scan()
{
  for(const auto &entry : facts.layouts())
    tags_by_name.emplace(entry.second.name, entry.first);
  for(const char *f : {"pg_malloc_internal", "pg_malloc", "pg_malloc0"})
  {
    const auto entry = goto_model.goto_functions.function_map.find(f);
    frontend_palloc |= entry != goto_model.goto_functions.function_map.end() &&
                       entry->second.body_available();
  }
  // the defaults of maxima, by perf_pmaxt::key: a global's initial value,
  // else the largest constant assigned to the global or member; not
  // sentinels such as INT_MAX
  const auto plausible = [](const std::optional<mp_integer> &v)
  { return v.has_value() && *v > 0 && *v < 0x7fffffff; };
  std::set<std::string> initialised;
  // parameters stored into members and globals, by function: the
  // constants that the callers pass are defaults too
  struct passedt
  {
    std::string name;
    std::size_t index;
    std::string where;
  };
  std::map<irep_idt, std::vector<passedt>> passed;
  for(const auto &entry : goto_model.symbol_table.symbols)
  {
    const symbolt &s = entry.second;
    if(
      !s.is_static_lifetime || s.is_type || s.value.is_nil() ||
      (s.type.id() != ID_signedbv && s.type.id() != ID_unsignedbv &&
       s.type.id() != ID_c_enum_tag))
    {
      continue;
    }
    // initial values may carry a cast (`unsigned int max_buffers = 50` is
    // `(unsigned int)50`)
    const exprt value = simplify_expr(s.value, ns);
    if(!value.is_constant())
      continue;
    const auto v = numeric_cast<mp_integer>(to_constant_expr(value));
    if(plausible(v))
    {
      const std::string key = "global:" + perf_aspace_display_name(s.name);
      defaults[key] = {*v, "the initial value of " + id2string(s.base_name)};
      initialised.insert(key);
    }
  }
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!f.second.body_available())
      continue;
    if(id2string(f.first).rfind(CPROVER_PREFIX, 0) == 0)
      continue;
    const goto_programt::instructiont *previous = nullptr;
    for(const auto &t : f.second.body.instructions)
    {
      const goto_programt::instructiont *guard = previous;
      previous = &t;
      t.apply([this, &f, &t](const exprt &e)
              { note_casts(f.first, e, t.source_location()); });
      if(t.is_function_call())
      {
        scan_call(f.first, t);
        const std::string callee =
          perf_aspace_display_name(perf_callee_name(t.call_function()));
        if(callee == "pthread_getspecific" || callee == "tss_get")
          per_thread.insert(f.first);
        continue;
      }
      if(!t.is_assign())
        continue;
      const exprt &lhs = t.assign_lhs();
      // element stores into character buffers
      if(lhs.id() == ID_index)
      {
        if(const auto member = string_member(lhs))
        {
          ++writes[*member].element_stores;
          if(char_copy(f.first, f.second.body, t, *member))
            ++writes[*member].char_copies;
          if(skip_typecast(t.assign_rhs()).is_zero())
            ++writes[*member].zero_stores;
          continue;
        }
      }
      // constants assigned to members and globals: their defaults
      const exprt &rhs = skip_typecast(t.assign_rhs());
      const bool parameter =
        rhs.id() == ID_symbol && std::find(
                                   f.second.parameter_identifiers.begin(),
                                   f.second.parameter_identifiers.end(),
                                   to_symbol_expr(rhs).get_identifier()) !=
                                   f.second.parameter_identifiers.end();
      if(rhs.id() != ID_constant && !parameter)
        continue;
      std::string name;
      if(
        lhs.id() == ID_member &&
        to_member_expr(lhs).compound().type().id() == ID_struct_tag)
      {
        const irep_idt &tag =
          to_struct_tag_type(to_member_expr(lhs).compound().type())
            .get_identifier();
        if(const perf_type_layoutt *l = facts.layout(tag))
        {
          name =
            l->name + "." + id2string(to_member_expr(lhs).get_component_name());
        }
      }
      else if(lhs.id() == ID_symbol)
      {
        const symbolt *s =
          goto_model.symbol_table.lookup(to_symbol_expr(lhs).get_identifier());
        if(s != nullptr && s->is_static_lifetime)
          name = "global:" + perf_aspace_display_name(s->name);
      }
      if(name.empty() || initialised.count(name) != 0)
        continue;
      if(parameter)
      {
        // a parameter: the constants that the callers pass (maqview's
        // `server->v_max = max_conns` with `createViewServer(..., 6)`)
        const auto &ids = f.second.parameter_identifiers;
        const std::size_t k = static_cast<std::size_t>(
          std::find(
            ids.begin(), ids.end(), to_symbol_expr(rhs).get_identifier()) -
          ids.begin());
        passed[f.first].push_back(
          {name,
           k,
           "passed to " + perf_aspace_display_name(f.first) + ", assigned at " +
             perf_aspace_location_text(t.source_location())});
        continue;
      }
      const auto v = numeric_cast<mp_integer>(to_constant_expr(rhs));
      // a clamp (`if(x > C) x = C;`) is a ceiling, not a default
      if(v.has_value() && guard != nullptr && guard->is_goto())
      {
        bool clamp = false;
        guard->condition().visit_pre(
          [&clamp, &v](const exprt &e)
          {
            if(e.is_constant())
            {
              const auto c = numeric_cast<mp_integer>(to_constant_expr(e));
              clamp |= c.has_value() && *c == *v;
            }
          });
        if(clamp)
          continue;
      }
      if(plausible(v))
      {
        auto &d = defaults[name];
        if(*v > d.first)
        {
          d = {
            *v,
            "assigned in " + perf_aspace_display_name(f.first) + " at " +
              perf_aspace_location_text(t.source_location())};
        }
      }
    }
  }
  // the callers of each function, for the per-thread singletons, and the
  // constants they pass to parameters that are stored as defaults
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!f.second.body_available())
      continue;
    for(const auto &t : f.second.body.instructions)
    {
      if(t.is_function_call() && t.call_function().id() == ID_symbol)
      {
        const irep_idt &callee =
          to_symbol_expr(t.call_function()).get_identifier();
        callers[callee].insert(f.first);
        const auto p = passed.find(callee);
        if(p == passed.end())
          continue;
        for(const auto &x : p->second)
        {
          if(
            x.index >= t.call_arguments().size() ||
            initialised.count(x.name) != 0)
          {
            continue;
          }
          const exprt a = simplify_expr(t.call_arguments()[x.index], ns);
          if(!a.is_constant())
            continue;
          const auto v = numeric_cast<mp_integer>(to_constant_expr(a));
          if(plausible(v))
          {
            auto &d = defaults[x.name];
            if(*v > d.first)
              d = {*v, x.where};
          }
        }
      }
    }
  }
}

bool layout_detectort::char_pointer_member(const member_keyt &member) const
{
  const symbolt *s = goto_model.symbol_table.lookup(member.first);
  if(s == nullptr || s->type.id() != ID_struct)
    return false;
  const struct_typet &st = to_struct_type(s->type);
  if(!st.has_component(member.second))
    return false;
  const typet &t = st.get_component(member.second).type();
  if(t.id() != ID_pointer)
    return false;
  const typet &b = to_pointer_type(t).base_type();
  return (b.id() == ID_signedbv || b.id() == ID_unsignedbv) &&
         to_bitvector_type(b).get_width() == 8;
}

std::string layout_detectort::singleton(const perf_allocation_sitet &s) const
{
  // a per-thread object found through pthread_getspecific in the
  // allocating function or a direct caller
  if(per_thread.count(s.function) != 0)
    return "one per thread (pthread_getspecific in " +
           perf_aspace_display_name(s.function) + ")";
  const auto c = callers.find(s.function);
  if(
    c != callers.end() && (s.lifetime == perf_lifetimet::RETURNED ||
                           s.lifetime == perf_lifetimet::UNKNOWN))
  {
    for(const auto &caller : c->second)
    {
      if(per_thread.count(caller) != 0)
        return "one per thread (pthread_getspecific in " +
               perf_aspace_display_name(caller) + ")";
    }
  }
  // a pointer kept only in globals, not inserted anywhere: one live
  // object at a time
  if(s.per_element || s.stores.empty())
    return {};
  std::string global;
  for(const auto &store : s.stores)
  {
    if(store.kind == perf_memory_fatet::kindt::INSERT)
      return {};
    if(store.kind != perf_memory_fatet::kindt::STORE)
      continue;
    if(store.key.rfind("global:", 0) != 0)
      return {};
    global = store.key.substr(7);
  }
  if(global.empty() || s.lifetime != perf_lifetimet::GLOBAL)
    return {};
  return "stored into the global " + global + " (one live at a time)";
}

const perf_allocation_sitet &layout_detectort::site(std::size_t id)
{
  return facts.sites()[id];
}

std::optional<mp_integer>
layout_detectort::default_of(const std::string &name, std::string &where)
{
  const auto d = defaults.find(name);
  if(d == defaults.end())
    return {};
  where = d->second.second;
  return d->second.first;
}

std::optional<mp_integer>
layout_detectort::element_bytes(const perf_allocation_sitet &s)
{
  if(s.size_expr.is_not_nil() && s.count_expr.has_value())
  {
    exprt e = s.size_expr;
    replace_expr(
      *s.count_expr,
      typecast_exprt::conditional_cast(
        from_integer(1, size_type()), s.count_expr->type()),
      e);
    const exprt simplified = simplify_expr(e, ns);
    if(simplified.is_constant())
    {
      const auto v = numeric_cast<mp_integer>(to_constant_expr(simplified));
      if(v.has_value() && *v > 0)
        return v;
    }
  }
  if(s.tag.has_value())
  {
    if(const perf_type_layoutt *l = facts.layout(*s.tag))
      return l->size;
  }
  // a product of a variable and constants: the constants
  const exprt &e = skip_typecast(s.size_expr);
  if(e.id() == ID_mult)
  {
    mp_integer product = 1;
    std::size_t variables = 0;
    for(const auto &op : e.operands())
    {
      const exprt simplified = simplify_expr(op, ns);
      if(simplified.is_constant())
      {
        const auto v = numeric_cast<mp_integer>(to_constant_expr(simplified));
        if(v.has_value())
          product *= *v;
      }
      else
        ++variables;
    }
    if(variables == 1 && product > 0)
      return product;
  }
  return {};
}

bool layout_detectort::outlives(
  const perf_allocation_sitet &s,
  std::size_t depth)
{
  if(
    s.per_element || s.lifetime == perf_lifetimet::GLOBAL ||
    s.lifetime == perf_lifetimet::LONG_LIVED)
  {
    return true;
  }
  if(s.lifetime == perf_lifetimet::TRANSIENT)
    return false;
  // freed in the same call and not returned, also through a destroy
  // function (hashcat's autodetect_hashmode_test_destroy)
  const std::string here = perf_aspace_display_name(s.function) + " ";
  bool freed = false, returned = false;
  for(const auto &store : s.stores)
  {
    const bool in_call = store.where.rfind(here, 0) == 0;
    freed |= store.kind == perf_memory_fatet::kindt::FREE && in_call;
    returned |= store.kind == perf_memory_fatet::kindt::RETURN && in_call;
  }
  if(freed && !returned)
    return false;
  // kept by a store, unless the store is into a local of a function (seen
  // there, not in a callee's summary) or into a member of an object
  // allocated in the same function that does not outlive the call
  // (maqview's gz_stream members)
  static const std::string fresh = "object of a fresh allocation in ";
  for(const auto &store : s.stores)
  {
    if(
      store.kind != perf_memory_fatet::kindt::STORE &&
      store.kind != perf_memory_fatet::kindt::INSERT)
    {
      continue;
    }
    if(store.root == "local" && store.via.empty())
      continue;
    if(store.root.rfind(fresh, 0) == 0)
    {
      const perf_allocation_sitet *owner = owner_site(
        s,
        store.root.substr(fresh.size()),
        store.key.substr(0, store.key.find('.')));
      if(owner != nullptr && (depth >= 4 || !outlives(*owner, depth + 1)))
        continue;
    }
    return true;
  }
  return false;
}

const perf_allocation_sitet *layout_detectort::owner_site(
  const perf_allocation_sitet &s,
  const std::string &function,
  const std::string &tag)
{
  const auto name_of = [this](const irep_idt &t)
  {
    const perf_type_layoutt *l = facts.layout(t);
    return l == nullptr ? std::string{} : l->name;
  };
  const perf_allocation_sitet *embedding = nullptr;
  for(const auto &o : facts.sites())
  {
    if(
      &o == &s || !o.tag.has_value() ||
      perf_aspace_display_name(o.function) != function)
    {
      continue;
    }
    if(name_of(*o.tag) == tag)
      return &o;
    // a struct member of the object (`s->stream.next_in` with a z_stream
    // inside the gz_stream)
    const symbolt *t = goto_model.symbol_table.lookup(*o.tag);
    if(embedding != nullptr || t == nullptr || t->type.id() != ID_struct)
      continue;
    for(const auto &c : to_struct_type(t->type).components())
    {
      if(
        c.type().id() == ID_struct_tag &&
        name_of(to_struct_tag_type(c.type()).get_identifier()) == tag)
      {
        embedding = &o;
        break;
      }
    }
  }
  return embedding;
}

std::optional<pmax_choicet>
layout_detectort::choose_pmax(const perf_allocation_sitet &s)
{
  std::optional<pmax_choicet> best;
  const exprt &size = skip_typecast(s.size_expr);
  const bool product = size.id() == ID_mult;
  const bool preallocation =
    s.one_off ||
    (!s.evidence.empty() && (s.evidence.front().setup ||
                             s.instance_kind() == perf_instance_kindt::NONE));
  for(const auto &p : s.pmax)
  {
    // a slot per iteration of a loop bounded by the maximum only if the
    // object outlives the iteration; an array of slots freed in the call
    // that allocates it is a scratch buffer (hashcat's 16 MiB buffer per
    // probed hash mode, GMT's text buffers per annotation)
    if(
      p.in == "loop-bound" ? !outlives(s, 0)
                           : s.lifetime == perf_lifetimet::TRANSIENT)
    {
      continue;
    }
    pmax_choicet c;
    c.pmax = p;
    // the descriptor limits by their source, other maxima by the variable
    c.leaf = descriptor_limit(p.source) ? p.source : leaf_name(p.via);
    c.strong = descriptor_limit(p.source) || p.source == "configured-max";
    const bool slots =
      p.in == "count" || p.in == "loop-bound" || (p.in == "size" && product);
    c.slots = slots;
    if(!c.strong && (!slots || !count_word(c.leaf) || !preallocation))
      continue;
    if(!slots && !descriptor_limit(p.source))
      continue;
    // the value of the maximum
    std::string where;
    const auto d = descriptor_limit(p.source) ? std::optional<mp_integer>{}
                                              : default_of(p.key, where);
    c.known = d.has_value();
    // a constant factor between the maximum and the count of slots
    const mp_integer factor =
      p.in == "count" || p.in == "loop-bound" ? p.factor : mp_integer{1};
    const std::string times =
      factor > 1 ? " x " + with_commas(factor) : std::string{};
    // a variable is a configured maximum only if it has a constant default
    // (an initial value, a constant assigned or passed) or is set from the
    // command line, the environment or a configuration table: a variable
    // named like a maximum that only takes values computed from the data
    // (the longest read, a record count, a high-water mark) is not one
    if(!descriptor_limit(p.source) && !c.known && p.set_by.empty())
      continue;
    if(d.has_value())
    {
      c.value = (*d * factor).to_ulong();
      c.value_text = factor > 1 ? with_commas(*d * factor) + " (" +
                                    with_commas(*d) + times + ": " + where + ")"
                                : with_commas(*d) + " (" + where + ")";
    }
    else if(descriptor_limit(p.source))
    {
      c.value = 1024;
      c.value_text =
        "the descriptor limit, 1,024 by default (the soft "
        "limit; 524,288 or more where the service raises it)";
    }
    else
    {
      c.value = 1000 * factor.to_ulong();
      c.value_text = factor > 1 ? "not known (1,000 assumed" + times + ")"
                                : "not known (1,000 assumed)";
    }
    // bytes per slot
    if(p.in == "loop-bound")
    {
      if(s.bytes.has_value())
        c.slot_bytes = *s.bytes;
      else
      {
        // a size from a configured value
        for(const auto &q : s.pmax)
        {
          if(q.in != "size")
            continue;
          std::string w;
          if(const auto v = default_of(q.key, w))
          {
            c.slot_bytes = perf_allocated_bytes(family_of(s), *v);
            break;
          }
        }
      }
    }
    else if(!slots)
      c.slot_bytes = 1;
    else
      c.slot_bytes = element_bytes(s);
    const auto rank = [](const pmax_choicet &x)
    {
      return std::make_tuple(
        x.strong,
        x.slot_bytes.has_value(),
        x.value * (x.slot_bytes.has_value() ? x.slot_bytes->to_ulong() : 1));
    };
    if(!best.has_value() || rank(c) > rank(*best))
      best = c;
  }
  return best;
}

instancest layout_detectort::instances(
  std::size_t id,
  const std::optional<pmax_choicet> &pmax)
{
  instancest r;
  if(pmax.has_value() && pmax->strong && pmax->slots)
  {
    r.count = pmax->value;
    r.grows = true;
    r.text = "one per slot of the maximum " + pmax->leaf + " (" +
             pmax->pmax.source + ", via " + pmax->pmax.via +
             "): " + pmax->value_text;
    return r;
  }
  // the trip count of the site's first loop, only for candidates
  if(
    computed.insert(id).second && !site(id).evidence.empty() &&
    !site(id).evidence.front().trip.has_value() &&
    (site(id).evidence.front().kind == perf_instance_kindt::LOOP ||
     site(id).evidence.front().kind == perf_instance_kindt::EVENT_LOOP))
  {
    facts.compute_trip_count(id);
    ++trip_counts;
  }
  const perf_allocation_sitet &s = site(id);
  const perf_instance_evidencet *e =
    s.evidence.empty() ? nullptr : &s.evidence.front();
  const perf_instance_kindt kind = s.instance_kind();
  std::optional<perf_size_categoryt> trip;
  switch(kind)
  {
  case perf_instance_kindt::EVENT_LOOP:
  case perf_instance_kindt::PER_REQUEST:
    r.count = 1000;
    r.grows = true;
    r.text = "per request or connection (" + e->text + ")";
    break;
  case perf_instance_kindt::LOOP:
    trip = e->trip;
    if(trip == perf_size_categoryt::LARGE)
    {
      r.count = 10000;
      r.grows = true;
      r.text =
        "per iteration of a loop whose trip count grows with the "
        "input (" +
        e->text + ": " + e->trip_text + ")";
    }
    else if(trip == perf_size_categoryt::SMALL)
    {
      r.count = 10;
      r.few = true;
      r.text =
        "per iteration of a small loop (" + e->text + ": " + e->trip_text + ")";
    }
    else
    {
      r.count = 1000;
      r.text =
        "per iteration of a loop of unknown trip count (" + e->text + ")";
    }
    break;
  case perf_instance_kindt::CLIENT_LOOP:
    r.count = 1000;
    r.text = "in a loop of client packages (" + e->text + ")";
    break;
  case perf_instance_kindt::CALLBACK:
  case perf_instance_kindt::EXPORTED:
    r.count = 100;
    r.text = e->text;
    break;
  case perf_instance_kindt::ONE_OFF:
  case perf_instance_kindt::NONE:
    if(e != nullptr && e->setup)
    {
      r.count = 10;
      r.text = "in a set-up loop (" + e->text + ")";
    }
    else
    {
      r.count = 1;
      r.text = kind == perf_instance_kindt::ONE_OFF
                 ? "one-off (only set-up paths reach it)"
                 : "no instance evidence";
    }
    r.few = true;
    break;
  }
  if(
    s.per_element && trip != perf_size_categoryt::SMALL &&
    (kind == perf_instance_kindt::LOOP ||
     kind == perf_instance_kindt::EVENT_LOOP ||
     kind == perf_instance_kindt::PER_REQUEST))
  {
    r.count = std::max(r.count, 10000.0);
    r.grows = true;
    r.text += "; an element of a container filled there";
  }
  const std::string one = singleton(s);
  if(!one.empty() && !s.array)
  {
    r.count = one.rfind("one per thread", 0) == 0 ? 10 : 1;
    r.grows = false;
    r.few = true;
    r.text += "; " + one;
  }
  else if(s.lifetime == perf_lifetimet::TRANSIENT)
  {
    r.count = std::max(1.0, r.count / 100);
    r.grows = false;
    r.few = true;
    r.transient = true;
    r.text += "; freed in the allocating function (few live at once)";
  }
  else if(s.lazy && !s.per_element && !s.array)
  {
    // allocated only while the member or global it is stored into is null:
    // one per owner, not one per pass (guvcview's echo state)
    owner_instances(s, r);
  }
  if(s.array)
  {
    if(pmax.has_value() && pmax->pmax.in == "count")
    {
      r.count *= pmax->value;
      r.text +=
        "; " + pmax->value_text + " elements per array (" + pmax->leaf + ")";
    }
    else
    {
      r.count *= 10;
      r.text += "; arrays of " + s.count_text + " elements (10 assumed)";
    }
  }
  return r;
}

bool layout_detectort::variable_tail(
  const perf_allocation_sitet &s,
  const perf_type_layoutt &layout) const
{
  if(s.size.has_value() || s.array || s.size_expr.is_nil())
    return false;
  std::vector<const exprt *> terms;
  std::vector<const exprt *> work{&s.size_expr};
  while(!work.empty())
  {
    const exprt &e = skip_typecast(*work.back());
    work.pop_back();
    if(e.id() == ID_plus || e.id() == ID_minus)
    {
      for(const auto &op : e.operands())
        work.push_back(&op);
    }
    else
      terms.push_back(&e);
  }
  // the offset of the last member, for offsetof(T, last) + n
  mp_integer last = layout.size;
  const symbolt *symbol = goto_model.symbol_table.lookup(layout.tag);
  if(symbol != nullptr && symbol->type.id() == ID_struct)
  {
    const struct_typet &st = to_struct_type(symbol->type);
    for(const auto &c : st.components())
    {
      if(c.get_is_padding())
        continue;
      if(const auto o = member_offset(st, c.get_name(), ns))
        last = o->get();
    }
  }
  bool type_size = false;
  bool variable = false;
  for(const exprt *t : terms)
  {
    if(!t->is_constant())
    {
      variable = true;
      continue;
    }
    const irept &type = t->find(ID_C_c_sizeof_type);
    if(type.is_not_nil())
    {
      type_size |=
        static_cast<const typet &>(type).id() == ID_struct_tag &&
        to_struct_tag_type(static_cast<const typet &>(type)).get_identifier() ==
          layout.tag;
      continue;
    }
    const auto v = numeric_cast<mp_integer>(to_constant_expr(*t));
    type_size |= s.tag == layout.tag && v.has_value() && *v >= last &&
                 *v <= layout.size && *v > 0;
  }
  return type_size && variable;
}

const std::pair<mp_integer, std::string> &
layout_detectort::narrowed(const perf_type_layoutt &layout)
{
  const auto known = narrowed_sizes.find(layout.tag);
  if(known != narrowed_sizes.end())
    return known->second;
  auto &result = narrowed_sizes[layout.tag];
  result = {layout.best, std::string{}};
  const symbolt *symbol = goto_model.symbol_table.lookup(layout.tag);
  if(
    symbol == nullptr || symbol->type.id() != ID_struct || layout.bitfields ||
    layout.packed || layout.flexible)
  {
    return result;
  }
  struct_typet st = to_struct_type(symbol->type);
  static const std::set<std::string> booleans{
    "gboolean", "BOOL", "bool", "boolean", "Bool", "BOOLEAN"};
  static const std::set<std::string> never{
    "Oid", "ParseLoc", "RegProcedure", "TransactionId", "AttrNumber"};
  mp_integer members_align = 1;
  mp_integer narrowed_align = 1;
  bool first = true;
  for(auto &c : st.components())
  {
    if(c.get_is_padding())
      continue;
    members_align = std::max(members_align, alignment(c.type(), ns).get());
    const bool leading = first;
    first = false;
    const std::string name = id2string(c.get_name());
    const std::string typedef_name = id2string(c.type().get(ID_C_typedef));
    const auto ends_with = [&name](const std::string &suffix)
    {
      return name.size() >= suffix.size() &&
             name.compare(name.size() - suffix.size(), suffix.size(), suffix) ==
               0;
    };
    std::optional<std::size_t> width;
    if(
      !leading && never.count(typedef_name) == 0 && !ends_with("typmod") &&
      !ends_with("location"))
    {
      if(
        c.type().id() == ID_c_enum_tag &&
        ns.follow_tag(to_c_enum_tag_type(c.type())).members().size() <= 256)
      {
        width = 8;
      }
      else if(
        (c.type().id() == ID_signedbv || c.type().id() == ID_unsignedbv) &&
        to_bitvector_type(c.type()).get_width() == 32)
      {
        width = booleans.count(typedef_name) != 0 ? 8 : 16;
      }
    }
    if(width.has_value())
    {
      result.second += (result.second.empty() ? "" : ", ") + name + " to " +
                       std::to_string(*width) + " bits";
      if(c.type().id() == ID_signedbv)
        c.type() = signedbv_typet{*width};
      else
        c.type() = unsignedbv_typet{*width};
    }
    narrowed_align = std::max(narrowed_align, alignment(c.type(), ns).get());
  }
  // an alignment of the struct beyond its members' stays
  const mp_integer align =
    layout.align > members_align ? layout.align : narrowed_align;
  const auto order = perf_member_order(st, align, ns);
  if(order.has_value() && order->size < result.first)
    result.first = order->size;
  return result;
}

void layout_detectort::owner_instances(
  const perf_allocation_sitet &s,
  instancest &r)
{
  std::string key;
  for(const auto &store : s.stores)
  {
    if(store.kind == perf_memory_fatet::kindt::STORE && !store.key.empty())
    {
      key = store.key;
      break;
    }
  }
  if(key.empty())
    return;
  instancest owner;
  owner.few = true;
  std::string owner_name;
  if(key.rfind("global:", 0) == 0)
  {
    owner_name = "the global " + key.substr(7);
    owner.text = "one in all";
  }
  else
  {
    const auto dot = key.rfind('.');
    const auto tag = dot == std::string::npos
                       ? tags_by_name.end()
                       : tags_by_name.find(key.substr(0, dot));
    if(tag == tags_by_name.end())
      return;
    owner_name = "struct " + key.substr(0, dot);
    owner.text = "no instance of the owner found";
    if(owner_stack.insert(s.id).second)
    {
      for(const auto *o : facts.sites_of(tag->second))
      {
        if(o->id == s.id || owner_stack.count(o->id) != 0)
          continue;
        const instancest i = instances(o->id, choose_pmax(*o));
        if(
          owner.text == "no instance of the owner found" ||
          i.count > owner.count)
          owner = i;
      }
      owner_stack.erase(s.id);
    }
    if(
      owner.text == "no instance of the owner found" &&
      facts.layout(tag->second) != nullptr &&
      facts.layout(tag->second)->static_instances > 0)
    {
      owner.count = static_cast<double>(
        facts.layout(tag->second)->static_instances.to_ulong());
      owner.text = "static instances";
      owner.few = owner.count < 100;
      owner.grows = owner.count >= 1000;
    }
  }
  r.count = owner.count;
  r.grows = owner.grows;
  r.few = owner.few;
  r.text += "; allocated only while " + key.substr(key.rfind(':') + 1) +
            " is null: one per instance of " + owner_name + " (" + owner.text +
            ")";
}

std::string layout_detectort::member_order(
  const perf_type_layoutt &layout,
  std::size_t kept) const
{
  // the members sorted by decreasing alignment: the fix's wording when
  // the proposed order (perf_member_order) is that order
  std::vector<irep_idt> sorted;
  const symbolt *s = goto_model.symbol_table.lookup(layout.tag);
  if(s != nullptr && s->type.id() == ID_struct)
  {
    std::vector<std::pair<mp_integer, irep_idt>> members;
    for(const auto &c : to_struct_type(s->type).components())
    {
      if(!c.get_is_padding())
        members.emplace_back(alignment(c.type(), ns).get(), c.get_name());
    }
    std::stable_sort(
      members.begin(),
      members.end(),
      [](const auto &a, const auto &b) { return a.first > b.first; });
    for(const auto &m : members)
      sorted.push_back(m.second);
  }
  std::string result;
  for(std::size_t i = 0; i < layout.best_order.size(); ++i)
  {
    if(i == 8)
    {
      result += ", ...";
      break;
    }
    result += (i == 0 ? "" : ", ") + id2string(layout.best_order[i]);
  }
  if(kept != 0)
  {
    return std::string{
             kept == 1 ? "keep the first member in place"
                       : "keep the first " + std::to_string(kept) +
                           " members in place and together"} +
           " and order the others by decreasing alignment (" + result + ")";
  }
  return (sorted == layout.best_order
            ? "order the members by decreasing alignment ("
            : "order the members by decreasing alignment, with smaller ones "
              "in the holes after members aligned beyond their size (") +
         result + ")";
}

std::optional<bool> layout_detectort::in_interface(const irep_idt &tag)
{
  if(!exported.has_value() && facts.program())
    return {};
  if(!interface.has_value())
  {
    interface.emplace();
    std::vector<typet> work;
    for(const auto &f : goto_model.goto_functions.function_map)
    {
      const symbolt *symbol = goto_model.symbol_table.lookup(f.first);
      if(
        symbol == nullptr || symbol->type.id() != ID_code ||
        (exported.has_value()
           ? exported->count(f.first) == 0
           : symbol->is_file_local || !f.second.body_available()))
      {
        continue;
      }
      const code_typet &type = to_code_type(symbol->type);
      work.push_back(type.return_type());
      for(const auto &p : type.parameters())
        work.push_back(p.type());
    }
    while(!work.empty())
    {
      const typet t = work.back();
      work.pop_back();
      if(t.id() == ID_pointer)
        work.push_back(to_pointer_type(t).base_type());
      else if(t.id() == ID_array)
        work.push_back(to_array_type(t).element_type());
      else if(t.id() == ID_code)
      {
        work.push_back(to_code_type(t).return_type());
        for(const auto &p : to_code_type(t).parameters())
          work.push_back(p.type());
      }
      else if(t.id() == ID_struct_tag || t.id() == ID_union_tag)
      {
        const irep_idt &id = to_tag_type(t).get_identifier();
        if(!interface->insert(id).second)
          continue;
        const symbolt *s = goto_model.symbol_table.lookup(id);
        if(
          s != nullptr &&
          (s->type.id() == ID_struct || s->type.id() == ID_union))
        {
          for(const auto &c : to_struct_union_type(s->type).components())
            work.push_back(c.type());
        }
      }
    }
  }
  return interface->count(tag) != 0;
}

std::vector<std::string>
layout_detectort::type_notes(const perf_type_layoutt &layout, double &factor)
{
  std::vector<std::string> notes;
  const std::optional<bool> api = layout.abi == perf_abi_statust::INSTALLED
                                    ? in_interface(layout.tag)
                                    : std::optional<bool>{};
  if(api.has_value() && !*api)
  {
    // an installed header, but no interface of this model uses the type
    // (aircrack-ng installs station.h, but no installed library takes
    // ST_info)
    notes.push_back(
      "declared in the installed header " + layout.file +
      ", but no exported function of this model takes or returns the type "
      "(also through pointers and members): a reorder does not change "
      "this model's interface");
  }
  else if(layout.abi == perf_abi_statust::INSTALLED)
  {
    notes.push_back(
      "public ABI: the struct is declared in the installed header " +
      layout.file +
      "; the fix needs an ABI change (a new soname), so it is one for the "
      "next ABI break (ranked down)");
    factor /= 10;
  }
  else if(layout.abi == perf_abi_statust::UNKNOWN)
  {
    notes.push_back(
      "ABI status unknown: no list of installed headers was given "
      "(--perf-installed-headers); if " +
      layout.file + " is installed, the fix needs an ABI change");
  }
  const std::string file = layout.file + " " + layout.tag_file;
  static const char *const generated[]{
    "gen_ndr",
    "/gen-",
    "_gen.",
    "-gen.",
    ".pb-c.",
    ".pb.h",
    "_asn1",
    "asn1_",
    "_xdr.",
    "autogen",
    "generated",
    "/ndr_",
    "protocol",
    "_wire",
    "wire_"};
  for(const char *g : generated)
  {
    if(file.find(g) != std::string::npos)
    {
      notes.push_back(
        "generated or protocol header (" + layout.file +
        "): the member order may be fixed by a generator, an IDL or a wire "
        "format (ranked down)");
      factor /= 10;
      break;
    }
  }
  const auto raw = raw_io.find(layout.tag);
  if(raw != raw_io.end())
  {
    notes.push_back(
      "read or written as raw bytes (" + raw->second +
      "): the member order may be a file or wire format (ranked down)");
    factor /= 10;
  }
  for(const auto &r : strings)
  {
    if(r.tag != layout.tag)
      continue;
    std::string kinds;
    for(const auto &k : r.kinds)
      kinds += (kinds.empty() ? "" : ", ") + k;
    if(r.sub == "string-enum")
    {
      std::string literals;
      for(const auto &l : r.literals)
        literals += (literals.empty() ? "\"" : ", \"") + l + "\"";
      notes.push_back(
        "R: member " + r.name + " (" + r.type +
        ") is a string enumeration: only the literals " + literals +
        " are stored and it is compared with literals" +
        (r.where.empty() ? std::string{} : " (" + r.where + ")") +
        "; an enum would take 1 to 4 bytes");
    }
    else
    {
      std::string parsers;
      for(const auto &p : r.parsers)
        parsers += (parsers.empty() ? "" : ", ") + p;
      notes.push_back(
        "R: member " + r.name + " (" + r.type + ") keeps a formatted value (" +
        kinds + ") as text" +
        (r.where.empty() ? std::string{} : " (formatted in " + r.where + ")") +
        (r.sub == "roundtrip"
           ? "; it is parsed or compared back" +
               (parsers.empty() ? std::string{} : " (" + parsers + ")")
           : std::string{}) +
        "; the binary form is smaller");
    }
  }
  return notes;
}

/// The parts of one finding being built.
struct candidatet
{
  std::string pattern;
  /// The site (if any) with the largest score.
  std::optional<std::size_t> site;
  mp_integer bytes_before = 0;
  mp_integer bytes_after = 0;
  mp_integer saving = 0;
  instancest instances;
  double score = 0;
  std::vector<std::string> other_sites;
  std::string allocator;
  /// The site's location and instance evidence, for the notes of others.
  std::string where;
  /// For L-chunk by narrowing: the members to narrow.
  std::string narrowing;
};

/// \return the candidate of \p candidates with the largest score, with the
///   locations of up to three others in its other_sites
std::optional<candidatet> best_candidate(std::vector<candidatet> &candidates)
{
  if(candidates.empty())
    return {};
  std::stable_sort(
    candidates.begin(),
    candidates.end(),
    [](const candidatet &a, const candidatet &b) { return a.score > b.score; });
  candidatet best = candidates.front();
  for(std::size_t i = 1; i < candidates.size() && i < 4; ++i)
    best.other_sites.push_back(candidates[i].where);
  return best;
}

/// \return the size category of a saving of \p saving bytes of
///   \p allocated bytes per instance, with instance evidence \p instances
perf_size_categoryt category_of(
  const mp_integer &saving,
  const mp_integer &allocated,
  const instancest &instances)
{
  const bool material = saving >= 1024 || (saving >= 8 && allocated > 0 &&
                                           saving * 10 >= allocated);
  // a saving of 1 MiB in one instance that lives on is large without more
  // of them (tstools' PCR buffer, one per reader and process)
  if(saving >= 1048576 && !instances.transient)
    return perf_size_categoryt::LARGE;
  if(instances.few || !material)
    return perf_size_categoryt::SMALL;
  return instances.grows ? perf_size_categoryt::LARGE
                         : perf_size_categoryt::UNKNOWN;
}

/// Fill \p finding from \p c and the type \p layout.
void make_finding(
  const perf_type_layoutt &layout,
  const candidatet &c,
  const perf_allocation_sitet *site,
  const std::string &operation,
  const std::string &fix,
  std::vector<std::string> notes,
  double factor,
  json_objectt details,
  perf_findingt &finding)
{
  finding.finding_class = "L";
  finding.pattern = c.pattern;
  source_locationt type_location;
  type_location.set_file(layout.file);
  type_location.set_line(layout.line);
  finding.loop_location = type_location;
  if(site != nullptr)
  {
    finding.function = site->function;
    finding.site_location = site->at->source_location();
  }
  else
    finding.site_location = type_location;
  finding.operation = operation;
  finding.fix = fix;
  finding.evidence = perf_evidencet::PROVEN;
  finding.size_expression =
    with_commas(c.saving) + " bytes per instance (" +
    with_commas(c.bytes_before) + " -> " + with_commas(c.bytes_after) +
    (c.allocator.empty() ? std::string{} : " with " + c.allocator) + ") x " +
    with_commas(c.instances.count) + " instances (nominal)";
  for(const auto &s : c.other_sites)
    notes.push_back("also allocated at " + s);
  finding.notes = std::move(notes);
  perf_size_gatet size;
  size.category = category_of(c.saving, c.bytes_before, c.instances);
  if(size.category == perf_size_categoryt::SMALL)
  {
    size.reason = c.instances.few ? "few instances: " + c.instances.text
                                  : "the saving is under 10% of the "
                                    "allocated bytes and under 1 KiB";
  }
  else if(size.category == perf_size_categoryt::UNKNOWN)
    size.reason = "the number of instances is not known";
  size.saving = with_commas(c.saving) + " bytes per instance";
  size.trip_count = c.instances.text;
  size.work = with_commas(c.bytes_before) + " bytes per instance";
  finding.size = size;
  finding.score =
    static_cast<double>(c.saving.to_ulong()) * c.instances.count * factor;
  details["subRule"] = json_stringt{c.pattern};
  details["type"] = json_stringt{layout.name};
  details["file"] = json_stringt{layout.file};
  details["abi"] = json_stringt{as_string(layout.abi)};
  details["size"] = json_numbert{integer2string(layout.size)};
  details["bytesPerInstance"] = json_numbert{integer2string(c.bytes_before)};
  details["bytesAfter"] = json_numbert{integer2string(c.bytes_after)};
  details["savingPerInstance"] = json_numbert{integer2string(c.saving)};
  details["instances"] = json_numbert{integer2string(
    mp_integer{static_cast<long long>(c.instances.count + 0.5)})};
  details["instanceEvidence"] = json_stringt{c.instances.text};
  if(!c.allocator.empty())
    details["allocator"] = json_stringt{c.allocator};
  details["rankFactor"] = json_numbert{
    factor >= 1      ? "1"
    : factor >= 0.1  ? "0.1"
    : factor >= 0.01 ? "0.01"
                     : "0.001"};
  finding.details = std::move(details);
}

void layout_detectort::note_casts(
  const irep_idt &function,
  const exprt &expr,
  const source_locationt &location)
{
  const auto tag_of = [](const typet &t) -> std::optional<irep_idt>
  {
    if(t.id() != ID_pointer)
      return {};
    const typet &b = to_pointer_type(t).base_type();
    if(b.id() != ID_struct_tag)
      return {};
    return to_struct_tag_type(b).get_identifier();
  };
  expr.visit_pre(
    [&](const exprt &e)
    {
      if(e.id() != ID_typecast)
        return;
      const auto to = tag_of(e.type());
      const auto from = tag_of(to_typecast_expr(e).op().type());
      if(!to.has_value() || !from.has_value() || *to == *from)
        return;
      const std::string where = perf_aspace_display_name(function) + " at " +
                                perf_aspace_location_text(location);
      casts[*to].emplace(*from, where);
      casts[*from].emplace(*to, where);
    });
}

std::size_t layout_detectort::kept_members(
  const perf_type_layoutt &layout,
  std::string &why)
{
  const auto entry = casts.find(layout.tag);
  const symbolt *symbol = goto_model.symbol_table.lookup(layout.tag);
  if(
    entry == casts.end() || symbol == nullptr || symbol->type.id() != ID_struct)
  {
    return 0;
  }
  const auto members = [](const struct_typet &st)
  {
    std::vector<const struct_typet::componentt *> result;
    for(const auto &c : st.components())
    {
      if(!c.get_is_padding())
        result.push_back(&c);
    }
    return result;
  };
  const auto mine = members(to_struct_type(symbol->type));
  std::size_t kept = 0;
  for(const auto &other : entry->second)
  {
    const symbolt *o = goto_model.symbol_table.lookup(other.first);
    if(o == nullptr || o->type.id() != ID_struct)
      continue;
    const auto theirs = members(to_struct_type(o->type));
    std::size_t n = 0;
    // the first member is the other struct (a base struct), or has (also
    // through the first members of struct first members) the type of the
    // other's first member (a NodeTag in an Expr, read through Node *)
    std::vector<typet> chain;
    for(const typet *t = mine.empty() ? nullptr : &mine.front()->type();
        t != nullptr && chain.size() < 8;)
    {
      chain.push_back(*t);
      const typet *next = nullptr;
      if(t->id() == ID_struct_tag)
      {
        for(const auto &c : ns.follow_tag(to_struct_tag_type(*t)).components())
        {
          if(!c.get_is_padding())
          {
            next = &c.type();
            break;
          }
        }
      }
      t = next;
    }
    for(const auto &t : chain)
    {
      if(
        (t.id() == ID_struct_tag &&
         to_struct_tag_type(t).get_identifier() == other.first) ||
        (!theirs.empty() && t == theirs.front()->type()))
      {
        n = 1;
      }
    }
    // the common initial sequence
    std::size_t common = 0;
    while(common < mine.size() && common < theirs.size() &&
          mine[common]->type() == theirs[common]->type())
    {
      ++common;
    }
    // a common initial sequence of the whole other struct is a base (a
    // struct with the other's members first)
    n = std::max(n, common);
    if(n > kept)
    {
      kept = n;
      const perf_type_layoutt *l = facts.layout(other.first);
      why = "it is cast to or from struct " +
            (l != nullptr ? l->name : id2string(other.first)) + " (" +
            other.second + ")";
    }
  }
  return std::min(kept, mine.size());
}

void layout_detectort::layout_findings(
  const perf_type_layoutt &original,
  std::vector<perf_findingt> &findings,
  std::vector<perf_findingt> &dropped)
{
  if(original.abi == perf_abi_statust::SYSTEM)
    return;
  // a reorder keeps the members that casts to other structs rely on: a
  // base struct as first member, a common initial sequence (Hundt et al.'s
  // CSTT; the L triage's legality-breaking orders)
  perf_type_layoutt layout = original;
  std::string kept_why;
  const std::size_t kept =
    layout.best < layout.size ? kept_members(layout, kept_why) : 0;
  if(kept != 0)
  {
    const symbolt *symbol = goto_model.symbol_table.lookup(layout.tag);
    const auto order =
      perf_member_order(to_struct_type(symbol->type), layout.align, ns, kept);
    layout.best = layout.size;
    layout.best_order.clear();
    if(order.has_value() && order->size < layout.size)
    {
      layout.best = order->size;
      const auto &components = to_struct_type(symbol->type).components();
      for(const std::size_t i : order->components)
        layout.best_order.push_back(components[i].get_name());
    }
  }
  // sites in test directories are not counted (F-TEST), nor sites in
  // vendored code or headers of the build environment that the model's
  // own code does not reach (F-UNREACHED)
  std::vector<const perf_allocation_sitet *> sites;
  for(const auto *s : facts.sites_of(layout.tag))
  {
    if(
      !in_test_directory(id2string(s->at->source_location().get_file())) &&
      unreached.count(s->function) == 0)
    {
      sites.push_back(s);
    }
  }
  const bool reorder = layout.best < layout.size;
  std::vector<const perf_inline_buffert *> large;
  mp_integer cap_bytes = 0;
  for(const auto &b : layout.buffers)
  {
    if(b.bytes >= perf_layout_cap_bytes)
    {
      large.push_back(&b);
      cap_bytes += b.bytes;
    }
  }
  if(!reorder && large.empty())
  {
    // L-chunk by narrowing alone: coarse size classes only
    bool coarse = false;
    for(const auto *s : sites)
      coarse |= !s->array && s->family == perf_allocatort::PALLOC;
    if(!coarse)
      return;
  }
  if(sites.empty() && layout.static_instances == 0)
    return;
  ++candidates;

  double factor = 1;
  std::vector<std::string> notes = type_notes(layout, factor);
  if(kept != 0)
  {
    notes.push_back(
      std::string{
        kept == 1
          ? "order: the first member stays"
          : "order: the first " + std::to_string(kept) + " members stay"} +
      " in place, because " + kept_why);
  }
  if(layout.static_instances > 0 && layout.best < layout.size)
  {
    notes.push_back(
      "order: the static instances' initialisers must name the members "
      "(designated initialisers) if they are positional");
  }

  // L-pad and L-chunk
  std::vector<candidatet> pads;
  bool absorbed = false;
  std::vector<std::string> absorbed_text;
  const mp_integer raw = layout.size - layout.best;
  for(const auto *s : sites)
  {
    if(s->copy)
      continue;
    const auto pmax = choose_pmax(*s);
    candidatet c;
    c.allocator = as_string(family_of(*s));
    // with variable-length data after the struct the request is not the
    // struct's size: only the padding counts (F-VARLENA)
    if(s->array || s->resize || variable_tail(*s, layout))
    {
      if(!reorder)
        continue;
      c.pattern = "L-pad";
      c.bytes_before = layout.size;
      c.bytes_after = layout.best;
      c.saving = raw;
      c.allocator.clear();
    }
    else
    {
      const mp_integer request =
        s->size.has_value() && *s->size >= layout.size ? *s->size : layout.size;
      const mp_integer before = perf_allocated_bytes(family_of(*s), request);
      const mp_integer after =
        perf_allocated_bytes(family_of(*s), request - raw);
      mp_integer saving = before - after;
      std::string pattern = saving > raw ? "L-chunk" : "L-pad";
      if(reorder && saving == 0)
      {
        absorbed = true;
        if(absorbed_text.size() < 2)
        {
          absorbed_text.push_back(
            s->location + " (" + as_string(family_of(*s)) + ": " +
            with_commas(before) + " bytes either way)");
        }
      }
      // narrowing by at most 8 bytes where the classes are coarse (the
      // powers of two of PostgreSQL's AllocSet)
      // (not for objects with data after the struct, whose size is not the
      // struct's: varlena, flexible array members)
      // (and only if the members that can be narrowed, with a reorder,
      // give up d bytes: F-NARROW)
      for(mp_integer d = 1;
          family_of(*s) == perf_allocatort::PALLOC && request == layout.size &&
          !layout.flexible && d <= 8 && d < request;
          ++d)
      {
        const mp_integer narrow =
          before - perf_allocated_bytes(family_of(*s), request - d);
        if(narrow == 0)
          continue;
        if(
          narrow >= 4 * d && narrow > saving &&
          narrowed(layout).first <= request - d)
        {
          c.narrowing = narrowed(layout).second;
          saving = narrow;
          pattern = "L-chunk";
          c.bytes_after = before - narrow;
          c.allocator = as_string(family_of(*s)) + ", narrowing members by " +
                        integer2string(d) + " bytes";
        }
        break;
      }
      if(saving == 0)
        continue;
      c.pattern = pattern;
      c.bytes_before = before;
      if(c.bytes_after == 0)
        c.bytes_after = after;
      c.saving = saving;
    }
    c.site = s->id;
    c.instances = instances(s->id, pmax);
    c.where = s->location + " (" + c.instances.text + ")";
    c.score = static_cast<double>(c.saving.to_ulong()) * c.instances.count;
    pads.push_back(std::move(c));
  }
  if(reorder && layout.static_instances > 0)
  {
    candidatet c;
    c.pattern = "L-pad";
    c.bytes_before = layout.size;
    c.bytes_after = layout.best;
    c.saving = raw;
    c.instances.count = static_cast<double>(layout.static_instances.to_ulong());
    c.instances.grows = layout.static_instances >= 1000;
    c.instances.few = layout.static_instances < 100;
    c.instances.text = "elements of static arrays (" +
                       with_commas(layout.static_instances) + ")";
    c.where =
      "static arrays (" + with_commas(layout.static_instances) + " elements)";
    c.score = static_cast<double>(raw.to_ulong()) * c.instances.count;
    pads.push_back(std::move(c));
  }
  std::optional<candidatet> pad = best_candidate(pads);
  if(pad.has_value() && layout.cache_aligned)
  {
    perf_findingt d;
    d.finding_class = "L";
    d.pattern = pad->pattern;
    if(pad->site.has_value())
    {
      d.function = site(*pad->site).function;
      d.site_location = site(*pad->site).at->source_location();
    }
    d.operation = "struct " + layout.name;
    d.reason = "aligned to " + integer2string(layout.align) +
               " bytes: the padding is probably deliberate (false sharing)";
    dropped.push_back(std::move(d));
    pad.reset();
  }
  if(pad.has_value())
  {
    json_objectt details;
    details["best"] = json_numbert{integer2string(layout.best)};
    details["padding"] = json_numbert{integer2string(layout.padding)};
    json_arrayt holes;
    for(const auto &h : layout.holes)
    {
      json_objectt j;
      j["after"] = json_stringt{h.after};
      j["bytes"] = json_numbert{integer2string(h.bytes)};
      holes.push_back(std::move(j));
    }
    details["holes"] = std::move(holes);
    const perf_allocation_sitet *s =
      pad->site.has_value() ? &site(*pad->site) : nullptr;
    std::string holes_text;
    for(const auto &h : layout.holes)
    {
      if(holes_text.size() > 120)
      {
        holes_text += ", ...";
        break;
      }
      holes_text += (holes_text.empty() ? "" : ", ") + integer2string(h.bytes) +
                    (h.after.empty() ? std::string{" before the first member"}
                                     : " after " + id2string(h.after));
    }
    const bool narrowing =
      pad->allocator.find("narrowing") != std::string::npos;
    const std::string operation =
      narrowing ? "struct " + layout.name + ": " + with_commas(layout.size) +
                    " bytes, just over a size class of the allocator (" +
                    with_commas(pad->bytes_before) + " -> " +
                    with_commas(pad->bytes_after) + " allocated bytes)"
                : "struct " + layout.name + ": " + with_commas(layout.size) +
                    " -> " + with_commas(layout.best) +
                    " bytes with the members sorted by alignment (" +
                    with_commas(layout.padding) +
                    " bytes of padding: " + holes_text + ")";
    std::string fix =
      narrowing ? "narrow members (flags, counters, enums) by " +
                    pad->allocator.substr(pad->allocator.rfind("by ") + 3) +
                    " so that the struct fits the allocator's next "
                    "smaller size class (" +
                    pad->narrowing + ", with the members reordered)"
                : member_order(layout, kept);
    perf_findingt finding;
    make_finding(
      layout,
      *pad,
      s,
      operation,
      fix,
      notes,
      factor,
      std::move(details),
      finding);
    findings.push_back(std::move(finding));
  }
  else if(absorbed && !layout.cache_aligned && layout.static_instances == 0)
  {
    perf_findingt d;
    d.finding_class = "L";
    d.pattern = "L-pad";
    d.function = sites.front()->function;
    d.site_location = sites.front()->at->source_location();
    d.operation = "struct " + layout.name + ": " + with_commas(layout.size) +
                  " -> " + with_commas(layout.best) + " bytes";
    std::string where;
    for(const auto &t : absorbed_text)
      where += (where.empty() ? "" : "; ") + t;
    d.reason = "the allocator's size class absorbs the saving: " + where;
    dropped.push_back(std::move(d));
  }

  // L-cap
  if(large.empty())
    return;
  // buffers used at their full size are not capacity reserved for the
  // worst case (F-FULL): I/O buffers read or written at their size,
  // chunks of chunked buffers, tables filled by element stores
  std::vector<std::string> full_notes;
  json_arrayt full_buffers;
  {
    std::vector<const perf_inline_buffert *> kept;
    std::string reasons;
    for(const auto *b : large)
    {
      const std::string why = full_use(layout, *b);
      if(why.empty())
      {
        kept.push_back(b);
        continue;
      }
      const std::string name =
        id2string(b->member) + "[" + with_commas(b->bytes) + "]";
      full_notes.push_back(
        "not counted: buffer " + name + " is used at its full size: " + why);
      reasons += (reasons.empty() ? "" : "; ") + name + ": " + why;
      json_objectt j;
      j["member"] = json_stringt{b->member};
      j["bytes"] = json_numbert{integer2string(b->bytes)};
      j["reason"] = json_stringt{why};
      full_buffers.push_back(std::move(j));
    }
    if(kept.empty())
    {
      perf_findingt d;
      d.finding_class = "L";
      d.pattern = "L-cap";
      if(!sites.empty())
      {
        d.function = sites.front()->function;
        d.site_location = sites.front()->at->source_location();
      }
      else
      {
        d.site_location.set_file(layout.file);
        d.site_location.set_line(layout.line);
      }
      d.operation = "struct " + layout.name + ": " + with_commas(cap_bytes) +
                    " of " + with_commas(layout.size) +
                    " bytes in inline "
                    "character buffers";
      d.reason = "every buffer is used at its full size: " + reasons;
      dropped.push_back(std::move(d));
      return;
    }
    large = std::move(kept);
    cap_bytes = 0;
    for(const auto *b : large)
      cap_bytes += b->bytes;
  }
  std::size_t written = 0;
  std::size_t literal_only = 0;
  std::string buffers_text;
  json_arrayt buffers;
  for(const auto *b : large)
  {
    const auto w = writes.find({layout.tag, b->member});
    json_objectt j;
    j["member"] = json_stringt{b->member};
    j["bytes"] = json_numbert{integer2string(b->bytes)};
    if(w != writes.end() && w->second.any())
    {
      ++written;
      j["writers"] = json_stringt{w->second.text()};
    }
    else if(w != writes.end() && w->second.literals != 0)
    {
      ++literal_only;
      j["writers"] = json_stringt{"only string literals"};
    }
    else
      j["writers"] = json_stringt{"no writer found in the model"};
    if(w != writes.end())
      w->second.full_size_facts(j);
    buffers.push_back(std::move(j));
  }
  std::vector<const perf_inline_buffert *> by_size = large;
  std::stable_sort(
    by_size.begin(),
    by_size.end(),
    [](const auto *a, const auto *b) { return a->bytes > b->bytes; });
  for(std::size_t i = 0; i < by_size.size(); ++i)
  {
    if(i == 4)
    {
      buffers_text += ", ...";
      break;
    }
    buffers_text += (i == 0 ? "" : ", ") + id2string(by_size[i]->member) + "[" +
                    with_commas(by_size[i]->bytes) + "]";
  }
  const mp_integer replaced = cap_bytes - 8 * large.size();
  std::vector<candidatet> caps;
  std::vector<std::string> tails;
  for(const auto *s : sites)
  {
    if(s->copy)
      continue;
    // a buffer at the end of a struct allocated with variable-length data
    // after it is that data's start, sized to fit (F-VARLENA)
    if(variable_tail(*s, layout))
    {
      if(tails.size() < 2)
        tails.push_back(s->location + " (" + s->size_text + ")");
      continue;
    }
    const auto pmax = choose_pmax(*s);
    candidatet c;
    c.pattern = "L-cap";
    c.allocator = as_string(family_of(*s));
    if(s->array || s->resize)
    {
      c.bytes_before = layout.size;
      c.bytes_after = layout.size - replaced;
      c.allocator.clear();
    }
    else
    {
      const mp_integer request =
        s->size.has_value() && *s->size >= layout.size ? *s->size : layout.size;
      c.bytes_before = perf_allocated_bytes(family_of(*s), request);
      c.bytes_after = perf_allocated_bytes(family_of(*s), request - replaced);
    }
    c.saving = c.bytes_before - c.bytes_after;
    if(c.saving <= 0)
      continue;
    c.site = s->id;
    c.instances = instances(s->id, pmax);
    c.where = s->location + " (" + c.instances.text + ")";
    c.score = static_cast<double>(c.saving.to_ulong()) * c.instances.count;
    caps.push_back(std::move(c));
  }
  if(layout.static_instances > 0)
  {
    candidatet c;
    c.pattern = "L-cap";
    c.bytes_before = layout.size;
    c.bytes_after = layout.size - replaced;
    c.saving = replaced;
    c.instances.count = static_cast<double>(layout.static_instances.to_ulong());
    c.instances.grows = layout.static_instances >= 1000;
    c.instances.few = layout.static_instances < 100;
    c.instances.text = "elements of static arrays (" +
                       with_commas(layout.static_instances) + ")";
    c.where =
      "static arrays (" + with_commas(layout.static_instances) + " elements)";
    c.score = static_cast<double>(replaced.to_ulong()) * c.instances.count;
    caps.push_back(std::move(c));
  }
  std::optional<candidatet> cap = best_candidate(caps);
  if(!cap.has_value())
  {
    if(!tails.empty())
    {
      perf_findingt d;
      d.finding_class = "L";
      d.pattern = "L-cap";
      d.function = sites.front()->function;
      d.site_location = sites.front()->at->source_location();
      d.operation = "struct " + layout.name + ": " + with_commas(cap_bytes) +
                    " of " + with_commas(layout.size) +
                    " bytes in inline character buffers";
      std::string where;
      for(const auto &t : tails)
        where += (where.empty() ? "" : "; ") + t;
      d.reason =
        "allocated with variable-length data after the struct: " + where;
      dropped.push_back(std::move(d));
    }
    return;
  }
  double cap_factor = factor;
  std::vector<std::string> cap_notes = notes;
  if(written == 0)
  {
    cap_notes.push_back(
      literal_only != 0
        ? "the buffers only get string literals: probably fixed texts "
          "(ranked down)"
        : "no writer of the buffers was found in the model (ranked down)");
    cap_factor /= 10;
  }
  bool input_only = written != 0;
  for(const auto *b : large)
  {
    const auto w = writes.find({layout.tag, b->member});
    if(w != writes.end() && w->second.any())
    {
      input_only &= w->second.string_copies == 0 && w->second.formatted == 0;
      cap_notes.push_back(
        "buffer " + id2string(b->member) + "[" + with_commas(b->bytes) +
        "]: " + w->second.text());
    }
  }
  json_objectt details;
  details["buffers"] = std::move(buffers);
  details["bufferBytes"] = json_numbert{integer2string(cap_bytes)};
  if(!full_buffers.empty())
    details["fullBuffers"] = std::move(full_buffers);
  cap_notes.insert(cap_notes.end(), full_notes.begin(), full_notes.end());
  const perf_allocation_sitet *s =
    cap->site.has_value() ? &site(*cap->site) : nullptr;
  const std::string operation =
    "struct " + layout.name + ": " + with_commas(cap_bytes) + " of " +
    with_commas(layout.size) + " bytes in " + std::to_string(large.size()) +
    " inline character buffers of at least " +
    std::to_string(perf_layout_cap_bytes) + " bytes (" + buffers_text + ")";
  const std::string fix =
    input_only
      ? "allocate the input buffers when a read needs them, or size them "
        "to the expected input (the bound is up to " +
          with_commas(cap->saving) + " bytes per instance)"
      : "keep the strings in buffers allocated to fit (or a string pool) "
        "instead of worst-case inline arrays; the saving is up to " +
          with_commas(cap->saving) +
          " bytes per instance minus the strings' own bytes";
  perf_findingt finding;
  make_finding(
    layout,
    *cap,
    s,
    operation,
    fix,
    cap_notes,
    cap_factor,
    std::move(details),
    finding);
  if(written == 0 && finding.size->category == perf_size_categoryt::LARGE)
  {
    finding.size->category = perf_size_categoryt::UNKNOWN;
    finding.size->reason =
      "no variable string or input is stored in the "
      "buffers";
  }
  findings.push_back(std::move(finding));
}

void layout_detectort::reserve_findings(std::vector<perf_findingt> &findings)
{
  // a heap buffer of a maximum's size stored into a string member
  std::map<member_keyt, candidatet> best;
  std::map<member_keyt, std::string> sizes;
  for(const auto &s0 : facts.sites())
  {
    if(s0.tag.has_value() || s0.copy || s0.array || s0.resize)
      continue;
    std::string size_text;
    std::optional<mp_integer> request = s0.size;
    if(request.has_value())
    {
      if(*request < perf_layout_reserve_bytes)
        continue;
      size_text = with_commas(*request) + " bytes";
    }
    else
    {
      for(const auto &p : s0.pmax)
      {
        if(p.in != "size" || p.source != "configured-max")
          continue;
        std::string w;
        const auto v = default_of(p.key, w);
        if(v.has_value() && *v >= perf_layout_reserve_bytes)
        {
          request = *v;
          size_text = "the maximum " + leaf_name(p.via) + " (" +
                      with_commas(*v) + " bytes, " + w + ")";
          break;
        }
      }
      if(!request.has_value())
        continue;
    }
    for(const auto &store : s0.stores)
    {
      if(store.kind != perf_memory_fatet::kindt::STORE)
        continue;
      const auto dot = store.key.rfind('.');
      if(dot == std::string::npos || store.key.rfind("global:", 0) == 0)
        continue;
      const auto tag = tags_by_name.find(store.key.substr(0, dot));
      if(tag == tags_by_name.end())
        continue;
      const member_keyt key{tag->second, store.key.substr(dot + 1)};
      if(!char_pointer_member(key))
        continue;
      const auto w = writes.find(key);
      if(
        w == writes.end() ||
        (w->second.string_copies == 0 && w->second.formatted == 0))
      {
        continue;
      }
      ++candidates;
      candidatet c;
      c.pattern = "L-cap";
      c.allocator = as_string(family_of(s0));
      c.bytes_before = perf_allocated_bytes(family_of(s0), *request);
      c.bytes_after = perf_allocated_bytes(family_of(s0), 32);
      c.saving = c.bytes_before - c.bytes_after;
      c.site = s0.id;
      c.instances = instances(s0.id, {});
      c.score = static_cast<double>(c.saving.to_ulong()) * c.instances.count;
      auto entry = best.find(key);
      if(entry == best.end() || c.score > entry->second.score)
      {
        best[key] = c;
        sizes[key] = size_text;
      }
      break;
    }
  }
  for(const auto &entry : best)
  {
    const perf_type_layoutt *layout = facts.layout(entry.first.first);
    if(layout == nullptr)
      continue;
    double factor = 1;
    std::vector<std::string> notes = type_notes(*layout, factor);
    notes.push_back(
      "member " + id2string(entry.first.second) + ": " +
      writes[entry.first].text());
    const perf_allocation_sitet &s = site(*entry.second.site);
    const std::string operation = "reserve to maximum: " + sizes[entry.first] +
                                  " allocated for the "
                                  "string member " +
                                  layout->name + "." +
                                  id2string(entry.first.second);
    const std::string fix =
      "allocate the string to fit (strdup, or grow on demand) instead of "
      "reserving the maximum; the saving assumes strings of 32 bytes";
    json_objectt details;
    details["member"] = json_stringt{entry.first.second};
    details["reserve"] = json_stringt{sizes[entry.first]};
    perf_findingt finding;
    make_finding(
      *layout,
      entry.second,
      &s,
      operation,
      fix,
      notes,
      factor,
      std::move(details),
      finding);
    findings.push_back(std::move(finding));
  }
}

void layout_detectort::pmax_findings(std::vector<perf_findingt> &findings)
{
  struct groupt
  {
    std::vector<std::size_t> sites;
    pmax_choicet pmax;
    mp_integer slot_bytes = 0;
    bool unknown_bytes = false;
  };
  std::map<std::pair<irep_idt, std::string>, groupt> groups;
  for(const auto &s : facts.sites())
  {
    // the sites in allocation wrappers: their calls are sites of their own
    if(s.pmax.empty() || !s.in_wrapper.empty())
      continue;
    const auto c = choose_pmax(s);
    if(!c.has_value())
      continue;
    groupt &g = groups[{s.function, c->leaf}];
    if(g.sites.empty() || (c->strong && !g.pmax.strong))
      g.pmax = *c;
    g.sites.push_back(s.id);
    if(c->slot_bytes.has_value())
      g.slot_bytes += *c->slot_bytes;
    else
      g.unknown_bytes = true;
  }
  for(auto &entry : groups)
  {
    groupt &g = entry.second;
    ++candidates;
    const perf_allocation_sitet &first = site(g.sites.front());
    const pmax_choicet &p = g.pmax;
    candidatet c;
    c.pattern = "P-max";
    c.site = first.id;
    const mp_integer slot = g.slot_bytes > 0 ? g.slot_bytes : mp_integer{8};
    c.bytes_before = slot;
    c.bytes_after = 0;
    c.saving = slot;
    c.instances.count = p.value;
    c.instances.grows = p.strong;
    c.instances.text = "one slot per unit of " + p.text() + " in the " +
                       p.pmax.in + ": " + p.value_text + ", per " +
                       (first.scope.empty() ? "process" : first.scope);
    const double total = static_cast<double>(slot.to_ulong()) * p.value;
    perf_type_layoutt none;
    if(first.tag.has_value())
    {
      if(const perf_type_layoutt *l = facts.layout(*first.tag))
        none = *l;
    }
    if(none.file.empty())
    {
      none.file = id2string(first.at->source_location().get_file());
      none.line = id2string(first.at->source_location().get_line());
      none.name = first.tag.has_value()
                    ? id2string(*first.tag)
                    : perf_aspace_display_name(first.function);
      none.abi = perf_abi_statust::SOURCE;
    }
    double factor = 1;
    std::vector<std::string> notes;
    for(std::size_t i = 1; i < g.sites.size() && i < 8; ++i)
    {
      const perf_allocation_sitet &o = site(g.sites[i]);
      notes.push_back(
        "also sized by " + p.text() + ": " + o.allocator + " at " + o.location +
        (o.size_text.empty() ? std::string{} : " (" + o.size_text + ")"));
    }
    if(g.sites.size() > 8)
    {
      notes.push_back(
        "and " + std::to_string(g.sites.size() - 8) + " more sites");
    }
    if(g.unknown_bytes)
    {
      notes.push_back(
        "the bytes per slot of some sites are not known (8 assumed where "
        "none is)");
    }
    if(first.scope == "thread")
      notes.push_back("per thread: the memory is multiplied by the threads");
    notes.push_back(
      "in a process-per-connection server, per-process memory is per "
      "connection, so the total grows with the connections times the "
      "maximum");
    if(
      !first.one_off && !first.evidence.empty() &&
      !first.evidence.front().setup)
    {
      notes.push_back(
        "allocated after start-up as well (" + first.evidence.front().text +
        ")");
    }
    perf_findingt finding;
    json_objectt details;
    details["maximum"] = json_stringt{p.leaf};
    details["source"] = json_stringt{p.pmax.source};
    details["in"] = json_stringt{p.pmax.in};
    details["via"] = json_stringt{p.pmax.via};
    details["scope"] = json_stringt{first.scope};
    details["slotBytes"] = json_numbert{integer2string(slot)};
    details["sites"] = json_numbert{std::to_string(g.sites.size())};
    const std::string operation =
      std::to_string(g.sites.size()) + " allocation" +
      (g.sites.size() == 1 ? "" : "s") + " in " +
      perf_aspace_display_name(first.function) + " sized by " + p.text() +
      ": " + with_commas(slot) + " bytes per slot, " + with_commas(total) +
      " bytes at " + with_commas(p.value) + " slots";
    const std::string fix =
      "allocate the per-slot state when a slot is used (on accept or "
      "connect), or grow the table on demand, instead of preallocating it "
      "for the maximum";
    make_finding(
      none,
      c,
      &first,
      operation,
      fix,
      notes,
      factor,
      std::move(details),
      finding);
    // the size category of a preallocation: a maximum whose value is
    // known (a default in the model) by the total at that value; a
    // descriptor limit or a maximum of unknown value by the bytes per slot
    perf_size_gatet &size = *finding.size;
    if(p.strong && p.known)
    {
      size.category = total >= 1048576 ? perf_size_categoryt::LARGE
                      : slot >= 64 || total >= 65536
                        ? perf_size_categoryt::UNKNOWN
                        : perf_size_categoryt::SMALL;
      size.reason = size.category == perf_size_categoryt::LARGE
                      ? ""
                      : "under 1 MiB at the default " + with_commas(p.value) +
                          " (larger where it is configured higher)";
    }
    else if(p.strong)
    {
      size.category =
        slot >= 64 ? perf_size_categoryt::LARGE : perf_size_categoryt::UNKNOWN;
      size.reason = size.category == perf_size_categoryt::LARGE
                      ? ""
                      : "under 64 bytes per slot: the total depends on the "
                        "configured limit";
    }
    else
    {
      size.category = total >= 65536 ? perf_size_categoryt::UNKNOWN
                                     : perf_size_categoryt::SMALL;
      size.reason =
        "a configured value, not a descriptor limit or a "
        "variable named for a maximum";
    }
    finding.size_expression =
      with_commas(slot) + " bytes per slot x " + with_commas(p.value) +
      " slots (nominal) = " + with_commas(total) + " bytes per " +
      (first.scope.empty() ? "process" : first.scope);
    size.saving = "up to " + with_commas(slot) + " bytes per unused slot";
    size.work = with_commas(slot) + " bytes per slot";
    findings.push_back(std::move(finding));
  }
}

void layout_detectort::operator()(
  std::vector<perf_findingt> &findings,
  std::vector<perf_findingt> &dropped)
{
  scan();
  compute_unreached();
  for(const auto &entry : facts.layouts())
    layout_findings(entry.second, findings, dropped);
  reserve_findings(findings);
  pmax_findings(findings);
}
} // namespace

void perf_layout_findings(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const perf_function_pointerst &function_pointers,
  const perf_summary_databaset &database,
  const std::optional<std::set<irep_idt>> &exported,
  const perf_layout_optionst &options,
  std::vector<perf_findingt> &findings,
  std::vector<perf_findingt> &dropped,
  messaget &log)
{
  perf_memory_facts_optionst memory_options;
  memory_options.loop_bounds = false;
  memory_options.trip_count_seconds = options.trip_count_seconds;
  memory_options.client_loops_file = options.client_loops_file;
  memory_options.installed_headers = options.installed_headers;
  perf_memory_factst facts{
    goto_model, ns, function_pointers, database, exported, memory_options, log};
  layout_detectort detector{
    goto_model,
    ns,
    facts,
    perf_memory_string_representations(
      goto_model, ns, function_pointers, exported),
    exported};
  const std::size_t before = findings.size();
  const std::size_t dropped_before = dropped.size();
  detector(findings, dropped);
  log.status() << "perf-findings: layout: " << facts.layouts().size()
               << " struct types, " << facts.sites().size()
               << " allocation sites, " << detector.candidates
               << " candidates, " << detector.trip_counts << " trip counts, "
               << findings.size() - before << " L findings, "
               << dropped.size() - dropped_before << " dropped"
               << messaget::eom;
}

void perf_layout_rank(std::vector<perf_findingt> &findings)
{
  std::stable_partition(
    findings.begin(),
    findings.end(),
    [](const perf_findingt &f) { return f.finding_class != "L"; });
  const auto first = std::find_if(
    findings.begin(),
    findings.end(),
    [](const perf_findingt &f) { return f.finding_class == "L"; });
  std::stable_sort(
    first,
    findings.end(),
    [](const perf_findingt &a, const perf_findingt &b)
    { return a.score > b.score; });
}
