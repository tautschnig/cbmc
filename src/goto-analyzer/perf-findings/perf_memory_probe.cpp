/*******************************************************************\

Module: Performance findings: memory-inefficiency probe

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: memory-inefficiency probe

#include "perf_memory_probe.h"

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/expr_util.h>
#include <util/json.h>
#include <util/message.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/std_types.h>
#include <util/string_constant.h>
#include <util/symbol.h>

#include <goto-programs/goto_model.h>

#include <analyses/natural_loops.h>
#include <ansi-c/padding.h>

#include "perf_address_space.h"
#include "perf_function_pointers.h"
#include "perf_util.h"

#include <algorithm>
#include <deque>
#include <map>
#include <ostream>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace
{
using targett = goto_programt::const_targett;

/// \return \p json printed on one line (whitespace outside strings dropped)
std::string one_line(const jsont &json)
{
  std::ostringstream s;
  s << json;
  const std::string text = s.str();
  std::string result;
  bool in_string = false;
  bool escaped = false;
  for(const char c : text)
  {
    if(in_string)
    {
      result += c;
      if(escaped)
        escaped = false;
      else if(c == '\\')
        escaped = true;
      else if(c == '"')
        in_string = false;
    }
    else if(c == '"')
    {
      in_string = true;
      result += c;
    }
    else if(c != ' ' && c != '\n' && c != '\t')
      result += c;
  }
  return result;
}

/// \return the size of the glibc malloc chunk of a request of \p n bytes on
///   a 64-bit target: the request plus the 8-byte size field, rounded up to
///   16 bytes, and at least 32 bytes (MINSIZE)
mp_integer chunk_size(const mp_integer &n)
{
  const mp_integer c = (n + 23) / 16 * 16;
  return c < 32 ? mp_integer{32} : c;
}

/// \return \p id without goto-cc's `$link<n>` suffix
std::string plain(const irep_idt &id)
{
  return perf_aspace_display_name(id);
}

/// \return true if \p function is one of the functions that goto-cc adds
///   (`__CPROVER_initialize`, ...)
bool is_internal(const irep_idt &function)
{
  return id2string(function).rfind("__CPROVER", 0) == 0;
}

/// \return true if the name of \p function says that it initialises or
///   finalises (perf_aspace_is_init_name) or reads a configuration or the
///   command line (a word config, conf, cfg, settings, option, options,
///   opt, opts, rc, args, argv, getopt, cmdline, usage)
bool is_setup_function(const irep_idt &function)
{
  if(perf_aspace_is_init_name(function))
    return true;
  static const std::set<std::string> words{
    "config",
    "conf",
    "cfg",
    "configuration",
    "settings",
    "option",
    "options",
    "opt",
    "opts",
    "rc",
    "args",
    "argv",
    "getopt",
    "cmdline",
    "usage"};
  for(const auto &w : perf_aspace_name_words(plain(function)))
  {
    if(words.count(w) != 0)
      return true;
  }
  return false;
}

/// \return true if \p type is a character type
bool is_char(const typet &type)
{
  return (type.id() == ID_signedbv || type.id() == ID_unsignedbv) &&
         to_bitvector_type(type).get_width() == 8;
}

/// \return true if \p type is `char *` (any signedness and qualifiers) or
///   an array of characters (or of arrays of characters)
bool is_string_type(const typet &type)
{
  if(type.id() == ID_pointer)
    return is_char(to_pointer_type(type).base_type());
  if(type.id() == ID_array)
  {
    const typet &element = to_array_type(type).element_type();
    return is_char(element) || is_string_type(element);
  }
  return false;
}

/// \return the struct tag that \p type points to, if any
std::optional<irep_idt> pointee_tag(const typet &type)
{
  if(type.id() != ID_pointer)
    return {};
  const typet &base = to_pointer_type(type).base_type();
  if(base.id() != ID_struct_tag)
    return {};
  return to_struct_tag_type(base).get_identifier();
}

/// An allocator: the arguments whose product is the size, and whether it
/// allocates from a pool or an arena (no malloc chunk per allocation).
struct allocatort
{
  std::vector<std::size_t> size_arguments;
  bool pool = false;
};

const std::map<std::string, allocatort> &base_allocators()
{
  static const std::map<std::string, allocatort> table{
    {"malloc", {{0}}},
    {"calloc", {{0, 1}}},
    {"valloc", {{0}}},
    {"aligned_alloc", {{1}}},
    {"memalign", {{1}}},
    {"g_malloc", {{0}}},
    {"g_malloc0", {{0}}},
    {"g_try_malloc", {{0}}},
    {"g_try_malloc0", {{0}}},
    {"g_malloc_n", {{0, 1}}},
    {"g_malloc0_n", {{0, 1}}},
    {"g_try_malloc_n", {{0, 1}}},
    {"g_try_malloc0_n", {{0, 1}}},
    {"g_slice_alloc", {{0}}},
    {"g_slice_alloc0", {{0}}},
    {"xmalloc", {{0}}},
    {"xzalloc", {{0}}},
    {"xcalloc", {{0, 1}}},
    {"emalloc", {{0}}},
    {"ecalloc", {{0, 1}}},
    {"CRYPTO_malloc", {{0}}},
    {"CRYPTO_zalloc", {{0}}},
    {"_Znwm", {{0}}},
    {"_Znam", {{0}}},
    {"__new", {{0}}},
    {"__new_array", {{0}}},
    {"apr_palloc", {{1}, true}},
    {"apr_pcalloc", {{1}, true}},
    {"ngx_palloc", {{1}, true}},
    {"ngx_pnalloc", {{1}, true}},
    {"ngx_pcalloc", {{1}, true}},
    {"talloc_named_const", {{1}, true}},
    {"_talloc_zero", {{1}, true}},
    {"_talloc_array", {{1, 2}, true}},
    {"_talloc_zero_array", {{1, 2}, true}},
    {"obstack_alloc", {{1}, true}},
  };
  return table;
}

/// A formatter that writes into a buffer argument.
struct formattert
{
  std::size_t destination;
  /// The format string argument of the printf family.
  std::optional<std::size_t> format;
  const char *kind;
};

const std::map<std::string, formattert> &buffer_formatters()
{
  static const std::map<std::string, formattert> table{
    {"inet_ntop", {2, {}, "ip"}},
    {"getnameinfo", {2, {}, "ip"}},
    {"inet_net_ntop", {3, {}, "ip"}},
    {"ether_ntoa_r", {1, {}, "mac"}},
    {"uuid_unparse", {1, {}, "uuid"}},
    {"uuid_unparse_lower", {1, {}, "uuid"}},
    {"uuid_unparse_upper", {1, {}, "uuid"}},
    {"strftime", {0, {}, "time"}},
    {"sprintf", {0, 1, ""}},
    {"snprintf", {0, 2, ""}},
    {"g_snprintf", {0, 2, ""}},
    {"__sprintf_chk", {0, 3, ""}},
    {"__snprintf_chk", {0, 4, ""}},
    {"__builtin___sprintf_chk", {0, 3, ""}},
    {"__builtin___snprintf_chk", {0, 4, ""}},
  };
  return table;
}

/// A formatter that returns the string: the format string argument of the
/// printf family, and the kind.
struct result_formattert
{
  std::optional<std::size_t> format;
  const char *kind;
};

const std::map<std::string, result_formattert> &result_formatters()
{
  static const std::map<std::string, result_formattert> table{
    {"inet_ntoa", {{}, "ipv4"}},
    {"ether_ntoa", {{}, "mac"}},
    {"g_inet_address_to_string", {{}, "ip"}},
    {"g_strdup_printf", {0, ""}},
  };
  return table;
}

/// Parsers of fixed-width values: the argument parsed and the kind.
const std::map<std::string, std::pair<std::size_t, const char *>> &parsers()
{
  static const std::map<std::string, std::pair<std::size_t, const char *>>
    table{
      {"inet_pton", {1, "ip"}},
      {"inet_addr", {0, "ip"}},
      {"inet_aton", {0, "ip"}},
      {"inet_network", {0, "ip"}},
      {"inet_net_pton", {1, "ip"}},
      {"getaddrinfo", {0, "ip"}},
      {"g_inet_address_new_from_string", {0, "ip"}},
      {"ether_aton", {0, "mac"}},
      {"ether_aton_r", {0, "mac"}},
      {"uuid_parse", {0, "uuid"}},
      {"strptime", {0, "time"}},
      {"atoi", {0, "int"}},
      {"atol", {0, "int"}},
      {"atoll", {0, "int"}},
      {"strtol", {0, "int"}},
      {"strtoul", {0, "int"}},
      {"strtoll", {0, "int"}},
      {"strtoull", {0, "int"}},
      {"strtoimax", {0, "int"}},
      {"strtoumax", {0, "int"}},
      {"__isoc23_strtol", {0, "int"}},
      {"__isoc23_strtoul", {0, "int"}},
      {"__isoc23_strtoll", {0, "int"}},
      {"__isoc23_strtoull", {0, "int"}},
      {"__isoc23_strtoimax", {0, "int"}},
      {"__isoc23_strtoumax", {0, "int"}},
      {"sscanf", {0, "int"}},
      {"__isoc99_sscanf", {0, "int"}},
      {"__isoc23_sscanf", {0, "int"}},
      {"g_ascii_strtoll", {0, "int"}},
      {"g_ascii_strtoull", {0, "int"}},
    };
  return table;
}

bool is_comparison(const std::string &name)
{
  static const std::set<std::string> names{
    "strcmp",
    "strcasecmp",
    "strncmp",
    "strncasecmp",
    "g_strcmp0",
    "g_str_equal",
    "g_ascii_strcasecmp",
    "g_ascii_strncasecmp",
    "__builtin_strcmp",
    "__builtin_strncmp",
    "ap_cstr_casecmp",
    "apr_cstr_casecmp"};
  return names.count(name) != 0;
}

/// Copies of strings or memory: destination and source arguments.
const std::map<std::string, std::pair<std::size_t, std::size_t>> &copies()
{
  static const std::map<std::string, std::pair<std::size_t, std::size_t>> table{
    {"strcpy", {0, 1}},
    {"strncpy", {0, 1}},
    {"strlcpy", {0, 1}},
    {"g_strlcpy", {0, 1}},
    {"stpcpy", {0, 1}},
    {"stpncpy", {0, 1}},
    {"memcpy", {0, 1}},
    {"memmove", {0, 1}},
    {"__strcpy_chk", {0, 1}},
    {"__strncpy_chk", {0, 1}},
    {"__stpcpy_chk", {0, 1}},
    {"__memcpy_chk", {0, 1}},
    {"__memmove_chk", {0, 1}},
    {"__builtin___strcpy_chk", {0, 1}},
    {"__builtin___strncpy_chk", {0, 1}},
    {"__builtin___stpcpy_chk", {0, 1}},
    {"__builtin___memcpy_chk", {0, 1}},
    {"__builtin___memmove_chk", {0, 1}},
    {"__builtin_memcpy", {0, 1}},
    {"__builtin_strcpy", {0, 1}},
  };
  return table;
}

/// Functions that write into their first argument (other than the copies
/// and the formatters).
bool writes_first_argument(const std::string &name)
{
  static const std::set<std::string> names{
    "strcat",
    "strncat",
    "strlcat",
    "g_strlcat",
    "__strcat_chk",
    "__strncat_chk",
    "memset",
    "__memset_chk",
    "__builtin___memset_chk",
    "__builtin_memset",
    "strtok",
    "strtok_r",
    "g_strstrip",
    "g_strchomp",
    "g_strchug",
    "g_strdelimit",
    "g_strcanon",
    "g_strreverse",
    "vsprintf",
    "vsnprintf",
    "__vsprintf_chk",
    "__vsnprintf_chk",
    "fgets",
    "__fgets_chk",
    "fread",
    "__fread_chk",
    "explicit_bzero",
    "bzero",
    "__builtin___strcat_chk"};
  return names.count(name) != 0;
}

/// \return the source argument of a string duplication \p name with
///   \p arguments, if it is one
std::optional<std::size_t>
duplication_source(const std::string &name, const exprt::operandst &arguments)
{
  static const std::map<std::string, std::size_t> table{
    {"strdup", 0},
    {"__strdup", 0},
    {"strndup", 0},
    {"__strndup", 0},
    {"g_strdup", 0},
    {"g_strndup", 0},
    {"xstrdup", 0},
    {"xstrndup", 0},
    {"estrdup", 0},
    {"g_memdup", 0},
    {"g_memdup2", 0},
    {"apr_pstrdup", 1},
    {"apr_pstrndup", 1},
    {"apr_pmemdup", 1},
    {"talloc_strdup", 1},
    {"talloc_strndup", 1},
  };
  const auto entry = table.find(name);
  if(entry != table.end())
  {
    if(entry->second < arguments.size())
      return entry->second;
    return {};
  }
  // other functions named for duplicating a string: the first argument of
  // a character pointer type
  const auto ends_with = [&name](const std::string &suffix)
  {
    return name.size() > suffix.size() &&
           name.compare(name.size() - suffix.size(), suffix.size(), suffix) ==
             0;
  };
  if(ends_with("strdup") || ends_with("strndup"))
  {
    for(std::size_t i = 0; i < arguments.size(); ++i)
    {
      if(is_string_type(arguments[i].type()))
        return i;
    }
  }
  return {};
}

/// Insertions into containers: the container argument, the style and
/// whether the call returns the new head of a list (GList, GSList).
struct insertiont
{
  std::size_t container;
  const char *style;
  bool returns_head = false;
};

const std::map<std::string, insertiont> &insertions()
{
  static const std::map<std::string, insertiont> table{
    {"g_hash_table_insert", {0, "glib-hash"}},
    {"g_hash_table_replace", {0, "glib-hash"}},
    {"g_hash_table_add", {0, "glib-hash"}},
    {"g_tree_insert", {0, "glib-tree"}},
    {"g_tree_replace", {0, "glib-tree"}},
    {"g_tree_insert_node", {0, "glib-tree"}},
    {"g_tree_replace_node", {0, "glib-tree"}},
    {"g_ptr_array_add", {0, "glib-ptr-array"}},
    {"g_ptr_array_insert", {0, "glib-ptr-array"}},
    {"g_ptr_array_extend", {0, "glib-ptr-array"}},
    {"g_array_append_vals", {0, "glib-array"}},
    {"g_array_prepend_vals", {0, "glib-array"}},
    {"g_array_insert_vals", {0, "glib-array"}},
    {"g_queue_push_head", {0, "glib-queue"}},
    {"g_queue_push_tail", {0, "glib-queue"}},
    {"g_queue_push_nth", {0, "glib-queue"}},
    {"g_queue_insert_sorted", {0, "glib-queue"}},
    {"g_queue_push_head_link", {0, "glib-queue"}},
    {"g_queue_push_tail_link", {0, "glib-queue"}},
    {"g_list_append", {0, "glib-list", true}},
    {"g_list_prepend", {0, "glib-list", true}},
    {"g_list_insert", {0, "glib-list", true}},
    {"g_list_insert_sorted", {0, "glib-list", true}},
    {"g_list_insert_before", {0, "glib-list", true}},
    {"g_slist_append", {0, "glib-slist", true}},
    {"g_slist_prepend", {0, "glib-slist", true}},
    {"g_slist_insert", {0, "glib-slist", true}},
    {"g_slist_insert_sorted", {0, "glib-slist", true}},
    {"g_sequence_append", {0, "glib-sequence"}},
    {"g_sequence_prepend", {0, "glib-sequence"}},
    {"g_sequence_insert_sorted", {0, "glib-sequence"}},
    {"apr_hash_set", {0, "apr-hash"}},
    {"apr_array_push", {0, "apr-array"}},
    {"tsearch", {1, "tsearch"}},
  };
  return table;
}

/// Removals from containers: the container argument.
const std::map<std::string, std::size_t> &removals()
{
  static const std::map<std::string, std::size_t> table = []
  {
    std::map<std::string, std::size_t> t;
    for(const char *n :
        {"g_hash_table_remove",
         "g_hash_table_steal",
         "g_hash_table_steal_extended",
         "g_hash_table_remove_all",
         "g_hash_table_steal_all",
         "g_hash_table_foreach_remove",
         "g_hash_table_foreach_steal",
         "g_hash_table_destroy",
         "g_hash_table_unref",
         "g_tree_remove",
         "g_tree_steal",
         "g_tree_destroy",
         "g_tree_unref",
         "g_tree_remove_all",
         "g_ptr_array_remove",
         "g_ptr_array_remove_index",
         "g_ptr_array_remove_index_fast",
         "g_ptr_array_remove_fast",
         "g_ptr_array_remove_range",
         "g_ptr_array_free",
         "g_ptr_array_unref",
         "g_ptr_array_set_size",
         "g_ptr_array_steal",
         "g_ptr_array_steal_index",
         "g_ptr_array_steal_index_fast",
         "g_array_remove_index",
         "g_array_remove_index_fast",
         "g_array_remove_range",
         "g_array_free",
         "g_array_unref",
         "g_array_set_size",
         "g_array_steal",
         "g_queue_pop_head",
         "g_queue_pop_tail",
         "g_queue_pop_nth",
         "g_queue_remove",
         "g_queue_remove_all",
         "g_queue_delete_link",
         "g_queue_unlink",
         "g_queue_clear",
         "g_queue_clear_full",
         "g_queue_free",
         "g_queue_free_full",
         "g_queue_pop_head_link",
         "g_queue_pop_tail_link",
         "g_list_remove",
         "g_list_remove_all",
         "g_list_remove_link",
         "g_list_delete_link",
         "g_list_free",
         "g_list_free_full",
         "g_list_free_1",
         "g_slist_remove",
         "g_slist_remove_all",
         "g_slist_remove_link",
         "g_slist_delete_link",
         "g_slist_free",
         "g_slist_free_full",
         "g_slist_free_1",
         "g_sequence_free",
         "apr_hash_clear",
         "apr_array_clear",
         "apr_array_pop",
         "tdestroy"})
    {
      t.emplace(n, 0);
    }
    t.emplace("tdelete", 1);
    return t;
  }();
  return table;
}

/// \return true if a container passed to \p name is only read (a lookup,
///   an iteration, a size)
bool only_reads_container(const std::string &name)
{
  static const std::set<std::string> names{
    "g_hash_table_lookup",
    "g_hash_table_lookup_extended",
    "g_hash_table_contains",
    "g_hash_table_size",
    "g_hash_table_get_keys",
    "g_hash_table_get_values",
    "g_hash_table_get_keys_as_array",
    "g_hash_table_foreach",
    "g_hash_table_find",
    "g_hash_table_iter_init",
    "g_tree_lookup",
    "g_tree_lookup_extended",
    "g_tree_lookup_node",
    "g_tree_search",
    "g_tree_foreach",
    "g_tree_nnodes",
    "g_tree_height",
    "g_list_find",
    "g_list_find_custom",
    "g_list_length",
    "g_list_nth",
    "g_list_nth_data",
    "g_list_last",
    "g_list_first",
    "g_list_foreach",
    "g_list_index",
    "g_list_position",
    "g_list_copy",
    "g_slist_find",
    "g_slist_find_custom",
    "g_slist_length",
    "g_slist_nth",
    "g_slist_nth_data",
    "g_slist_last",
    "g_slist_foreach",
    "g_slist_index",
    "g_slist_position",
    "g_slist_copy",
    "g_queue_peek_head",
    "g_queue_peek_tail",
    "g_queue_peek_nth",
    "g_queue_get_length",
    "g_queue_find",
    "g_queue_find_custom",
    "g_queue_foreach",
    "g_queue_is_empty",
    "g_ptr_array_find",
    "g_ptr_array_find_with_equal_func",
    "g_ptr_array_foreach",
    "apr_hash_get",
    "apr_hash_count",
    "apr_hash_first",
    "apr_is_empty_array",
    "tfind",
    "twalk"};
  return names.count(name) != 0;
}

/// \return the kind of value that the printf format \p format prints if it
///   has only integer conversions: `ipv4` (four conversions separated by
///   dots), `mac` (six hexadecimal ones separated by colons or dashes), `hex`
///   (only hexadecimal ones), `int`; nothing if it has another conversion
///   (`%s`, `%f`, `%p`, ...) or none
std::optional<std::string> integer_format(const std::string &format)
{
  std::size_t conversions = 0;
  std::size_t hex = 0;
  std::string between;
  for(std::size_t i = 0; i < format.size(); ++i)
  {
    if(format[i] != '%')
    {
      between += format[i];
      continue;
    }
    ++i;
    if(i < format.size() && format[i] == '%')
    {
      between += '%';
      continue;
    }
    while(i < format.size() &&
          std::string{"-+ #0'"}.find(format[i]) != std::string::npos)
    {
      ++i;
    }
    while(i < format.size() && (std::isdigit(format[i]) || format[i] == '*'))
      ++i;
    if(i < format.size() && format[i] == '.')
    {
      ++i;
      while(i < format.size() && (std::isdigit(format[i]) || format[i] == '*'))
        ++i;
    }
    while(i < format.size() &&
          std::string{"hljztLq"}.find(format[i]) != std::string::npos)
    {
      ++i;
    }
    if(i >= format.size())
      return {};
    const char c = format[i];
    if(c == 'x' || c == 'X')
      ++hex;
    else if(c != 'd' && c != 'i' && c != 'u' && c != 'o' && c != 'c')
      return {};
    ++conversions;
  }
  if(conversions == 0)
    return {};
  const auto only = [&between](const std::string &allowed)
  { return between.find_first_not_of(allowed) == std::string::npos; };
  if(conversions == 4 && hex == 0 && only(".") && between.size() == 3)
    return std::string{"ipv4"};
  if(conversions == 6 && hex == 6 && only(":-") && between.size() == 5)
    return std::string{"mac"};
  if(hex == conversions)
    return std::string{"hex"};
  return std::string{"int"};
}

/// A storage location that the probe tracks.
struct keyt
{
  enum class kindt
  {
    FIELD,
    GLOBAL,
    LOCAL,
    LITERAL
  };
  kindt kind = kindt::LOCAL;
  /// `T.c` for a member, `global:name`, `local:id`, or the literal.
  std::string text;
  irep_idt tag;
  irep_idt component;
  /// For a member: the object is reached from a global.
  bool global_rooted = false;
  /// For a global or a local: the symbol.
  irep_idt symbol;
  /// For a local: it is a parameter of the function, with this index.
  std::optional<std::size_t> parameter;

  bool tracked() const
  {
    return kind == kindt::FIELD || kind == kindt::GLOBAL;
  }
};

/// Where a call or allocation is made, and how often.
struct evidencet
{
  /// loop, event-loop, callback, exported, init, none
  std::string kind = "none";
  std::size_t depth = 0;
  std::string where;

  bool per_item() const
  {
    return kind == "loop" || kind == "event-loop" || kind == "callback";
  }
};

struct sitet
{
  irep_idt function;
  targett at;
};

struct allocationt
{
  sitet site;
  std::string allocator;
  bool pool = false;
  bool cpp_new = false;
  std::optional<mp_integer> size;
  std::optional<irep_idt> tag;
  /// The size is a count times the size of the type, with a count that is
  /// not constant.
  bool array = false;
  /// The function frees the pointer it holds.
  bool freed_here = false;
};

/// What the probe records of a string member or global (class R).
struct string_fieldt
{
  std::string type_text;
  irep_idt tag;
  /// The member (for `T.c`) or the global's name.
  irep_idt component;
  std::optional<mp_integer> array_size;
  std::map<std::string, std::size_t> formatted;
  std::vector<sitet> formatted_sites;
  std::map<std::string, std::size_t> parsed;
  std::vector<sitet> parsed_sites;
  std::size_t compared = 0;
  std::size_t compared_with_literal = 0;
  std::vector<sitet> compared_sites;
  std::set<std::string> literals;
  std::size_t literal_stores = 0;
  std::size_t other_stores = 0;
  std::size_t other_uses = 0;
};

struct insertion_sitet
{
  sitet site;
  std::string callee;
  std::string style;
  keyt container;
  /// for lists linked through a member: the node type
  std::optional<irep_idt> node_tag;
};

struct duplication_sitet
{
  sitet site;
  std::string callee;
  keyt source;
  std::optional<keyt> destination;
  /// For an allocation and a copy: the local that holds the allocation.
  std::string fresh_local;
  /// The fresh buffer gets more than one copy (assembled from parts).
  bool assembled = false;
};

/// The probe of one model.
class memory_probet
{
public:
  memory_probet(
    const goto_modelt &goto_model,
    const namespacet &ns,
    const perf_function_pointerst &function_pointers,
    const std::optional<std::set<irep_idt>> &exported)
    : goto_model{goto_model},
      ns{ns},
      function_pointers{function_pointers},
      exported{exported}
  {
  }

  void run(std::ostream &out, messaget &log);

  /// Run the scans of the model and \return the string members and globals
  /// of class R (perf_memory_string_representations).
  std::vector<perf_string_representationt> string_representations();

private:
  /// The scans that run() and string_representations() share.
  void scan();
  /// \return the sub-class of class R of \p f (`roundtrip`, `store-only`,
  ///   `string-enum`), or empty
  static std::string string_sub(const string_fieldt &f);

  const goto_modelt &goto_model;
  const namespacet &ns;
  const perf_function_pointerst &function_pointers;
  const std::optional<std::set<irep_idt>> &exported;
  bool library = false;

  /// typedef names of anonymous struct tags
  std::map<irep_idt, irep_idt> typedefs;
  /// \return the name of the struct tag \p tag: its typedef name if it is
  ///   anonymous, else the tag without `tag-` and `$link<n>`
  std::string tag_name(const irep_idt &tag) const
  {
    const std::string name = plain(tag);
    if(name.find("#anon") != std::string::npos)
    {
      const auto t = typedefs.find(tag);
      if(t != typedefs.end())
        return id2string(t->second);
    }
    const std::size_t at = name.rfind("tag-");
    if(at == 0)
      return name.substr(4);
    return name;
  }

  std::map<irep_idt, std::vector<sitet>> callers;
  std::set<irep_idt> address_taken;
  std::map<irep_idt, std::unordered_map<unsigned, targett>> innermost_cache;
  std::map<irep_idt, evidencet> function_evidence;

  /// allocation wrappers found by the fixpoint
  std::map<std::string, allocatort> wrappers;
  /// functions that return a formatted string, with its kind
  std::map<std::string, std::string> returns_formatted;
  /// functions that write a formatted string into a parameter
  std::map<std::string, std::pair<std::size_t, std::string>> formats_into;

  std::vector<allocationt> allocations;
  std::map<irep_idt, std::vector<std::size_t>> allocations_of;
  std::map<irep_idt, mp_integer> static_instances;
  std::map<std::string, string_fieldt> fields;
  std::vector<insertion_sitet> inserted;
  std::set<std::string> removed;
  std::map<std::string, std::set<std::string>> escapes;
  std::set<irep_idt> unlinked_tags;
  std::vector<duplication_sitet> duplicated;
  std::set<std::string> written;

  /// the locals of the function being scanned that hold formatted strings
  /// (key text to kind), duplicated literals, and aliases of members
  std::map<std::string, std::string> formatted_locals;
  std::set<std::string> literal_locals;
  std::map<irep_idt, keyt> aliases;
  /// locals holding a fresh allocation: key text to allocation index
  std::map<std::string, std::size_t> fresh;
  /// locals holding a duplicated string: key text to duplication index
  std::map<std::string, std::size_t> duplicate_locals;
  /// copies into each fresh local of the function being scanned
  std::map<std::string, std::size_t> copies_into;

  const goto_functiont *body_of(const irep_idt &function) const
  {
    const auto &map = goto_model.goto_functions.function_map;
    const auto entry = map.find(function);
    if(entry == map.end() || !entry->second.body_available())
      return nullptr;
    return &entry->second;
  }

  const symbolt *lookup(const irep_idt &id) const
  {
    const symbolt *symbol = nullptr;
    if(ns.lookup(id, symbol))
      return nullptr;
    return symbol;
  }

  std::string callee_name(const exprt &function) const
  {
    return plain(perf_callee_name(function));
  }

  std::string location(const source_locationt &l) const
  {
    return perf_aspace_location_text(l);
  }

  void collect_calls();
  void note_addresses(const exprt &expr);
  void fixpoint();
  std::optional<allocatort> allocator_of(const std::string &name) const;

  /// \return the key of the object \p x; a local that is an alias of a
  ///   member or global is that member or global if \p follow
  std::optional<keyt>
  object_key(const irep_idt &function, const exprt &x, bool follow = true);
  std::optional<keyt> pointer_key(const irep_idt &function, const exprt &p);
  bool rooted_at_global(const exprt &e) const;

  std::optional<std::string>
  formatter_kind(const std::string &name, const exprt::operandst &arguments);
  std::optional<std::string>
  result_kind(const std::string &name, const exprt::operandst &arguments) const;

  void prepare_function(const irep_idt &function, const goto_programt &body);
  void scan_function(const irep_idt &function, const goto_programt &body);
  void scan_call(const irep_idt &function, targett t);
  void scan_assign(const irep_idt &function, targett t);
  string_fieldt &field(const keyt &key, const typet &type);

  const std::unordered_map<unsigned, targett> &
  innermost(const irep_idt &function);
  bool event_loop(const irep_idt &function, targett header);
  evidencet evidence(const irep_idt &function, targett at);
  const evidencet &evidence_of_function(const irep_idt &function);

  json_objectt site_json(const sitet &site);
  std::optional<mp_integer> size_of(const exprt &size_expr) const;

  void output_layout(std::ostream &out, std::map<std::string, std::size_t> &);
  void
  output_granularity(std::ostream &out, std::map<std::string, std::size_t> &);
  void output_strings(std::ostream &out, std::map<std::string, std::size_t> &);
  void
  output_retention(std::ostream &out, std::map<std::string, std::size_t> &);
  void
  output_duplication(std::ostream &out, std::map<std::string, std::size_t> &);
  /// \return the allocation sites of the struct \p tag, and in
  ///   \p per_item whether one is per item or allocates an array
  json_objectt allocation_summary(const irep_idt &tag, bool &per_item);
};

void memory_probet::note_addresses(const exprt &expr)
{
  if(expr.id() == ID_address_of)
  {
    const exprt &object = to_address_of_expr(expr).object();
    if(object.id() == ID_symbol && object.type().id() == ID_code)
      address_taken.insert(to_symbol_expr(object).get_identifier());
  }
  else if(expr.id() == ID_symbol && expr.type().id() == ID_code)
    address_taken.insert(to_symbol_expr(expr).get_identifier());
  for(const auto &op : expr.operands())
    note_addresses(op);
}

void memory_probet::collect_calls()
{
  const auto &functions = goto_model.goto_functions.function_map;
  const auto main = functions.find("main");
  library = main == functions.end() || !main->second.body_available();
  for(const auto &f : functions)
  {
    if(!f.second.body_available())
      continue;
    const auto &instructions = f.second.body.instructions;
    for(auto t = instructions.begin(); t != instructions.end(); ++t)
    {
      if(t->is_function_call())
      {
        const exprt &function = t->call_function();
        if(function.id() == ID_symbol)
          callers[to_symbol_expr(function).get_identifier()].push_back(
            {f.first, t});
        else if(const auto targets = function_pointers.candidates(function, ns))
        {
          for(const auto &target : *targets)
            callers[target].push_back({f.first, t});
        }
        for(const auto &a : t->call_arguments())
          note_addresses(a);
      }
      else if(t->is_assign())
        note_addresses(t->assign_rhs());
    }
  }
  for(const auto &entry : goto_model.symbol_table.symbols)
  {
    const symbolt &symbol = entry.second;
    if(
      symbol.is_static_lifetime && !symbol.is_type &&
      symbol.type.id() != ID_code && symbol.value.is_not_nil())
    {
      note_addresses(symbol.value);
    }
  }
}

std::optional<allocatort>
memory_probet::allocator_of(const std::string &name) const
{
  const auto &base = base_allocators();
  const auto entry = base.find(name);
  if(entry != base.end())
    return entry->second;
  const auto wrapper = wrappers.find(name);
  if(wrapper != wrappers.end())
    return wrapper->second;
  return {};
}

std::optional<std::string> memory_probet::formatter_kind(
  const std::string &name,
  const exprt::operandst &arguments)
{
  const auto &table = buffer_formatters();
  const auto entry = table.find(name);
  if(entry != table.end())
  {
    const formattert &f = entry->second;
    if(f.destination >= arguments.size())
      return {};
    if(name == "getnameinfo")
    {
      // only with NI_NUMERICHOST in the flags
      if(arguments.size() < 7)
        return {};
      const auto flags = numeric_cast<mp_integer>(skip_typecast(arguments[6]));
      if(!flags.has_value() || (*flags % 2) == 0)
        return {};
      return std::string{"ip"};
    }
    if(name == "inet_ntop" || name == "inet_net_ntop")
    {
      // the address family: AF_INET is 2, AF_INET6 is 10 on Linux
      const auto family = numeric_cast<mp_integer>(skip_typecast(arguments[0]));
      if(family.has_value() && *family == 2)
        return std::string{"ipv4"};
      if(family.has_value() && *family == 10)
        return std::string{"ipv6"};
    }
    if(!f.format.has_value())
      return std::string{f.kind};
    if(*f.format >= arguments.size())
      return {};
    const auto literal = perf_string_literal(arguments[*f.format]);
    if(!literal.has_value())
      return {};
    return integer_format(*literal);
  }
  const auto helper = formats_into.find(name);
  if(helper != formats_into.end() && helper->second.first < arguments.size())
    return helper->second.second;
  return {};
}

std::optional<std::string> memory_probet::result_kind(
  const std::string &name,
  const exprt::operandst &arguments) const
{
  const auto &table = result_formatters();
  const auto entry = table.find(name);
  if(entry != table.end())
  {
    if(!entry->second.format.has_value())
      return std::string{entry->second.kind};
    if(*entry->second.format >= arguments.size())
      return {};
    const auto literal = perf_string_literal(arguments[*entry->second.format]);
    if(!literal.has_value())
      return {};
    return integer_format(*literal);
  }
  const auto helper = returns_formatted.find(name);
  if(helper != returns_formatted.end())
    return helper->second;
  return {};
}

bool memory_probet::rooted_at_global(const exprt &expr) const
{
  const exprt &e = skip_typecast(expr);
  if(e.id() == ID_symbol)
  {
    const symbolt *s = lookup(to_symbol_expr(e).get_identifier());
    return s != nullptr && s->is_static_lifetime;
  }
  if(e.id() == ID_member)
    return rooted_at_global(to_member_expr(e).compound());
  if(e.id() == ID_index)
    return rooted_at_global(to_index_expr(e).array());
  if(e.id() == ID_dereference)
    return rooted_at_global(to_dereference_expr(e).pointer());
  if(e.id() == ID_plus || e.id() == ID_minus)
    return rooted_at_global(to_binary_expr(e).op0());
  return false;
}

std::optional<keyt>
memory_probet::object_key(const irep_idt &function, const exprt &x, bool follow)
{
  const exprt &e = skip_typecast(x);
  if(e.id() == ID_member)
  {
    const member_exprt &m = to_member_expr(e);
    if(m.compound().type().id() != ID_struct_tag)
      return {};
    keyt key;
    key.kind = keyt::kindt::FIELD;
    key.tag = to_struct_tag_type(m.compound().type()).get_identifier();
    key.component = m.get_component_name();
    key.text = tag_name(key.tag) + "." + id2string(key.component);
    key.global_rooted = rooted_at_global(m.compound());
    return key;
  }
  if(e.id() == ID_index)
    return object_key(function, to_index_expr(e).array());
  if(e.id() == ID_symbol)
  {
    const irep_idt &id = to_symbol_expr(e).get_identifier();
    const symbolt *s = lookup(id);
    if(s == nullptr || s->type.id() == ID_code)
      return {};
    keyt key;
    key.symbol = id;
    if(s->is_static_lifetime)
    {
      key.kind = keyt::kindt::GLOBAL;
      key.text = "global:" + id2string(id);
      return key;
    }
    if(follow)
    {
      const auto alias = aliases.find(id);
      if(alias != aliases.end())
        return alias->second;
    }
    key.kind = keyt::kindt::LOCAL;
    key.text = "local:" + id2string(id);
    if(s->is_parameter)
    {
      if(const goto_functiont *body = body_of(function))
      {
        const auto &p = body->parameter_identifiers;
        const auto it = std::find(p.begin(), p.end(), id);
        if(it != p.end())
          key.parameter = static_cast<std::size_t>(it - p.begin());
      }
    }
    return key;
  }
  if(e.id() == ID_dereference)
    return pointer_key(function, to_dereference_expr(e).pointer());
  if(e.id() == ID_string_constant)
  {
    keyt key;
    key.kind = keyt::kindt::LITERAL;
    key.text = id2string(to_string_constant(e).value());
    return key;
  }
  return {};
}

std::optional<keyt>
memory_probet::pointer_key(const irep_idt &function, const exprt &p)
{
  const exprt &e = skip_typecast(p);
  if(const auto literal = perf_string_literal(e))
  {
    keyt key;
    key.kind = keyt::kindt::LITERAL;
    key.text = *literal;
    return key;
  }
  if(e.id() == ID_address_of)
    return object_key(function, to_address_of_expr(e).object());
  if(e.id() == ID_plus || e.id() == ID_minus)
  {
    const binary_exprt &b = to_binary_expr(e);
    if(b.op0().type().id() == ID_pointer)
      return pointer_key(function, b.op0());
    if(e.id() == ID_plus && b.op1().type().id() == ID_pointer)
      return pointer_key(function, b.op1());
    return {};
  }
  if(e.id() == ID_if)
    return pointer_key(function, to_if_expr(e).true_case());
  // a pointer-valued lvalue: the variable or member that holds the pointer
  return object_key(function, e);
}

string_fieldt &memory_probet::field(const keyt &key, const typet &type)
{
  auto entry = fields.find(key.text);
  if(entry == fields.end())
  {
    string_fieldt f;
    f.tag = key.tag;
    f.component = key.kind == keyt::kindt::FIELD ? key.component : key.symbol;
    if(type.id() == ID_array)
    {
      f.array_size = numeric_cast<mp_integer>(to_array_type(type).size());
      f.type_text = "char[" +
                    (f.array_size.has_value() ? integer2string(*f.array_size)
                                              : std::string{"?"}) +
                    "]";
    }
    else
      f.type_text = "char*";
    entry = fields.emplace(key.text, std::move(f)).first;
  }
  return entry->second;
}

/// \return the type of the member or global of \p key, if it is a string
///   type
static std::optional<typet> tracked_string_type(
  const keyt &key,
  const namespacet &ns,
  const symbol_table_baset &symbols)
{
  if(key.kind == keyt::kindt::FIELD)
  {
    const symbolt *s = symbols.lookup(key.tag);
    if(s == nullptr || s->type.id() != ID_struct)
      return {};
    const struct_typet &st = to_struct_type(s->type);
    if(!st.has_component(key.component))
      return {};
    const typet &t = st.get_component(key.component).type();
    if(is_string_type(t))
      return t;
    return {};
  }
  if(key.kind == keyt::kindt::GLOBAL)
  {
    const symbolt *s = symbols.lookup(key.symbol);
    if(s != nullptr && is_string_type(s->type))
      return s->type;
    return {};
  }
  (void)ns;
  return {};
}

void memory_probet::prepare_function(
  const irep_idt &function,
  const goto_programt &body)
{
  formatted_locals.clear();
  literal_locals.clear();
  aliases.clear();
  fresh.clear();
  duplicate_locals.clear();
  copies_into.clear();
  // aliases of members and globals: locals that are assigned a pointer into
  // a member or a global (flow-insensitive, the first assignment)
  for(const auto &i : body.instructions)
  {
    if(!i.is_assign() || i.assign_lhs().id() != ID_symbol)
      continue;
    if(i.assign_lhs().type().id() != ID_pointer)
      continue;
    const irep_idt &id = to_symbol_expr(i.assign_lhs()).get_identifier();
    const symbolt *s = lookup(id);
    if(s == nullptr || s->is_static_lifetime || aliases.count(id) != 0)
      continue;
    // a pointer into a member or global, or a copy of an alias
    const auto key = pointer_key(function, i.assign_rhs());
    if(key.has_value() && key->tracked())
      aliases.emplace(id, *key);
  }
  // the locals that hold formatted strings, twice for copies in loops
  for(int round = 0; round < 2; ++round)
  {
    for(const auto &i : body.instructions)
    {
      if(i.is_function_call())
      {
        const std::string name = callee_name(i.call_function());
        const auto &arguments = i.call_arguments();
        if(const auto kind = formatter_kind(name, arguments))
        {
          const std::size_t d = buffer_formatters().count(name) != 0
                                  ? buffer_formatters().at(name).destination
                                  : formats_into.at(name).first;
          // locals, and the function's static buffers
          const auto key = pointer_key(function, arguments[d]);
          if(
            key.has_value() && (key->kind == keyt::kindt::LOCAL ||
                                key->kind == keyt::kindt::GLOBAL))
          {
            formatted_locals.emplace(key->text, *kind);
          }
        }
        else if(const auto rkind = result_kind(name, arguments))
        {
          if(i.call_lhs().is_not_nil())
          {
            const auto key = object_key(function, i.call_lhs(), false);
            if(key.has_value() && key->kind == keyt::kindt::LOCAL)
              formatted_locals.emplace(key->text, *rkind);
          }
        }
        else if(copies().count(name) != 0)
        {
          const auto &c = copies().at(name);
          if(c.first < arguments.size() && c.second < arguments.size())
          {
            const auto src = pointer_key(function, arguments[c.second]);
            const auto dst = pointer_key(function, arguments[c.first]);
            if(
              src.has_value() && dst.has_value() &&
              dst->kind == keyt::kindt::LOCAL)
            {
              const auto f = formatted_locals.find(src->text);
              if(f != formatted_locals.end())
                formatted_locals.emplace(dst->text, f->second);
            }
          }
        }
        else if(const auto s = duplication_source(name, arguments))
        {
          const auto src = pointer_key(function, arguments[*s]);
          if(src.has_value() && i.call_lhs().is_not_nil())
          {
            const auto dst = object_key(function, i.call_lhs(), false);
            if(dst.has_value() && dst->kind == keyt::kindt::LOCAL)
            {
              const auto f = formatted_locals.find(src->text);
              if(f != formatted_locals.end())
                formatted_locals.emplace(dst->text, f->second);
              if(src->kind == keyt::kindt::LITERAL)
                literal_locals.insert(dst->text);
            }
          }
        }
      }
      else if(i.is_assign() && is_string_type(i.assign_lhs().type()))
      {
        const auto dst = object_key(function, i.assign_lhs(), false);
        const auto src = pointer_key(function, i.assign_rhs());
        if(
          dst.has_value() && src.has_value() && dst->kind == keyt::kindt::LOCAL)
        {
          const auto f = formatted_locals.find(src->text);
          if(f != formatted_locals.end())
            formatted_locals.emplace(dst->text, f->second);
          if(literal_locals.count(src->text) != 0)
            literal_locals.insert(dst->text);
        }
      }
    }
  }
}

void memory_probet::fixpoint()
{
  const auto &functions = goto_model.goto_functions.function_map;
  for(int round = 0; round < 3; ++round)
  {
    bool changed = false;
    for(const auto &f : functions)
    {
      if(!f.second.body_available() || is_internal(f.first))
        continue;
      const std::string name = plain(f.first);
      const symbolt *symbol = lookup(f.first);
      const bool returns_pointer =
        symbol != nullptr && symbol->type.id() == ID_code &&
        to_code_type(symbol->type).return_type().id() == ID_pointer;
      const auto &parameters = f.second.parameter_identifiers;
      const auto parameter_index =
        [&parameters](const exprt &e) -> std::optional<std::size_t>
      {
        const exprt &s = skip_typecast(e);
        if(s.id() != ID_symbol)
          return {};
        const auto it = std::find(
          parameters.begin(),
          parameters.end(),
          to_symbol_expr(s).get_identifier());
        if(it == parameters.end())
          return {};
        return static_cast<std::size_t>(it - parameters.begin());
      };
      // allocation wrappers
      if(
        returns_pointer && wrappers.count(name) == 0 &&
        base_allocators().count(name) == 0)
      {
        for(const auto &i : f.second.body.instructions)
        {
          if(!i.is_function_call())
            continue;
          const auto a = allocator_of(callee_name(i.call_function()));
          if(!a.has_value())
            continue;
          const auto &arguments = i.call_arguments();
          allocatort w;
          w.pool = a->pool;
          bool ok = !a->size_arguments.empty();
          for(const std::size_t s : a->size_arguments)
          {
            if(s >= arguments.size())
            {
              ok = false;
              break;
            }
            if(const auto p = parameter_index(arguments[s]))
              w.size_arguments.push_back(*p);
            else if(!skip_typecast(arguments[s]).is_constant())
            {
              ok = false;
              break;
            }
          }
          if(ok && !w.size_arguments.empty())
          {
            wrappers.emplace(name, w);
            changed = true;
            break;
          }
        }
      }
      // formatting helpers
      if(
        returns_formatted.count(name) != 0 || formats_into.count(name) != 0 ||
        result_formatters().count(name) != 0 ||
        buffer_formatters().count(name) != 0)
      {
        continue;
      }
      prepare_function(f.first, f.second.body);
      for(const auto &i : f.second.body.instructions)
      {
        if(i.is_set_return_value() && returns_pointer)
        {
          const auto key = pointer_key(f.first, i.return_value());
          if(key.has_value())
          {
            const auto k = formatted_locals.find(key->text);
            if(k != formatted_locals.end())
            {
              returns_formatted.emplace(name, k->second);
              changed = true;
              break;
            }
          }
        }
        else if(i.is_function_call())
        {
          const std::string callee = callee_name(i.call_function());
          const auto &arguments = i.call_arguments();
          if(const auto kind = formatter_kind(callee, arguments))
          {
            const std::size_t d = buffer_formatters().count(callee) != 0
                                    ? buffer_formatters().at(callee).destination
                                    : formats_into.at(callee).first;
            if(const auto p = parameter_index(arguments[d]))
            {
              formats_into.emplace(name, std::make_pair(*p, *kind));
              changed = true;
              break;
            }
          }
        }
      }
    }
    if(!changed)
      break;
  }
}

std::optional<mp_integer> memory_probet::size_of(const exprt &size_expr) const
{
  const exprt s = simplify_expr(size_expr, ns);
  if(s.is_constant())
    return numeric_cast<mp_integer>(to_constant_expr(s));
  return {};
}

/// \return the struct tag of a `sizeof` in \p expr, and in \p array whether
///   it is multiplied by something that is not constant
static std::optional<irep_idt> sizeof_tag(const exprt &expr, bool &array)
{
  const irept &t = expr.find(ID_C_c_sizeof_type);
  if(t.is_not_nil() && static_cast<const typet &>(t).id() == ID_struct_tag)
    return to_struct_tag_type(static_cast<const typet &>(t)).get_identifier();
  if(expr.id() == ID_mult)
  {
    std::optional<irep_idt> found;
    bool variable = false;
    for(const auto &op : expr.operands())
    {
      bool inner = false;
      if(const auto tag = sizeof_tag(op, inner))
        found = tag;
      else if(!skip_typecast(op).is_constant())
        variable = true;
    }
    if(found.has_value())
      array = variable;
    return found;
  }
  if(expr.id() == ID_typecast)
    return sizeof_tag(to_typecast_expr(expr).op(), array);
  return {};
}

void memory_probet::scan_call(const irep_idt &function, targett t)
{
  const std::string name = callee_name(t->call_function());
  const auto &arguments = t->call_arguments();
  const exprt &lhs = t->call_lhs();

  // allocations
  if(const auto a = allocator_of(name))
  {
    allocationt alloc;
    alloc.site = {function, t};
    alloc.allocator = name;
    alloc.pool = a->pool;
    bool ok = true;
    exprt product = nil_exprt{};
    for(const std::size_t s : a->size_arguments)
    {
      if(s >= arguments.size())
      {
        ok = false;
        break;
      }
      bool array = false;
      if(const auto tag = sizeof_tag(arguments[s], array))
      {
        alloc.tag = tag;
        alloc.array = alloc.array || array;
      }
      product =
        product.is_nil()
          ? arguments[s]
          : mult_exprt{
              typecast_exprt::conditional_cast(product, size_type()),
              typecast_exprt::conditional_cast(arguments[s], size_type())};
    }
    if(ok)
    {
      if(!product.is_nil())
        alloc.size = size_of(product);
      if(a->size_arguments.size() == 2 && alloc.tag.has_value())
      {
        // calloc(n, sizeof(T)) with a variable n
        alloc.array = !alloc.size.has_value();
      }
      if(lhs.is_not_nil())
      {
        if(!alloc.tag.has_value())
          alloc.tag = pointee_tag(lhs.type());
        const auto key = object_key(function, lhs, false);
        if(key.has_value() && key->kind == keyt::kindt::LOCAL)
          fresh.emplace(key->text, allocations.size());
      }
      allocations.push_back(alloc);
    }
  }

  // frees of fresh allocations
  if(
    (name == "free" || name == "g_free" || name == "g_slice_free1") &&
    !arguments.empty())
  {
    const auto key = pointer_key(function, arguments.back());
    if(key.has_value())
    {
      const auto f = fresh.find(key->text);
      if(f != fresh.end())
        allocations[f->second].freed_here = true;
    }
  }

  // formatted stores into members and globals
  if(const auto kind = formatter_kind(name, arguments))
  {
    const std::size_t d = buffer_formatters().count(name) != 0
                            ? buffer_formatters().at(name).destination
                            : formats_into.at(name).first;
    const auto key = pointer_key(function, arguments[d]);
    if(key.has_value() && key->tracked())
    {
      written.insert(key->text);
      if(
        const auto type =
          tracked_string_type(*key, ns, goto_model.symbol_table))
      {
        string_fieldt &f = field(*key, *type);
        ++f.formatted[*kind];
        if(f.formatted_sites.size() < 3)
          f.formatted_sites.push_back({function, t});
      }
    }
    else if(key.has_value())
      written.insert(key->text);
  }
  else if(const auto rkind = result_kind(name, arguments))
  {
    if(lhs.is_not_nil())
    {
      const auto key = object_key(function, lhs, false);
      if(key.has_value() && key->tracked())
      {
        if(
          const auto type =
            tracked_string_type(*key, ns, goto_model.symbol_table))
        {
          string_fieldt &f = field(*key, *type);
          ++f.formatted[*rkind];
          if(f.formatted_sites.size() < 3)
            f.formatted_sites.push_back({function, t});
        }
      }
    }
  }

  // copies into members and globals; allocation and copy as a duplication
  const auto copy = copies().find(name);
  if(
    copy != copies().end() && copy->second.first < arguments.size() &&
    copy->second.second < arguments.size())
  {
    const auto dst = pointer_key(function, arguments[copy->second.first]);
    const auto src = pointer_key(function, arguments[copy->second.second]);
    if(dst.has_value())
    {
      written.insert(dst->text);
      if(dst->tracked())
      {
        if(
          const auto type =
            tracked_string_type(*dst, ns, goto_model.symbol_table))
        {
          string_fieldt &f = field(*dst, *type);
          const auto formatted = src.has_value()
                                   ? formatted_locals.find(src->text)
                                   : formatted_locals.end();
          if(formatted != formatted_locals.end())
          {
            ++f.formatted[formatted->second];
            if(f.formatted_sites.size() < 3)
              f.formatted_sites.push_back({function, t});
          }
          else if(src.has_value() && src->kind == keyt::kindt::LITERAL)
          {
            ++f.literal_stores;
            if(f.literals.size() < 32)
              f.literals.insert(src->text);
          }
          else
            ++f.other_stores;
        }
      }
      // malloc then memcpy or strcpy of the whole: a duplication
      const exprt &d = skip_typecast(arguments[copy->second.first]);
      if(fresh.count(dst->text) != 0)
        ++copies_into[dst->text];
      if(d.id() == ID_symbol && src.has_value())
      {
        const auto f = fresh.find(dst->text);
        if(f != fresh.end() && !allocations[f->second].tag.has_value())
        {
          duplication_sitet dup;
          dup.site = {function, t};
          dup.callee = allocations[f->second].allocator + "+" + name;
          dup.source = *src;
          dup.fresh_local = dst->text;
          duplicate_locals[dst->text] = duplicated.size();
          duplicated.push_back(dup);
        }
      }
    }
  }

  // duplications
  if(const auto s = duplication_source(name, arguments))
  {
    const auto src = pointer_key(function, arguments[*s]);
    if(src.has_value())
    {
      duplication_sitet dup;
      dup.site = {function, t};
      dup.callee = name;
      dup.source = *src;
      if(lhs.is_not_nil())
      {
        const auto key = object_key(function, lhs, false);
        if(key.has_value() && key->kind == keyt::kindt::LOCAL)
          duplicate_locals[key->text] = duplicated.size();
        else if(key.has_value())
          dup.destination = key;
        if(key.has_value() && key->tracked())
        {
          if(
            const auto type =
              tracked_string_type(*key, ns, goto_model.symbol_table))
          {
            string_fieldt &f = field(*key, *type);
            const auto formatted = formatted_locals.find(src->text);
            if(formatted != formatted_locals.end())
              ++f.formatted[formatted->second];
            else if(src->kind == keyt::kindt::LITERAL)
            {
              ++f.literal_stores;
              if(f.literals.size() < 32)
                f.literals.insert(src->text);
            }
            else
              ++f.other_stores;
          }
        }
      }
      duplicated.push_back(dup);
    }
  }

  // writers
  if(writes_first_argument(name) && !arguments.empty())
  {
    const auto dst = pointer_key(function, arguments[0]);
    if(dst.has_value())
    {
      written.insert(dst->text);
      if(fresh.count(dst->text) != 0)
        ++copies_into[dst->text];
    }
  }
  const auto rd = buffer_formatters().find(name);
  if(
    rd != buffer_formatters().end() &&
    rd->second.destination < arguments.size())
  {
    const auto dst = pointer_key(function, arguments[rd->second.destination]);
    if(dst.has_value())
      written.insert(dst->text);
  }

  // parsers and comparisons
  bool use = false;
  const auto parser = parsers().find(name);
  if(parser != parsers().end() && parser->second.first < arguments.size())
  {
    use = true;
    const auto key = pointer_key(function, arguments[parser->second.first]);
    if(key.has_value() && key->tracked())
    {
      if(
        const auto type =
          tracked_string_type(*key, ns, goto_model.symbol_table))
      {
        string_fieldt &f = field(*key, *type);
        ++f.parsed[name];
        if(f.parsed_sites.size() < 3)
          f.parsed_sites.push_back({function, t});
      }
    }
  }
  if(is_comparison(name) && arguments.size() >= 2)
  {
    use = true;
    for(std::size_t i = 0; i < 2; ++i)
    {
      const auto key = pointer_key(function, arguments[i]);
      if(!key.has_value() || !key->tracked())
        continue;
      const auto type = tracked_string_type(*key, ns, goto_model.symbol_table);
      if(!type.has_value())
        continue;
      string_fieldt &f = field(*key, *type);
      ++f.compared;
      if(perf_string_literal(arguments[1 - i]).has_value())
        ++f.compared_with_literal;
      if(f.compared_sites.size() < 3)
        f.compared_sites.push_back({function, t});
    }
  }
  if(!use && copy == copies().end() && !duplication_source(name, arguments))
  {
    for(const auto &a : arguments)
    {
      if(!is_string_type(a.type()))
        continue;
      const auto key = pointer_key(function, a);
      if(key.has_value() && key->tracked())
      {
        const auto f = fields.find(key->text);
        if(f != fields.end())
          ++f->second.other_uses;
        else if(tracked_string_type(*key, ns, goto_model.symbol_table))
          ++field(*key, *tracked_string_type(*key, ns, goto_model.symbol_table))
              .other_uses;
      }
    }
  }

  // containers
  const auto insertion = insertions().find(name);
  const auto removal = removals().find(name);
  if(
    insertion != insertions().end() &&
    insertion->second.container < arguments.size())
  {
    auto key = pointer_key(function, arguments[insertion->second.container]);
    if(insertion->second.returns_head && lhs.is_not_nil())
      key = object_key(function, lhs, false);
    // apr_hash_set with a NULL value removes the key
    const bool apr_removal = name == "apr_hash_set" && arguments.size() == 4 &&
                             skip_typecast(arguments[3]).is_zero();
    if(key.has_value() && key->tracked())
    {
      if(apr_removal)
        removed.insert(key->text);
      else
        inserted.push_back(
          {{function, t}, name, insertion->second.style, *key});
    }
  }
  else if(removal != removals().end() && removal->second < arguments.size())
  {
    const auto key = pointer_key(function, arguments[removal->second]);
    if(key.has_value())
      removed.insert(key->text);
  }
  else if(!only_reads_container(name))
  {
    for(const auto &a : arguments)
    {
      if(a.type().id() != ID_pointer || is_string_type(a.type()))
        continue;
      const auto key = pointer_key(function, a);
      if(key.has_value() && key->tracked())
        escapes[key->text].insert(name.empty() ? "<pointer>" : name);
    }
  }
}

/// \return the member of the struct of \p tag that points to the same
///   struct type, if any
static std::optional<irep_idt>
self_member(const irep_idt &tag, const symbol_table_baset &symbols)
{
  const symbolt *s = symbols.lookup(tag);
  if(s == nullptr || s->type.id() != ID_struct)
    return {};
  for(const auto &c : to_struct_type(s->type).components())
  {
    const auto t = pointee_tag(c.type());
    if(t.has_value() && *t == tag)
      return c.get_name();
  }
  return {};
}

void memory_probet::scan_assign(const irep_idt &function, targett t)
{
  const exprt &lhs = t->assign_lhs();
  const exprt &rhs = t->assign_rhs();

  // C++ new
  if(rhs.id() == ID_side_effect)
  {
    const irep_idt &statement = to_side_effect_expr(rhs).get_statement();
    if(statement == ID_cpp_new || statement == ID_cpp_new_array)
    {
      allocationt alloc;
      alloc.site = {function, t};
      alloc.allocator = id2string(statement);
      alloc.cpp_new = true;
      alloc.tag = pointee_tag(rhs.type());
      alloc.array = statement == ID_cpp_new_array;
      if(alloc.tag.has_value() && !alloc.array)
      {
        const auto s =
          pointer_offset_size(to_pointer_type(rhs.type()).base_type(), ns);
        if(s.has_value())
          alloc.size = s->get();
      }
      const auto key = object_key(function, lhs, false);
      if(key.has_value() && key->kind == keyt::kindt::LOCAL)
        fresh.emplace(key->text, allocations.size());
      allocations.push_back(alloc);
      return;
    }
  }

  const auto lhs_key = object_key(function, lhs, false);
  const exprt &plain_rhs = skip_typecast(rhs);

  // the cast of a fresh allocation
  if(plain_rhs.id() == ID_symbol && lhs_key.has_value())
  {
    const auto rhs_key = object_key(function, plain_rhs);
    if(rhs_key.has_value())
    {
      const auto f = fresh.find(rhs_key->text);
      if(f != fresh.end())
      {
        allocationt &alloc = allocations[f->second];
        if(!alloc.tag.has_value())
          alloc.tag = pointee_tag(lhs.type());
        if(lhs_key->kind == keyt::kindt::LOCAL)
          fresh.emplace(lhs_key->text, f->second);
        else if(const auto node = pointee_tag(lhs.type());
                node.has_value() &&
                (lhs_key->kind == keyt::kindt::GLOBAL ||
                 lhs_key->global_rooted) &&
                self_member(*node, goto_model.symbol_table).has_value())
        {
          // a node linked into a list hung off a global
          insertion_sitet ins;
          ins.site = {function, t};
          ins.callee = "=";
          ins.style = "linked-list";
          ins.container = *lhs_key;
          ins.node_tag = node;
          inserted.push_back(ins);
        }
      }
      const auto d = duplicate_locals.find(rhs_key->text);
      if(d != duplicate_locals.end() && lhs_key->kind != keyt::kindt::LOCAL)
        duplicated[d->second].destination = *lhs_key;
      else if(
        d != duplicate_locals.end() && lhs_key->kind == keyt::kindt::LOCAL)
      {
        duplicate_locals.emplace(lhs_key->text, d->second);
      }
    }
  }

  // unlinking a node: a member or global that points to the struct gets the
  // value of the struct's link member
  if(plain_rhs.id() == ID_member)
  {
    const member_exprt &m = to_member_expr(plain_rhs);
    if(m.compound().type().id() == ID_struct_tag)
    {
      const irep_idt &tag =
        to_struct_tag_type(m.compound().type()).get_identifier();
      const auto link = self_member(tag, goto_model.symbol_table);
      if(
        link.has_value() && *link == m.get_component_name() &&
        lhs_key.has_value() && lhs_key->kind != keyt::kindt::LOCAL)
      {
        unlinked_tags.insert(tag);
      }
    }
  }
  if(
    lhs_key.has_value() && lhs_key->kind != keyt::kindt::LOCAL &&
    plain_rhs.is_zero() && pointee_tag(lhs.type()).has_value())
  {
    // clearing a list head
    removed.insert(lhs_key->text);
  }

  // writes through character pointers and into character arrays
  if(is_char(lhs.type()))
  {
    std::optional<keyt> key;
    if(lhs.id() == ID_dereference)
      key = pointer_key(function, to_dereference_expr(lhs).pointer());
    else if(lhs.id() == ID_index)
      key = object_key(function, to_index_expr(lhs).array());
    if(key.has_value())
      written.insert(key->text);
  }

  // string members and globals
  if(lhs_key.has_value() && lhs_key->tracked() && is_string_type(lhs.type()))
  {
    const auto type =
      tracked_string_type(*lhs_key, ns, goto_model.symbol_table);
    if(type.has_value())
    {
      string_fieldt &f = field(*lhs_key, *type);
      const auto rhs_key = pointer_key(function, rhs);
      if(rhs_key.has_value() && rhs_key->kind == keyt::kindt::LITERAL)
      {
        ++f.literal_stores;
        if(f.literals.size() < 32)
          f.literals.insert(rhs_key->text);
      }
      else if(rhs_key.has_value() && formatted_locals.count(rhs_key->text) != 0)
      {
        ++f.formatted[formatted_locals.at(rhs_key->text)];
        if(f.formatted_sites.size() < 3)
          f.formatted_sites.push_back({function, t});
      }
      else if(rhs_key.has_value() && literal_locals.count(rhs_key->text) != 0)
        ++f.literal_stores;
      else if(!plain_rhs.is_zero())
        ++f.other_stores;
    }
  }
}

void memory_probet::scan_function(
  const irep_idt &function,
  const goto_programt &body)
{
  prepare_function(function, body);
  const std::size_t first_duplication = duplicated.size();
  for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
  {
    if(t->is_function_call())
      scan_call(function, t);
    else if(t->is_assign())
      scan_assign(function, t);
  }
  for(std::size_t i = first_duplication; i < duplicated.size(); ++i)
  {
    duplication_sitet &d = duplicated[i];
    if(!d.fresh_local.empty())
    {
      const auto c = copies_into.find(d.fresh_local);
      d.assembled = c != copies_into.end() && c->second > 1;
    }
  }
}

const std::unordered_map<unsigned, targett> &
memory_probet::innermost(const irep_idt &function)
{
  auto entry = innermost_cache.find(function);
  if(entry != innermost_cache.end())
    return entry->second;
  std::unordered_map<unsigned, targett> result;
  std::unordered_map<unsigned, std::size_t> sizes;
  if(const goto_functiont *f = body_of(function))
  {
    natural_loopst loops;
    loops(f->body);
    for(const auto &loop : loops.loop_map)
    {
      bool iterates = false;
      for(const auto &i : loop.second)
      {
        if(
          i->is_backwards_goto() && i->get_target() == loop.first &&
          !simplify_expr(i->condition(), ns).is_false())
        {
          iterates = true;
          break;
        }
      }
      if(!iterates)
        continue;
      const std::size_t size = loop.second.size();
      for(const auto &i : loop.second)
      {
        const unsigned n = i->location_number;
        const auto s = sizes.find(n);
        if(s == sizes.end() || size < s->second)
        {
          sizes[n] = size;
          result[n] = loop.first;
        }
      }
    }
  }
  return innermost_cache.emplace(function, std::move(result)).first->second;
}

bool memory_probet::event_loop(const irep_idt &function, targett header)
{
  const auto &inner = innermost(function);
  // the instructions of the loop: those whose innermost loop is the header
  // or a loop nested in it; checking the calls of the innermost ones is
  // enough for the event wait of a server's main loop
  const goto_functiont *f = body_of(function);
  if(f == nullptr)
    return false;
  for(const auto &i : f->body.instructions)
  {
    if(!i.is_function_call() || i.call_function().id() != ID_symbol)
      continue;
    const auto in = inner.find(i.location_number);
    if(in == inner.end() || in->second != header)
      continue;
    if(perf_aspace_is_event_wait(
         to_symbol_expr(i.call_function()).get_identifier()))
    {
      return true;
    }
  }
  return false;
}

evidencet memory_probet::evidence(const irep_idt &function, targett at)
{
  if(is_setup_function(function))
  {
    evidencet e;
    e.kind = "init";
    return e;
  }
  const auto &inner = innermost(function);
  const auto in = inner.find(at->location_number);
  if(in != inner.end())
  {
    evidencet e;
    e.kind = event_loop(function, in->second) ? "event-loop" : "loop";
    e.where = location(in->second->source_location()) + " " + plain(function);
    return e;
  }
  return evidence_of_function(function);
}

const evidencet &memory_probet::evidence_of_function(const irep_idt &function)
{
  const auto cached = function_evidence.find(function);
  if(cached != function_evidence.end())
    return cached->second;
  static const std::size_t max_depth = 5;
  static const std::size_t max_nodes = 400;
  std::deque<std::pair<irep_idt, std::size_t>> queue{{function, 0}};
  std::set<irep_idt> seen{function};
  std::optional<evidencet> callback;
  std::optional<evidencet> api;
  bool init = false;
  std::optional<evidencet> found;
  while(!queue.empty() && !found.has_value() && seen.size() < max_nodes)
  {
    const auto [f, depth] = queue.front();
    queue.pop_front();
    if(!callback.has_value() && address_taken.count(f) != 0)
    {
      evidencet e;
      e.kind = "callback";
      e.depth = depth;
      e.where = plain(f);
      callback = e;
    }
    if(
      !api.has_value() && library && exported.has_value() &&
      exported->count(f) != 0)
    {
      evidencet e;
      e.kind = "exported";
      e.depth = depth;
      e.where = plain(f);
      api = e;
    }
    if(depth >= max_depth)
      continue;
    const auto c = callers.find(f);
    if(c == callers.end())
      continue;
    for(const auto &site : c->second)
    {
      if(is_setup_function(site.function))
      {
        init = true;
        continue;
      }
      const auto &inner = innermost(site.function);
      const auto in = inner.find(site.at->location_number);
      if(in != inner.end())
      {
        evidencet e;
        e.kind = event_loop(site.function, in->second) ? "event-loop" : "loop";
        e.depth = depth + 1;
        e.where =
          location(in->second->source_location()) + " " + plain(site.function);
        found = e;
        break;
      }
      if(seen.insert(site.function).second)
        queue.emplace_back(site.function, depth + 1);
    }
  }
  evidencet result;
  if(found.has_value())
    result = *found;
  else if(callback.has_value())
    result = *callback;
  else if(api.has_value())
    result = *api;
  else if(init || is_setup_function(function))
    result.kind = "init";
  return function_evidence.emplace(function, result).first->second;
}

json_objectt memory_probet::site_json(const sitet &site)
{
  json_objectt j;
  j["function"] = json_stringt{plain(site.function)};
  j["at"] = json_stringt{location(site.at->source_location())};
  const evidencet e = evidence(site.function, site.at);
  j["evidence"] = json_stringt{e.kind};
  if(!e.where.empty())
    j["where"] = json_stringt{e.where};
  if(e.depth != 0)
    j["depth"] = json_numbert{std::to_string(e.depth)};
  return j;
}

json_objectt
memory_probet::allocation_summary(const irep_idt &tag, bool &any_per_item)
{
  json_objectt j;
  std::size_t sites = 0;
  std::size_t per_item = 0;
  std::size_t arrays = 0;
  std::size_t exported_sites = 0;
  json_arrayt examples;
  const auto entry = allocations_of.find(tag);
  if(entry != allocations_of.end())
  {
    std::vector<std::pair<int, std::size_t>> ranked;
    for(const std::size_t i : entry->second)
    {
      const allocationt &a = allocations[i];
      ++sites;
      const evidencet e = evidence(a.site.function, a.site.at);
      int rank = 0;
      if(a.array)
      {
        ++arrays;
        rank += 1;
      }
      if(e.per_item())
      {
        ++per_item;
        rank += 2;
      }
      if(e.kind == "exported")
      {
        ++exported_sites;
        rank += 1;
      }
      ranked.emplace_back(-rank, i);
    }
    std::sort(ranked.begin(), ranked.end());
    for(std::size_t k = 0; k < ranked.size() && k < 2; ++k)
    {
      const allocationt &a = allocations[ranked[k].second];
      json_objectt x = site_json(a.site);
      x["allocator"] = json_stringt{a.allocator};
      if(a.array)
        x["array"] = jsont::json_boolean(true);
      examples.push_back(std::move(x));
    }
  }
  any_per_item = per_item != 0 || arrays != 0;
  j["sites"] = json_numbert{std::to_string(sites)};
  j["perItem"] = json_numbert{std::to_string(per_item)};
  j["arrays"] = json_numbert{std::to_string(arrays)};
  j["exported"] = json_numbert{std::to_string(exported_sites)};
  const auto s = static_instances.find(tag);
  if(s != static_instances.end())
    j["staticInstances"] = json_numbert{integer2string(s->second)};
  if(!examples.empty())
    j["examples"] = std::move(examples);
  return j;
}

void memory_probet::output_layout(
  std::ostream &out,
  std::map<std::string, std::size_t> &counts)
{
  for(const auto &entry : goto_model.symbol_table.symbols)
  {
    const symbolt &s = entry.second;
    if(!s.is_type || s.is_macro || s.type.id() != ID_struct)
      continue;
    const struct_typet &st = to_struct_type(s.type);
    if(st.is_incomplete() || st.components().empty())
      continue;
    ++counts["structs"];
    const struct_tag_typet tag_type{s.name};
    const auto size = pointer_offset_size(tag_type, ns);
    if(!size.has_value() || size->get() == 0)
      continue;
    mp_integer padding_bits = 0;
    json_arrayt holes;
    bool bitfields = false;
    bool packed = st.get_bool(ID_C_packed);
    mp_integer sum = 0;
    for(const auto &c : st.components())
    {
      if(c.find(ID_C_pragma_pack).is_not_nil())
        packed = true;
      const auto bits = pointer_offset_bits(c.type(), ns);
      if(!bits.has_value())
      {
        packed = true;
        continue;
      }
      if(c.get_is_padding())
      {
        padding_bits += bits->get();
        const auto offset = member_offset_bits(st, c.get_name(), ns);
        if(offset.has_value() && holes.size() < 8)
        {
          json_objectt h;
          h["offset"] = json_numbert{integer2string(offset->get() / 8)};
          h["bytes"] = json_numbert{integer2string(bits->get() / 8)};
          holes.push_back(std::move(h));
        }
        continue;
      }
      if(c.type().id() == ID_c_bit_field)
        bitfields = true;
      else
        sum += bits->get() / 8;
    }
    const mp_integer padding = padding_bits / 8;
    if(padding == 0)
      continue;
    const std::string file = id2string(s.location.get_file());
    const bool system =
      file.rfind("/usr/include/", 0) == 0 || file.rfind("/usr/lib/", 0) == 0 ||
      file.find("<built-in>") != std::string::npos || file.empty();
    if(system)
    {
      ++counts["structs-padded-system"];
      continue;
    }
    ++counts["structs-padded"];
    const mp_integer align = alignment(tag_type, ns).get();
    mp_integer best = size->get();
    if(!bitfields && !packed && align > 0)
      best = (sum + align - 1) / align * align;
    if(best > size->get())
      best = size->get();
    json_objectt j;
    j["class"] = json_stringt{"L"};
    j["tag"] = json_stringt{tag_name(s.name)};
    const auto td = typedefs.find(s.name);
    if(td != typedefs.end())
      j["typedef"] = json_stringt{id2string(td->second)};
    j["file"] = json_stringt{file};
    j["line"] = json_stringt{id2string(s.location.get_line())};
    j["size"] = json_numbert{integer2string(size->get())};
    j["align"] = json_numbert{integer2string(align)};
    j["padding"] = json_numbert{integer2string(padding)};
    j["holes"] = std::move(holes);
    j["best"] = json_numbert{integer2string(best)};
    j["chunk"] = json_numbert{integer2string(chunk_size(size->get()))};
    j["chunkBest"] = json_numbert{integer2string(chunk_size(best))};
    if(bitfields)
      j["bitfields"] = jsont::json_boolean(true);
    if(packed)
      j["packed"] = jsont::json_boolean(true);
    bool per_item = false;
    j["alloc"] = allocation_summary(s.name, per_item);
    if(best < size->get())
    {
      ++counts["L-reorderable"];
      if(per_item)
        ++counts["L-reorderable-per-item"];
    }
    out << one_line(j) << '\n';
  }
}

void memory_probet::output_granularity(
  std::ostream &out,
  std::map<std::string, std::size_t> &counts)
{
  for(const allocationt &a : allocations)
  {
    if(a.pool || !a.size.has_value() || *a.size > 32 || *a.size <= 0)
      continue;
    ++counts["G-small"];
    const evidencet e = evidence(a.site.function, a.site.at);
    if(!e.per_item() && e.kind != "exported")
      continue;
    if(e.per_item())
      ++counts["G-small-per-item"];
    json_objectt j = site_json(a.site);
    j["class"] = json_stringt{"G"};
    j["allocator"] = json_stringt{a.allocator};
    j["size"] = json_numbert{integer2string(*a.size)};
    j["chunk"] = json_numbert{integer2string(chunk_size(*a.size))};
    j["waste"] = json_numbert{integer2string(chunk_size(*a.size) - *a.size)};
    if(a.tag.has_value())
    {
      j["tag"] = json_stringt{tag_name(*a.tag)};
      if(self_member(*a.tag, goto_model.symbol_table).has_value())
        j["node"] = jsont::json_boolean(true);
    }
    if(a.freed_here)
      j["freedHere"] = jsont::json_boolean(true);
    out << one_line(j) << '\n';
  }
}

void memory_probet::output_strings(
  std::ostream &out,
  std::map<std::string, std::size_t> &counts)
{
  for(const auto &entry : fields)
  {
    const string_fieldt &f = entry.second;
    const std::string sub = string_sub(f);
    if(sub.empty())
      continue;
    ++counts["R-" + sub];
    json_objectt j;
    j["class"] = json_stringt{"R"};
    j["sub"] = json_stringt{sub};
    j["key"] = json_stringt{entry.first};
    j["type"] = json_stringt{f.type_text};
    json_objectt kinds;
    for(const auto &k : f.formatted)
      kinds[k.first] = json_numbert{std::to_string(k.second)};
    j["formatted"] = std::move(kinds);
    json_objectt p;
    for(const auto &k : f.parsed)
      p[k.first] = json_numbert{std::to_string(k.second)};
    j["parsed"] = std::move(p);
    j["compared"] = json_numbert{std::to_string(f.compared)};
    j["comparedWithLiteral"] =
      json_numbert{std::to_string(f.compared_with_literal)};
    j["literalStores"] = json_numbert{std::to_string(f.literal_stores)};
    j["otherStores"] = json_numbert{std::to_string(f.other_stores)};
    j["otherUses"] = json_numbert{std::to_string(f.other_uses)};
    if(!f.literals.empty())
    {
      json_arrayt l;
      for(const auto &s : f.literals)
      {
        if(l.size() < 12)
          l.push_back(json_stringt{s});
      }
      j["literals"] = std::move(l);
      j["distinctLiterals"] = json_numbert{std::to_string(f.literals.size())};
    }
    json_arrayt sites;
    for(const auto &s : f.formatted_sites)
    {
      json_objectt x = site_json(s);
      x["role"] = json_stringt{"store"};
      sites.push_back(std::move(x));
    }
    for(const auto &s : f.parsed_sites)
    {
      json_objectt x = site_json(s);
      x["role"] = json_stringt{"parse"};
      sites.push_back(std::move(x));
    }
    for(const auto &s : f.compared_sites)
    {
      json_objectt x = site_json(s);
      x["role"] = json_stringt{"compare"};
      sites.push_back(std::move(x));
    }
    j["sites"] = std::move(sites);
    if(!f.tag.empty())
    {
      j["tag"] = json_stringt{tag_name(f.tag)};
      const auto size = pointer_offset_size(struct_tag_typet{f.tag}, ns);
      if(size.has_value())
        j["structSize"] = json_numbert{integer2string(size->get())};
      bool per_item = false;
      j["alloc"] = allocation_summary(f.tag, per_item);
      if(per_item)
        ++counts["R-" + sub + "-per-item"];
    }
    out << one_line(j) << '\n';
  }
}

std::string memory_probet::string_sub(const string_fieldt &f)
{
  std::size_t formatted = 0;
  for(const auto &k : f.formatted)
    formatted += k.second;
  std::size_t parsed = 0;
  for(const auto &k : f.parsed)
    parsed += k.second;
  if(formatted != 0 && (parsed != 0 || f.compared != 0))
    return "roundtrip";
  if(formatted != 0)
    return "store-only";
  if(
    f.literals.size() >= 2 && f.other_stores == 0 && f.compared != 0 &&
    f.compared_with_literal != 0)
  {
    return "string-enum";
  }
  return {};
}

void memory_probet::output_retention(
  std::ostream &out,
  std::map<std::string, std::size_t> &counts)
{
  std::set<std::pair<std::string, std::string>> reported;
  for(const insertion_sitet &ins : inserted)
  {
    ++counts["RT-inserts"];
    const evidencet e = evidence(ins.site.function, ins.site.at);
    if(!e.per_item())
      continue;
    bool removal = removed.count(ins.container.text) != 0;
    if(ins.node_tag.has_value() && unlinked_tags.count(*ins.node_tag) != 0)
      removal = true;
    const auto esc = escapes.find(ins.container.text);
    const bool escaped = esc != escapes.end() && !esc->second.empty();
    if(removal)
    {
      ++counts["RT-removed"];
      continue;
    }
    if(!reported.emplace(ins.container.text, ins.style).second)
      continue;
    // the head of a linked list is passed around to walk it; removals are
    // the unlinking assignments above
    const std::string sub =
      escaped && !ins.node_tag.has_value() ? "escapes" : "strict";
    ++counts["RT-" + sub];
    json_objectt j = site_json(ins.site);
    j["class"] = json_stringt{"RT"};
    j["sub"] = json_stringt{sub};
    j["container"] = json_stringt{ins.container.text};
    j["rooted"] = json_stringt{
      ins.container.kind == keyt::kindt::GLOBAL ? "global" : "global-member"};
    j["style"] = json_stringt{ins.style};
    j["callee"] = json_stringt{ins.callee};
    if(ins.node_tag.has_value())
      j["node"] = json_stringt{tag_name(*ins.node_tag)};
    if(escaped)
    {
      json_arrayt a;
      for(const auto &c : esc->second)
      {
        if(a.size() < 4)
          a.push_back(json_stringt{c});
      }
      j["escapesTo"] = std::move(a);
    }
    out << one_line(j) << '\n';
  }
}

void memory_probet::output_duplication(
  std::ostream &out,
  std::map<std::string, std::size_t> &counts)
{
  for(const duplication_sitet &d : duplicated)
  {
    ++counts["D-copies"];
    if(d.assembled)
    {
      ++counts["D-assembled"];
      continue;
    }
    std::string source;
    switch(d.source.kind)
    {
    case keyt::kindt::LITERAL:
      source = "literal";
      break;
    case keyt::kindt::GLOBAL:
      source = "global";
      break;
    case keyt::kindt::FIELD:
      source = d.source.global_rooted ? "global" : "member";
      break;
    case keyt::kindt::LOCAL:
      source = d.source.parameter.has_value() ? "parameter" : "local";
      break;
    }
    if(source == "local" || source == "parameter")
      continue;
    const evidencet e = evidence(d.site.function, d.site.at);
    if(!e.per_item())
      continue;
    const bool modified =
      d.destination.has_value() && written.count(d.destination->text) != 0;
    if(modified)
    {
      ++counts["D-modified"];
      continue;
    }
    const std::string sub =
      source == "member" ? std::string{"member"} : std::string{"constant"};
    ++counts["D-" + sub];
    json_objectt j = site_json(d.site);
    j["class"] = json_stringt{"D"};
    j["sub"] = json_stringt{sub};
    j["callee"] = json_stringt{d.callee};
    j["source"] = json_stringt{source};
    j["sourceKey"] = json_stringt{
      d.source.kind == keyt::kindt::LITERAL ? d.source.text.substr(0, 40)
                                            : d.source.text};
    if(d.destination.has_value())
      j["destination"] = json_stringt{d.destination->text};
    out << one_line(j) << '\n';
  }
}

void memory_probet::scan()
{
  for(const auto &entry : goto_model.symbol_table.symbols)
  {
    const symbolt &s = entry.second;
    if(s.is_type && s.is_macro && s.type.id() == ID_struct_tag)
    {
      typedefs.emplace(
        to_struct_tag_type(s.type).get_identifier(), s.base_name);
    }
  }
  collect_calls();
  fixpoint();
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    // not the initialisation of globals
    if(f.second.body_available() && !is_internal(f.first))
      scan_function(f.first, f.second.body);
  }
  for(std::size_t i = 0; i < allocations.size(); ++i)
  {
    if(allocations[i].tag.has_value())
      allocations_of[*allocations[i].tag].push_back(i);
  }
  for(const auto &entry : goto_model.symbol_table.symbols)
  {
    const symbolt &s = entry.second;
    if(!s.is_static_lifetime || s.is_type || s.type.id() != ID_array)
      continue;
    const array_typet &a = to_array_type(s.type);
    if(a.element_type().id() != ID_struct_tag)
      continue;
    const auto n = numeric_cast<mp_integer>(a.size());
    if(n.has_value())
    {
      static_instances[to_struct_tag_type(a.element_type()).get_identifier()] +=
        *n;
    }
  }
}

std::vector<perf_string_representationt> memory_probet::string_representations()
{
  scan();
  std::vector<perf_string_representationt> result;
  for(const auto &entry : fields)
  {
    const string_fieldt &f = entry.second;
    const std::string sub = string_sub(f);
    if(sub.empty())
      continue;
    perf_string_representationt r;
    r.tag = f.tag;
    r.name = id2string(f.component);
    r.type = f.type_text;
    r.sub = sub;
    for(const auto &k : f.formatted)
      r.kinds.insert(k.first);
    for(const auto &l : f.literals)
    {
      if(r.literals.size() < 12)
        r.literals.push_back(l);
    }
    const std::vector<sitet> &sites =
      f.formatted_sites.empty() ? f.compared_sites : f.formatted_sites;
    if(!sites.empty())
    {
      r.where = plain(sites.front().function) + " " +
                location(sites.front().at->source_location());
    }
    for(const auto &k : f.parsed)
      r.parsers.insert(k.first);
    result.push_back(std::move(r));
  }
  return result;
}

void memory_probet::run(std::ostream &out, messaget &log)
{
  scan();
  std::map<std::string, std::size_t> counts;
  output_layout(out, counts);
  output_granularity(out, counts);
  output_strings(out, counts);
  output_retention(out, counts);
  output_duplication(out, counts);
  json_objectt summary;
  summary["class"] = json_stringt{"summary"};
  summary["library"] = jsont::json_boolean(library);
  summary["allocations"] = json_numbert{std::to_string(allocations.size())};
  summary["wrappers"] = json_numbert{std::to_string(wrappers.size())};
  summary["formatHelpers"] = json_numbert{
    std::to_string(returns_formatted.size() + formats_into.size())};
  json_objectt c;
  for(const auto &entry : counts)
    c[entry.first] = json_numbert{std::to_string(entry.second)};
  summary["counts"] = std::move(c);
  out << one_line(summary) << '\n';
  log.status() << "perf-findings: memory probe: " << allocations.size()
               << " allocations, " << wrappers.size() << " wrappers, "
               << fields.size() << " string members and globals, "
               << inserted.size() << " insertions, " << duplicated.size()
               << " duplications" << messaget::eom;
}
} // namespace

void perf_memory_probe(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const perf_function_pointerst &function_pointers,
  const std::optional<std::set<irep_idt>> &exported,
  std::ostream &out,
  messaget &log)
{
  memory_probet probe{goto_model, ns, function_pointers, exported};
  probe.run(out, log);
}

std::vector<perf_string_representationt> perf_memory_string_representations(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const perf_function_pointerst &function_pointers,
  const std::optional<std::set<irep_idt>> &exported)
{
  memory_probet probe{goto_model, ns, function_pointers, exported};
  return probe.string_representations();
}
