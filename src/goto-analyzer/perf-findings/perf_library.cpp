/*******************************************************************\

Module: Performance findings: knowledge about library functions

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: knowledge about library functions
///
/// The tables in this file describe C library functions (ISO C, POSIX,
/// glibc, gnulib, GLib and libxml2) that the detectors
/// need to know about. Functions whose bodies are part of the analysed goto
/// model are summarised from their bodies instead, unless they appear here.
///
/// The functions listed as traversals are the read-only functions whose cost
/// is linear in the size of an argument. For the C library functions this
/// agrees with the cost model of `goto-instrument --cost-instrument`
/// (cost_library_summaries.cpp): their models in src/ansi-c/library are
/// byte-wise loops over the argument (strlen, strcmp, memchr, ...), and
/// strstr is linear in the haystack.

#include "perf_library.h"

#include <map>

bool perf_effectst::join(const perf_effectst &other)
{
  bool changed = false;
  auto set = [&changed](bool &dest, bool src)
  {
    if(src && !dest)
    {
      dest = true;
      changed = true;
    }
  };
  set(io, other.io);
  set(allocates, other.allocates);
  set(unknown, other.unknown);
  set(untyped_writes_anywhere, other.untyped_writes_anywhere);
  for(const auto index : other.written_arguments)
    changed |= written_arguments.insert(index).second;
  if(written_fields.count(perf_fieldt::any()) == 0)
  {
    for(const auto &field : other.written_fields)
      changed |= written_fields.insert(field).second;
    if(
      written_fields.size() > max_written_fields ||
      written_fields.count(perf_fieldt::any()) != 0)
    {
      written_fields = {perf_fieldt::any()};
    }
  }
  for(const auto &global : other.written_globals)
    changed |= written_globals.insert(global).second;
  if(
    other.written_arguments_from.has_value() &&
    (!written_arguments_from.has_value() ||
     *other.written_arguments_from < *written_arguments_from))
  {
    written_arguments_from = other.written_arguments_from;
    changed = true;
  }
  return changed;
}

/// The name under which \p name is described in the tables: libxml2 and
/// libxslt call their own exported functions through `name__internal_alias`
/// (elfgcchack.h), which is the same function.
static irep_idt canonical(const irep_idt &name)
{
  static const std::string suffix = "__internal_alias";
  const std::string &s = id2string(name);
  if(
    s.size() > suffix.size() &&
    s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0)
  {
    return s.substr(0, s.size() - suffix.size());
  }
  return name;
}

using traversal_mapt = std::map<irep_idt, perf_traversalt>;

static const traversal_mapt &traversals()
{
  using argt = perf_traversed_argumentt;
  const std::optional<std::size_t> none;
  // clang-format off
  static const traversal_mapt map = {
    // Linear scans of a zero-terminated string or a bounded array.
    {"strlen", {{argt{0, none}}, false, false}},
    {"__builtin_strlen", {{argt{0, none}}, false, false}},
    {"strnlen", {{argt{0, 1}}, false, false}},
    {"wcslen", {{argt{0, none}}, false, false}},
    {"wcsnlen", {{argt{0, 1}}, false, false}},
    {"strchr", {{argt{0, none}}, false, false}},
    {"__builtin_strchr", {{argt{0, none}}, false, false}},
    {"strrchr", {{argt{0, none}}, false, false}},
    {"__builtin_strrchr", {{argt{0, none}}, false, false}},
    {"strchrnul", {{argt{0, none}}, false, false}},
    {"rawmemchr", {{argt{0, none}}, false, false}},
    {"wcschr", {{argt{0, none}}, false, false}},
    {"wcsrchr", {{argt{0, none}}, false, false}},
    {"memchr", {{argt{0, 2}}, false, false}},
    {"__builtin_memchr", {{argt{0, 2}}, false, false}},
    {"memrchr", {{argt{0, 2}}, false, false}},
    {"strstr", {{argt{0, none}}, false, false}},
    {"__builtin_strstr", {{argt{0, none}}, false, false}},
    {"strcasestr", {{argt{0, none}}, false, false}},
    {"wcsstr", {{argt{0, none}}, false, false}},
    {"memmem", {{argt{0, 1}}, false, false}},
    {"strpbrk", {{argt{0, none}, argt{1, none}}, false, false}},
    {"__builtin_strpbrk", {{argt{0, none}, argt{1, none}}, false, false}},
    {"strspn", {{argt{0, none}, argt{1, none}}, false, false}},
    {"__builtin_strspn", {{argt{0, none}, argt{1, none}}, false, false}},
    {"strcspn", {{argt{0, none}, argt{1, none}}, false, false}},
    {"__builtin_strcspn", {{argt{0, none}, argt{1, none}}, false, false}},
    // Comparisons: only redundant if all arguments are invariant.
    {"strcmp", {{argt{0, none}, argt{1, none}}, true, false}},
    {"__builtin_strcmp", {{argt{0, none}, argt{1, none}}, true, false}},
    {"strncmp", {{argt{0, 2}, argt{1, 2}}, true, false}},
    {"__builtin_strncmp", {{argt{0, 2}, argt{1, 2}}, true, false}},
    {"strcasecmp", {{argt{0, none}, argt{1, none}}, true, false}},
    {"strncasecmp", {{argt{0, 2}, argt{1, 2}}, true, false}},
    {"strcoll", {{argt{0, none}, argt{1, none}}, true, false}},
    {"strverscmp", {{argt{0, none}, argt{1, none}}, true, false}},
    {"wcscmp", {{argt{0, none}, argt{1, none}}, true, false}},
    {"memcmp", {{argt{0, 2}, argt{1, 2}}, true, false}},
    {"__builtin_memcmp", {{argt{0, 2}, argt{1, 2}}, true, false}},
    {"bcmp", {{argt{0, 2}, argt{1, 2}}, true, false}},
    // GLib
    {"g_strcmp0", {{argt{0, none}, argt{1, none}}, true, false}},
    {"g_str_equal", {{argt{0, none}, argt{1, none}}, true, false}},
    {"g_strv_length", {{argt{0, none}}, false, false}},
    {"g_utf8_strlen", {{argt{0, none}}, false, false}},
    {"g_list_length", {{argt{0, none}}, false, true}},
    {"g_slist_length", {{argt{0, none}}, false, true}},
    {"g_list_last", {{argt{0, none}}, false, true}},
    {"g_slist_last", {{argt{0, none}}, false, true}},
    {"g_list_nth", {{argt{0, none}}, false, true}},
    {"g_slist_nth", {{argt{0, none}}, false, true}},
    {"g_list_nth_data", {{argt{0, none}}, false, true}},
    {"g_slist_nth_data", {{argt{0, none}}, false, true}},
    {"g_list_find", {{argt{0, none}}, false, true}},
    {"g_slist_find", {{argt{0, none}}, false, true}},
    {"g_list_index", {{argt{0, none}}, false, true}},
    {"g_slist_index", {{argt{0, none}}, false, true}},
    {"g_list_position", {{argt{0, none}}, false, true}},
    {"g_slist_position", {{argt{0, none}}, false, true}},
    // libxml2
    {"xmlStrlen", {{argt{0, none}}, false, false}},
    {"xmlUTF8Strlen", {{argt{0, none}}, false, false}},
    {"xmlStrchr", {{argt{0, none}}, false, false}},
    {"xmlStrstr", {{argt{0, none}}, false, false}},
    {"xmlStrcasestr", {{argt{0, none}}, false, false}},
    {"xmlStrEqual", {{argt{0, none}, argt{1, none}}, true, false}},
    {"xmlStrcmp", {{argt{0, none}, argt{1, none}}, true, false}},
    {"xmlStrncmp", {{argt{0, 2}, argt{1, 2}}, true, false}},
    {"xmlStrcasecmp", {{argt{0, none}, argt{1, none}}, true, false}},
    {"xmlStrncasecmp", {{argt{0, 2}, argt{1, 2}}, true, false}},
  };
  // clang-format on
  return map;
}

const perf_traversalt *perf_library_traversal(const irep_idt &name)
{
  const auto &map = traversals();
  const auto entry = map.find(canonical(name));
  return entry == map.end() ? nullptr : &entry->second;
}

/// Shorthands for building effect descriptions.
static perf_effectst pure()
{
  return {};
}

static perf_effectst io()
{
  perf_effectst e;
  e.io = true;
  return e;
}

static perf_effectst alloc()
{
  perf_effectst e;
  e.allocates = true;
  return e;
}

static perf_effectst writes(std::set<std::size_t> args)
{
  perf_effectst e;
  e.written_arguments = std::move(args);
  return e;
}

static perf_effectst writes_from(std::size_t from)
{
  perf_effectst e;
  e.written_arguments_from = from;
  return e;
}

static perf_effectst unknown()
{
  perf_effectst e;
  e.unknown = true;
  return e;
}

static perf_effectst operator|(perf_effectst a, const perf_effectst &b)
{
  a.join(b);
  return a;
}

std::optional<perf_effectst> perf_library_effects(const irep_idt &name)
{
  if(perf_library_traversal(name) != nullptr)
    return pure();

  // clang-format off
  static const std::map<irep_idt, perf_effectst> map = {
    // Pure functions (no effect visible to the caller).
    {"abs", pure()}, {"labs", pure()}, {"llabs", pure()},
    {"toupper", pure()}, {"tolower", pure()},
    {"towupper", pure()}, {"towlower", pure()},
    {"isalpha", pure()}, {"isalnum", pure()}, {"isdigit", pure()},
    {"isxdigit", pure()}, {"isspace", pure()}, {"isupper", pure()},
    {"islower", pure()}, {"isprint", pure()}, {"ispunct", pure()},
    {"iscntrl", pure()}, {"isgraph", pure()}, {"isblank", pure()},
    {"iswspace", pure()}, {"iswalpha", pure()}, {"iswalnum", pure()},
    {"iswdigit", pure()}, {"iswprint", pure()}, {"wcwidth", pure()},
    {"btowc", pure()}, {"wctob", pure()},
    {"__ctype_b_loc", pure()}, {"__ctype_toupper_loc", pure()},
    {"__ctype_tolower_loc", pure()}, {"__errno_location", pure()},
    {"__builtin_expect", pure()}, {"__builtin_object_size", pure()},
    {"__builtin_dynamic_object_size", pure()},
    {"__builtin_constant_p", pure()}, {"__builtin_clz", pure()},
    {"__builtin_clzl", pure()}, {"__builtin_clzll", pure()},
    {"__builtin_ctz", pure()}, {"__builtin_ctzl", pure()},
    {"__builtin_ctzll", pure()}, {"__builtin_popcount", pure()},
    {"__builtin_popcountl", pure()}, {"__builtin_popcountll", pure()},
    {"__builtin_bswap16", pure()}, {"__builtin_bswap32", pure()},
    {"__builtin_bswap64", pure()},
    {"htons", pure()}, {"htonl", pure()}, {"ntohs", pure()},
    {"ntohl", pure()}, {"getenv", pure()}, {"secure_getenv", pure()},
    {"atoi", pure()}, {"atol", pure()}, {"atoll", pure()},
    {"dcgettext", pure()}, {"gettext", pure()}, {"dgettext", pure()},
    {"ngettext", pure()}, {"dcngettext", pure()},
    {"c_isdigit", pure()}, {"c_isspace", pure()}, {"c_isalpha", pure()},
    {"c_isalnum", pure()}, {"c_isupper", pure()}, {"c_islower", pure()},
    {"c_toupper", pure()}, {"c_tolower", pure()}, {"c_isxdigit", pure()},
    {"c_isprint", pure()}, {"c_iscntrl", pure()}, {"c_ispunct", pure()},
    {"g_ascii_tolower", pure()}, {"g_ascii_toupper", pure()},
    {"g_str_hash", pure()}, {"g_direct_hash", pure()},
    {"g_unichar_isspace", pure()}, {"g_utf8_get_char", pure()},
    {"g_utf8_next_char", pure()},
    // Reads and writes through arguments.
    {"strtol", writes({1})}, {"strtoul", writes({1})},
    {"strtoll", writes({1})}, {"strtoull", writes({1})},
    {"strtod", writes({1})}, {"strtof", writes({1})},
    {"strtoimax", writes({1})}, {"strtoumax", writes({1})},
    {"__isoc23_strtol", writes({1})}, {"__isoc23_strtoul", writes({1})},
    {"__isoc23_strtoll", writes({1})}, {"__isoc23_strtoull", writes({1})},
    {"memcpy", writes({0})}, {"memmove", writes({0})},
    {"memset", writes({0})}, {"bzero", writes({0})},
    {"explicit_bzero", writes({0})}, {"memccpy", writes({0})},
    {"mempcpy", writes({0})}, {"__builtin_memcpy", writes({0})},
    {"__builtin_memmove", writes({0})}, {"__builtin_memset", writes({0})},
    {"__builtin___memcpy_chk", writes({0})},
    {"__builtin___memmove_chk", writes({0})},
    {"__builtin___memset_chk", writes({0})},
    {"__builtin___mempcpy_chk", writes({0})},
    {"__memcpy_chk", writes({0})}, {"__memmove_chk", writes({0})},
    {"__memset_chk", writes({0})},
    {"strcpy", writes({0})}, {"strncpy", writes({0})},
    {"stpcpy", writes({0})}, {"stpncpy", writes({0})},
    {"strcat", writes({0})}, {"strncat", writes({0})},
    {"strlcpy", writes({0})}, {"strlcat", writes({0})},
    {"wcscpy", writes({0})}, {"wcscat", writes({0})},
    {"wcsncat", writes({0})}, {"wmemcpy", writes({0})},
    {"wmemset", writes({0})},
    {"__builtin_strcpy", writes({0})}, {"__builtin_strncpy", writes({0})},
    {"__builtin_strcat", writes({0})}, {"__builtin_strncat", writes({0})},
    {"__builtin_stpcpy", writes({0})},
    {"__builtin___strcpy_chk", writes({0})},
    {"__builtin___strncpy_chk", writes({0})},
    {"__builtin___stpcpy_chk", writes({0})},
    {"__builtin___stpncpy_chk", writes({0})},
    {"__builtin___strcat_chk", writes({0})},
    {"__builtin___strncat_chk", writes({0})},
    {"__strcpy_chk", writes({0})}, {"__strcat_chk", writes({0})},
    {"__strncpy_chk", writes({0})}, {"__strncat_chk", writes({0})},
    {"__stpcpy_chk", writes({0})},
    {"sprintf", writes({0})}, {"snprintf", writes({0})},
    {"vsprintf", writes({0})}, {"vsnprintf", writes({0})},
    {"__builtin_sprintf", writes({0})}, {"__builtin_snprintf", writes({0})},
    {"__builtin___sprintf_chk", writes({0})},
    {"__builtin___snprintf_chk", writes({0})},
    {"__builtin___vsprintf_chk", writes({0})},
    {"__builtin___vsnprintf_chk", writes({0})},
    {"__sprintf_chk", writes({0})}, {"__snprintf_chk", writes({0})},
    {"__vsprintf_chk", writes({0})}, {"__vsnprintf_chk", writes({0})},
    {"sscanf", writes_from(2)}, {"__isoc99_sscanf", writes_from(2)},
    {"__isoc23_sscanf", writes_from(2)},
    {"strtok", writes({0})}, {"strtok_r", writes({0, 2})},
    {"strsep", writes({0})},
    {"time", writes({0})}, {"gettimeofday", writes({0, 1})},
    {"clock_gettime", writes({1})},
    {"stat", writes({1})}, {"lstat", writes({1})}, {"fstat", writes({1})},
    {"fstatat", writes({2})},
    // Input/output that does not write memory of the caller.
    {"printf", io()}, {"fprintf", io()}, {"vprintf", io()},
    {"vfprintf", io()}, {"dprintf", io()}, {"__printf_chk", io()},
    {"__fprintf_chk", io()}, {"__vfprintf_chk", io()},
    {"__vprintf_chk", io()}, {"__dprintf_chk", io()},
    {"puts", io()}, {"fputs", io()}, {"fputc", io()}, {"putc", io()},
    {"putchar", io()}, {"fputs_unlocked", io()}, {"fputc_unlocked", io()},
    {"putc_unlocked", io()}, {"putchar_unlocked", io()},
    {"fwrite", io()}, {"fwrite_unlocked", io()}, {"write", io()},
    {"fflush", io()}, {"fflush_unlocked", io()}, {"perror", io()},
    {"syslog", io()}, {"vsyslog", io()}, {"__syslog_chk", io()},
    {"error", io()}, {"warn", io()}, {"warnx", io()},
    {"g_print", io()}, {"g_printerr", io()}, {"g_log", io()},
    {"g_return_if_fail_warning", io()},
    // Input that writes through an argument.
    {"fgets", io() | writes({0})}, {"fgets_unlocked", io() | writes({0})},
    {"__fgets_chk", io() | writes({0})},
    {"read", io() | writes({1})}, {"__read_chk", io() | writes({1})},
    {"fread", io() | writes({0})}, {"fread_unlocked", io() | writes({0})},
    {"__fread_chk", io() | writes({0})},
    {"getline", io() | alloc() | writes({0, 1})},
    {"getdelim", io() | alloc() | writes({0, 1})},
    {"getc", io()}, {"fgetc", io()}, {"getchar", io()},
    {"getc_unlocked", io()}, {"getchar_unlocked", io()},
    // Allocation. free and realloc invalidate their argument, which counts as
    // a write.
    {"malloc", alloc()}, {"calloc", alloc()},
    {"free", alloc() | writes({0})}, {"realloc", alloc() | writes({0})},
    {"reallocarray", alloc() | writes({0})},
    {"strdup", alloc()}, {"strndup", alloc()},
    {"__builtin_alloca", alloc()},
    {"xmalloc", alloc()}, {"xcalloc", alloc()}, {"xzalloc", alloc()},
    {"xstrdup", alloc()}, {"xmemdup", alloc()}, {"ximalloc", alloc()},
    {"xrealloc", alloc() | writes({0})},
    {"xnrealloc", alloc() | writes({0})},
    {"xreallocarray", alloc() | writes({0})},
    {"xireallocarray", alloc() | writes({0})},
    {"ireallocarray", alloc() | writes({0})},
    {"xirealloc", alloc() | writes({0})},
    {"x2realloc", alloc() | writes({0, 1})},
    {"x2nrealloc", alloc() | writes({0, 1})},
    {"xpalloc", alloc() | writes({0, 1})},
    {"xmlRealloc", alloc() | writes({0})},
    {"rpl_realloc", alloc() | writes({0})},
    {"g_malloc", alloc()}, {"g_malloc0", alloc()}, {"g_new", alloc()},
    {"g_strdup", alloc()}, {"g_strndup", alloc()},
    {"g_strconcat", alloc()},
    {"g_free", alloc() | writes({0})},
    {"g_realloc", alloc() | writes({0})},
    {"g_realloc_n", alloc() | writes({0})},
    {"g_list_append", alloc() | writes({0})},
    {"g_slist_append", alloc() | writes({0})},
    {"g_list_prepend", alloc() | writes({0})},
    {"g_slist_prepend", alloc() | writes({0})},
    {"g_string_append", alloc() | writes({0})},
    {"g_string_append_c", alloc() | writes({0})},
    {"g_string_append_len", alloc() | writes({0})},
    {"g_string_append_printf", alloc() | writes({0})},
    {"xmlStrdup", alloc()}, {"xmlStrndup", alloc()},
    // Allocators called through function pointers (curl, libxml2) or
    // wrappers (OpenSSL, SQLite).
    {"Curl_cmalloc", alloc()}, {"Curl_ccalloc", alloc()},
    {"Curl_cstrdup", alloc()}, {"Curl_cfree", alloc() | writes({0})},
    {"Curl_crealloc", alloc() | writes({0})},
    {"xmlMalloc", alloc()}, {"xmlMallocAtomic", alloc()},
    {"xmlFree", alloc() | writes({0})},
    {"CRYPTO_malloc", alloc()}, {"CRYPTO_zalloc", alloc()},
    {"CRYPTO_strdup", alloc()}, {"CRYPTO_free", alloc() | writes({0})},
    {"CRYPTO_realloc", alloc() | writes({0})},
    {"sqlite3_malloc", alloc()}, {"sqlite3_malloc64", alloc()},
    {"sqlite3Malloc", alloc()}, {"sqlite3_free", alloc() | writes({0})},
    {"xmlStrcat", alloc() | writes({0})},
    {"xmlStrncat", alloc() | writes({0})},
    {"xmlStrncatNew", alloc()},
    // Calls back into user code.
    {"qsort", unknown()}, {"bsearch", unknown()},
  };
  // clang-format on

  const auto entry = map.find(canonical(name));
  if(entry == map.end())
    return {};
  return entry->second;
}

const perf_accumulatort *perf_library_accumulator(const irep_idt &name)
{
  using kindt = perf_accumulationt;
  // clang-format off
  static const std::map<irep_idt, perf_accumulatort> map = {
    {"strcat", {kindt::STRING_APPEND, 0, {}, true}},
    {"strncat", {kindt::STRING_APPEND, 0, {}, true}},
    {"strlcat", {kindt::STRING_APPEND, 0, {}, true}},
    {"wcscat", {kindt::STRING_APPEND, 0, {}, true}},
    {"wcsncat", {kindt::STRING_APPEND, 0, {}, true}},
    {"__builtin_strcat", {kindt::STRING_APPEND, 0, {}, true}},
    {"__builtin_strncat", {kindt::STRING_APPEND, 0, {}, true}},
    {"__builtin___strcat_chk", {kindt::STRING_APPEND, 0, {}, true}},
    {"__builtin___strncat_chk", {kindt::STRING_APPEND, 0, {}, true}},
    {"__strcat_chk", {kindt::STRING_APPEND, 0, {}, true}},
    {"__strncat_chk", {kindt::STRING_APPEND, 0, {}, true}},
    {"xmlStrcat", {kindt::STRING_APPEND, 0, {}}},
    {"xmlStrncat", {kindt::STRING_APPEND, 0, {}}},
    {"g_strconcat", {kindt::STRING_CONCAT_NEW, 0, {}}},
    {"xmlStrncatNew", {kindt::STRING_CONCAT_NEW, 0, {}}},
    {"g_list_append", {kindt::LIST_APPEND, 0, {}}},
    {"g_slist_append", {kindt::LIST_APPEND, 0, {}}},
    {"realloc", {kindt::REALLOC, 0, {1}}},
    {"rpl_realloc", {kindt::REALLOC, 0, {1}}},
    {"reallocarray", {kindt::REALLOC, 0, {1, 2}}},
    {"rpl_reallocarray", {kindt::REALLOC, 0, {1, 2}}},
    {"xrealloc", {kindt::REALLOC, 0, {1}}},
    {"xirealloc", {kindt::REALLOC, 0, {1}}},
    {"xnrealloc", {kindt::REALLOC, 0, {1, 2}}},
    {"xireallocarray", {kindt::REALLOC, 0, {1, 2}}},
    {"ireallocarray", {kindt::REALLOC, 0, {1, 2}}},
    {"xreallocarray", {kindt::REALLOC, 0, {1, 2}}},
    {"g_realloc", {kindt::REALLOC, 0, {1}}},
    {"g_try_realloc", {kindt::REALLOC, 0, {1}}},
    {"g_realloc_n", {kindt::REALLOC, 0, {1, 2}}},
    {"xmlRealloc", {kindt::REALLOC, 0, {1}}},
    {"sqlite3_realloc", {kindt::REALLOC, 0, {1}}},
    {"sqlite3_realloc64", {kindt::REALLOC, 0, {1}}},
    {"sqlite3Realloc", {kindt::REALLOC, 0, {1}}},
    {"Curl_saferealloc", {kindt::REALLOC, 0, {1}}},
    {"Curl_crealloc", {kindt::REALLOC, 0, {1}}},
    {"CRYPTO_realloc", {kindt::REALLOC, 0, {1}}},
  };
  // clang-format on
  const auto entry = map.find(canonical(name));
  return entry == map.end() ? nullptr : &entry->second;
}

std::optional<std::size_t>
perf_library_linear_cost_argument(const irep_idt &name)
{
  // clang-format off
  static const std::map<irep_idt, std::size_t> map = {
    {"memcpy", 2}, {"memmove", 2}, {"memset", 2}, {"memcmp", 2},
    {"bcopy", 2}, {"bzero", 1}, {"explicit_bzero", 1}, {"mempcpy", 2},
    {"strncpy", 2}, {"strndup", 1}, {"stpncpy", 2},
    {"__builtin_memcpy", 2}, {"__builtin_memmove", 2},
    {"__builtin_memset", 2}, {"__builtin_memcmp", 2},
    {"__builtin___memcpy_chk", 2}, {"__builtin___memmove_chk", 2},
    {"__builtin___memset_chk", 2}, {"__builtin___mempcpy_chk", 2},
    {"__memcpy_chk", 2}, {"__memmove_chk", 2}, {"__memset_chk", 2},
    {"__builtin___strncpy_chk", 2}, {"wmemcpy", 2}, {"wmemmove", 2},
    {"wmemset", 2},
  };
  // clang-format on
  const auto entry = map.find(name);
  if(entry == map.end())
    return {};
  return entry->second;
}

const perf_formattert *perf_library_formatter(const irep_idt &name)
{
  // clang-format off
  static const std::map<irep_idt, perf_formattert> map = {
    {"sprintf", {0, 1}},
    {"__builtin_sprintf", {0, 1}},
    {"snprintf", {0, 2}},
    {"__builtin_snprintf", {0, 2}},
    {"__builtin___sprintf_chk", {0, 3}},
    {"__sprintf_chk", {0, 3}},
    {"__builtin___snprintf_chk", {0, 4}},
    {"__snprintf_chk", {0, 4}},
  };
  // clang-format on
  const auto entry = map.find(canonical(name));
  return entry == map.end() ? nullptr : &entry->second;
}

bool perf_library_string_overwrite(const irep_idt &name)
{
  if(perf_library_formatter(name) != nullptr)
    return true;
  // clang-format off
  static const std::set<irep_idt> set = {
    "strcpy", "strncpy", "stpcpy", "strlcpy", "memcpy", "memmove", "memset",
    "bzero", "explicit_bzero", "wcscpy",
    "__builtin_strcpy", "__builtin_strncpy", "__builtin_memcpy",
    "__builtin_memmove", "__builtin_memset", "__builtin___strcpy_chk",
    "__builtin___strncpy_chk", "__builtin___stpcpy_chk",
    "__builtin___memcpy_chk", "__builtin___memmove_chk",
    "__builtin___memset_chk", "__strcpy_chk", "__strncpy_chk",
    "__memcpy_chk", "__memset_chk", "vsprintf", "vsnprintf",
    "__builtin___vsprintf_chk", "__builtin___vsnprintf_chk",
    "__vsprintf_chk", "__vsnprintf_chk",
  };
  // clang-format on
  return set.count(canonical(name)) != 0;
}

const char *as_string(perf_removal_kindt kind)
{
  switch(kind)
  {
  case perf_removal_kindt::BY_VALUE:
    return "by value";
  case perf_removal_kindt::AT_INDEX:
    return "at an index";
  case perf_removal_kindt::FRONT:
    return "at the front";
  case perf_removal_kindt::INSERT:
    return "at an index";
  case perf_removal_kindt::INSERT_FRONT:
    return "at the front";
  }
  return "";
}

const perf_library_removalt *perf_library_removal(const irep_idt &name)
{
  using kindt = perf_removal_kindt;
  auto at = [](kindt kind, std::size_t position)
  { return perf_library_removalt{kind, 0, position, {}, false}; };
  auto front = [](kindt kind)
  { return perf_library_removalt{kind, 0, {}, {}, false}; };
  auto by_value = [](bool list)
  { return perf_library_removalt{kindt::BY_VALUE, 0, {}, 1, list}; };
  // GLib 2: the `_fast` removals move the last item into the gap (constant
  // cost), the doubly linked lists unlink a given link at constant cost
  // (g_list_remove_link, g_list_delete_link); the others move or search.
  static const std::map<irep_idt, perf_library_removalt> map = {
    {"g_ptr_array_remove", by_value(false)},
    {"g_ptr_array_remove_index", at(kindt::AT_INDEX, 1)},
    {"g_ptr_array_remove_range", at(kindt::AT_INDEX, 1)},
    {"g_ptr_array_steal_index", at(kindt::AT_INDEX, 1)},
    {"g_ptr_array_insert", at(kindt::INSERT, 1)},
    {"g_array_remove_index", at(kindt::AT_INDEX, 1)},
    {"g_array_remove_range", at(kindt::AT_INDEX, 1)},
    {"g_array_insert_vals", at(kindt::INSERT, 1)},
    {"g_array_prepend_vals", front(kindt::INSERT_FRONT)},
    {"g_byte_array_remove_index", at(kindt::AT_INDEX, 1)},
    {"g_byte_array_remove_range", at(kindt::AT_INDEX, 1)},
    {"g_byte_array_prepend", front(kindt::INSERT_FRONT)},
    {"g_string_erase", at(kindt::AT_INDEX, 1)},
    {"g_string_insert", at(kindt::INSERT, 1)},
    {"g_string_insert_c", at(kindt::INSERT, 1)},
    {"g_string_insert_len", at(kindt::INSERT, 1)},
    {"g_string_insert_unichar", at(kindt::INSERT, 1)},
    {"g_string_prepend", front(kindt::INSERT_FRONT)},
    {"g_string_prepend_c", front(kindt::INSERT_FRONT)},
    {"g_string_prepend_len", front(kindt::INSERT_FRONT)},
    {"g_string_prepend_unichar", front(kindt::INSERT_FRONT)},
    {"g_list_remove", by_value(true)},
    {"g_list_remove_all", by_value(true)},
    {"g_slist_remove", by_value(true)},
    {"g_slist_remove_all", by_value(true)},
    {"g_slist_remove_link", by_value(true)},
    {"g_slist_delete_link", by_value(true)},
    {"g_queue_remove", by_value(true)},
    {"g_queue_remove_all", by_value(true)},
  };
  const auto entry = map.find(canonical(name));
  return entry == map.end() ? nullptr : &entry->second;
}

bool perf_library_memmove(const irep_idt &name)
{
  static const std::set<irep_idt> set = {
    "memmove", "__builtin_memmove", "__builtin___memmove_chk", "__memmove_chk"};
  return set.count(canonical(name)) != 0;
}
