/*******************************************************************\

Module: Performance findings: memory facts

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: memory facts

#include "perf_memory_facts.h"

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/expr_util.h>
#include <util/ieee_float.h>
#include <util/json.h>
#include <util/message.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/pointer_offset_size.h>
#include <util/replace_expr.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/std_types.h>
#include <util/string_constant.h>
#include <util/symbol.h>

#include <goto-programs/goto_model.h>

#include <analyses/natural_loops.h>
#include <ansi-c/padding.h>
#include <langapi/language_util.h>
#include <linking/static_lifetime_init.h>

#include "perf_findings.h"
#include "perf_function_context.h"
#include "perf_function_pointers.h"
#include "perf_gating.h"
#include "perf_summary.h"
#include "perf_util.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>

// ---------------------------------------------------------------------
// Allocator model
// ---------------------------------------------------------------------

std::string as_string(perf_allocatort allocator)
{
  switch(allocator)
  {
  case perf_allocatort::GLIBC:
    return "glibc";
  case perf_allocatort::TALLOC:
    return "talloc";
  case perf_allocatort::APR_POOL:
    return "apr-pool";
  case perf_allocatort::NGX_POOL:
    return "ngx-pool";
  case perf_allocatort::PALLOC:
    return "palloc";
  case perf_allocatort::OBSTACK:
    return "obstack";
  case perf_allocatort::UNKNOWN:
    return "unknown";
  case perf_allocatort::POOL:
    return "pool";
  case perf_allocatort::PALLOC_GENERATION:
    return "palloc-generation";
  }
  UNREACHABLE;
}

/// \return \p n rounded up to a multiple of \p m
static mp_integer round_up(const mp_integer &n, const mp_integer &m)
{
  return (n + m - 1) / m * m;
}

/// \return glibc's chunk size for a request of \p request bytes on a
///   64-bit target: checked_request2size, request + SIZE_SZ +
///   MALLOC_ALIGN_MASK rounded down to MALLOC_ALIGNMENT, at least MINSIZE
static mp_integer glibc_chunk(const mp_integer &request)
{
  const mp_integer rs =
    request + perf_glibc_size_field + (perf_glibc_alignment - 1);
  if(rs < perf_glibc_min_chunk)
    return perf_glibc_min_chunk;
  return rs / perf_glibc_alignment * perf_glibc_alignment;
}

mp_integer
perf_allocated_bytes(perf_allocatort allocator, const mp_integer &request)
{
  const mp_integer n = request < 0 ? mp_integer{0} : request;
  switch(allocator)
  {
  case perf_allocatort::GLIBC:
    return glibc_chunk(n);
  case perf_allocatort::TALLOC:
    // malloc(TC_HDR_SIZE + size) in __talloc_with_prefix
    return glibc_chunk(n + perf_talloc_header);
  case perf_allocatort::APR_POOL:
  case perf_allocatort::NGX_POOL:
    return round_up(n, 8);
  case perf_allocatort::PALLOC:
  {
    if(n > perf_palloc_chunk_limit)
    {
      // AllocSetAllocLarge: a dedicated block of MAXALIGN(size) plus the
      // block and chunk headers, from malloc
      return glibc_chunk(
        round_up(n, 8) + perf_palloc_block_header + perf_palloc_chunk_header);
    }
    // the freelist chunk: 1 << (k + ALLOC_MINBITS) bytes, at least 8
    mp_integer chunk = 8;
    while(chunk < n)
      chunk *= 2;
    return chunk + perf_palloc_chunk_header;
  }
  case perf_allocatort::OBSTACK:
    return round_up(n, 16);
  case perf_allocatort::UNKNOWN:
    return n;
  case perf_allocatort::POOL:
    return round_up(n, 8);
  case perf_allocatort::PALLOC_GENERATION:
    return round_up(n, 8) + perf_palloc_chunk_header;
  }
  UNREACHABLE;
}

namespace
{
using targett = goto_programt::const_targett;

/// An allocation function of the table.
struct allocatort
{
  /// The arguments whose product is the size.
  std::vector<std::size_t> size_arguments;
  perf_allocatort family = perf_allocatort::GLIBC;
  bool pool = false;
  /// realloc and relatives: the argument that is the old block.
  std::optional<std::size_t> resized;
  /// A string duplication: the source argument (the size is not known).
  std::optional<std::size_t> copied;
};

const std::map<std::string, allocatort> &base_allocators()
{
  using a = perf_allocatort;
  static const std::map<std::string, allocatort> table{
    {"malloc", {{0}}},
    {"calloc", {{0, 1}}},
    {"realloc", {{1}, a::GLIBC, false, 0}},
    {"reallocarray", {{1, 2}, a::GLIBC, false, 0}},
    {"valloc", {{0}}},
    {"pvalloc", {{0}}},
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
    {"g_realloc", {{1}, a::GLIBC, false, 0}},
    {"g_realloc_n", {{1, 2}, a::GLIBC, false, 0}},
    {"g_try_realloc", {{1}, a::GLIBC, false, 0}},
    {"g_slice_alloc", {{0}}},
    {"g_slice_alloc0", {{0}}},
    {"xmalloc", {{0}}},
    {"xzalloc", {{0}}},
    {"xcalloc", {{0, 1}}},
    {"xrealloc", {{1}, a::GLIBC, false, 0}},
    {"emalloc", {{0}}},
    {"ecalloc", {{0, 1}}},
    {"CRYPTO_malloc", {{0}}},
    {"CRYPTO_zalloc", {{0}}},
    {"CRYPTO_realloc", {{1}, a::GLIBC, false, 0}},
    {"ch_malloc", {{0}}},
    {"ch_calloc", {{0, 1}}},
    {"ch_realloc", {{1}, a::GLIBC, false, 0}},
    {"ber_memalloc", {{0}}},
    {"ber_memcalloc", {{0, 1}}},
    {"ber_memrealloc", {{1}, a::GLIBC, false, 0}},
    {"_Znwm", {{0}}},
    {"_Znam", {{0}}},
    {"__new", {{0}}},
    {"__new_array", {{0}}},
    {"apr_palloc", {{1}, a::APR_POOL, true}},
    {"apr_pcalloc", {{1}, a::APR_POOL, true}},
    {"ngx_palloc", {{1}, a::NGX_POOL, true}},
    {"ngx_pnalloc", {{1}, a::NGX_POOL, true}},
    {"ngx_pcalloc", {{1}, a::NGX_POOL, true}},
    {"ngx_alloc", {{0}}},
    {"ngx_calloc", {{0}}},
    {"talloc_named_const", {{1}, a::TALLOC, true}},
    {"_talloc_zero", {{1}, a::TALLOC, true}},
    {"_talloc_array", {{1, 2}, a::TALLOC, true}},
    {"_talloc_zero_array", {{1, 2}, a::TALLOC, true}},
    {"_talloc_realloc", {{2}, a::TALLOC, true, 1}},
    {"_talloc_realloc_array", {{2, 3}, a::TALLOC, true, 1}},
    {"talloc_size", {{1}, a::TALLOC, true}},
    {"palloc", {{0}, a::PALLOC, true}},
    {"palloc0", {{0}, a::PALLOC, true}},
    {"palloc_extended", {{0}, a::PALLOC, true}},
    {"pcalloc", {{1}, a::POOL, true}},
    {"MemoryContextAlloc", {{1}, a::PALLOC, true}},
    {"MemoryContextAllocZero", {{1}, a::PALLOC, true}},
    {"MemoryContextAllocExtended", {{1}, a::PALLOC, true}},
    {"repalloc", {{1}, a::PALLOC, true, 0}},
    {"obstack_alloc", {{1}, a::OBSTACK, true}},
    {"i_malloc", {{0}}},
    {"i_realloc", {{2}, a::GLIBC, false, 0}},
    {"p_malloc", {{1}, a::GLIBC, true}},
    {"p_realloc", {{3}, a::GLIBC, true, 1}},
    {"t_malloc0", {{0}, a::GLIBC, true}},
    {"t_malloc_no0", {{0}, a::GLIBC, true}},
    {"strdup", {{}, a::GLIBC, false, {}, 0}},
    {"__strdup", {{}, a::GLIBC, false, {}, 0}},
    {"strndup", {{}, a::GLIBC, false, {}, 0}},
    {"__strndup", {{}, a::GLIBC, false, {}, 0}},
    {"g_strdup", {{}, a::GLIBC, false, {}, 0}},
    {"g_strndup", {{}, a::GLIBC, false, {}, 0}},
    {"g_memdup", {{1}, a::GLIBC, false, {}, 0}},
    {"g_memdup2", {{1}, a::GLIBC, false, {}, 0}},
    {"xstrdup", {{}, a::GLIBC, false, {}, 0}},
    {"xstrndup", {{}, a::GLIBC, false, {}, 0}},
    {"ch_strdup", {{}, a::GLIBC, false, {}, 0}},
    {"ber_strdup", {{}, a::GLIBC, false, {}, 0}},
    {"pstrdup", {{}, a::PALLOC, true, {}, 0}},
    {"apr_pstrdup", {{}, a::APR_POOL, true, {}, 1}},
    {"apr_pstrndup", {{}, a::APR_POOL, true, {}, 1}},
    {"apr_pmemdup", {{2}, a::APR_POOL, true, {}, 1}},
    {"talloc_strdup", {{}, a::TALLOC, true, {}, 1}},
    {"talloc_strndup", {{}, a::TALLOC, true, {}, 1}},
  };
  return table;
}

/// \return true if \p name frees its argument \p index
bool frees_argument(const std::string &name, std::size_t index)
{
  static const std::map<std::string, std::size_t> table{
    {"free", 0},
    {"cfree", 0},
    {"g_free", 0},
    {"g_free_sized", 0},
    {"xfree", 0},
    {"efree", 0},
    {"ch_free", 0},
    {"ber_memfree", 0},
    {"CRYPTO_free", 0},
    {"OPENSSL_free", 0},
    {"pfree", 0},
    {"_talloc_free", 0},
    {"talloc_free", 0},
    {"talloc_unlink", 1},
    {"ngx_pfree", 1},
    {"ngx_free", 0},
    {"g_slice_free1", 1},
    {"g_object_unref", 0},
    {"g_hash_table_unref", 0},
    {"g_hash_table_destroy", 0},
    {"_ZdlPv", 0},
    {"_ZdaPv", 0},
    {"_ZdlPvm", 0},
    {"__delete", 0},
    {"__delete_array", 0},
  };
  const auto entry = table.find(name);
  return entry != table.end() && entry->second == index;
}

/// An insertion of the table: the container argument, the element
/// arguments, the style, and whether the call returns the new head of a
/// list (GList, GSList).
struct insertiont
{
  std::size_t container;
  std::vector<std::size_t> elements;
  const char *style;
  bool returns_head = false;
};

const std::map<std::string, insertiont> &insertions()
{
  static const std::map<std::string, insertiont> table{
    {"g_hash_table_insert", {0, {1, 2}, "glib-hash"}},
    {"g_hash_table_replace", {0, {1, 2}, "glib-hash"}},
    {"g_hash_table_add", {0, {1}, "glib-hash"}},
    {"g_tree_insert", {0, {1, 2}, "glib-tree"}},
    {"g_tree_replace", {0, {1, 2}, "glib-tree"}},
    {"g_tree_insert_node", {0, {1, 2}, "glib-tree"}},
    {"g_tree_replace_node", {0, {1, 2}, "glib-tree"}},
    {"g_ptr_array_add", {0, {1}, "glib-ptr-array"}},
    {"g_ptr_array_insert", {0, {2}, "glib-ptr-array"}},
    {"g_ptr_array_extend", {0, {}, "glib-ptr-array"}},
    {"g_array_append_vals", {0, {1}, "glib-array"}},
    {"g_array_prepend_vals", {0, {1}, "glib-array"}},
    {"g_array_insert_vals", {0, {2}, "glib-array"}},
    {"g_queue_push_head", {0, {1}, "glib-queue"}},
    {"g_queue_push_tail", {0, {1}, "glib-queue"}},
    {"g_queue_push_nth", {0, {1}, "glib-queue"}},
    {"g_queue_insert_sorted", {0, {1}, "glib-queue"}},
    {"g_queue_push_head_link", {0, {1}, "glib-queue"}},
    {"g_queue_push_tail_link", {0, {1}, "glib-queue"}},
    {"g_list_append", {0, {1}, "glib-list", true}},
    {"g_list_prepend", {0, {1}, "glib-list", true}},
    {"g_list_insert", {0, {1}, "glib-list", true}},
    {"g_list_insert_sorted", {0, {1}, "glib-list", true}},
    {"g_list_insert_before", {0, {2}, "glib-list", true}},
    {"g_slist_append", {0, {1}, "glib-slist", true}},
    {"g_slist_prepend", {0, {1}, "glib-slist", true}},
    {"g_slist_insert", {0, {1}, "glib-slist", true}},
    {"g_slist_insert_sorted", {0, {1}, "glib-slist", true}},
    {"g_sequence_append", {0, {1}, "glib-sequence"}},
    {"g_sequence_prepend", {0, {1}, "glib-sequence"}},
    {"g_sequence_insert_sorted", {0, {1}, "glib-sequence"}},
    {"apr_hash_set", {0, {1, 3}, "apr-hash"}},
    {"apr_table_set", {0, {1, 2}, "apr-table"}},
    {"apr_table_setn", {0, {1, 2}, "apr-table"}},
    {"apr_table_add", {0, {1, 2}, "apr-table"}},
    {"apr_table_addn", {0, {1, 2}, "apr-table"}},
    {"apr_array_push", {0, {}, "apr-array"}},
    {"tsearch", {1, {0}, "tsearch"}},
    {"hsearch", {1, {0}, "hsearch"}},
    {"lh_insert", {0, {1}, "openssl-lhash"}},
    {"OPENSSL_LH_insert", {0, {1}, "openssl-lhash"}},
    {"OPENSSL_sk_push", {0, {1}, "openssl-stack"}},
    {"OPENSSL_sk_insert", {0, {1}, "openssl-stack"}},
    {"OPENSSL_sk_unshift", {0, {1}, "openssl-stack"}},
    {"avl_insert", {0, {1}, "avl"}},
    {"ldap_avl_insert", {0, {1}, "avl"}},
    {"tavl_insert", {0, {1}, "avl"}},
    {"ldap_tavl_insert", {0, {1}, "avl"}},
    {"hash_insert", {0, {1}, "hash"}},
  };
  return table;
}

/// Removals of the table: the container argument and how.
const std::map<std::string, std::pair<std::size_t, const char *>> &removals()
{
  static const std::map<std::string, std::pair<std::size_t, const char *>>
    table = []
  {
    std::map<std::string, std::pair<std::size_t, const char *>> t;
    for(const char *n :
        {"g_hash_table_remove",
         "g_hash_table_steal",
         "g_hash_table_steal_extended",
         "g_hash_table_foreach_remove",
         "g_hash_table_foreach_steal",
         "g_tree_remove",
         "g_tree_steal",
         "g_ptr_array_remove",
         "g_ptr_array_remove_index",
         "g_ptr_array_remove_index_fast",
         "g_ptr_array_remove_fast",
         "g_ptr_array_remove_range",
         "g_ptr_array_steal_index",
         "g_ptr_array_steal_index_fast",
         "g_array_remove_index",
         "g_array_remove_index_fast",
         "g_array_remove_range",
         "g_queue_remove",
         "g_queue_remove_all",
         "g_queue_delete_link",
         "g_queue_unlink",
         "g_list_remove",
         "g_list_remove_all",
         "g_list_remove_link",
         "g_list_delete_link",
         "g_slist_remove",
         "g_slist_remove_all",
         "g_slist_remove_link",
         "g_slist_delete_link",
         "g_sequence_remove",
         "apr_table_unset",
         "lh_delete",
         "OPENSSL_LH_delete",
         "OPENSSL_sk_delete",
         "OPENSSL_sk_delete_ptr",
         "avl_delete",
         "ldap_avl_delete",
         "tavl_delete",
         "ldap_tavl_delete",
         "hash_delete",
         "hash_remove"})
    {
      t.emplace(n, std::make_pair(std::size_t{0}, "remove"));
    }
    for(const char *n :
        {"g_queue_pop_head",
         "g_queue_pop_tail",
         "g_queue_pop_nth",
         "g_queue_pop_head_link",
         "g_queue_pop_tail_link",
         "g_ptr_array_steal",
         "g_array_steal",
         "apr_array_pop",
         "OPENSSL_sk_pop",
         "OPENSSL_sk_shift"})
    {
      t.emplace(n, std::make_pair(std::size_t{0}, "pop"));
    }
    for(const char *n :
        {"g_hash_table_remove_all",
         "g_hash_table_steal_all",
         "g_tree_remove_all",
         "g_queue_clear",
         "g_queue_clear_full",
         "g_ptr_array_set_size",
         "g_array_set_size",
         "apr_hash_clear",
         "apr_array_clear",
         "apr_table_clear",
         "OPENSSL_sk_zero"})
    {
      t.emplace(n, std::make_pair(std::size_t{0}, "clear"));
    }
    for(const char *n : {"g_hash_table_destroy", "g_hash_table_unref",
                         "g_tree_destroy",       "g_tree_unref",
                         "g_ptr_array_free",     "g_ptr_array_unref",
                         "g_array_free",         "g_array_unref",
                         "g_queue_free",         "g_queue_free_full",
                         "g_list_free",          "g_list_free_full",
                         "g_slist_free",         "g_slist_free_full",
                         "g_sequence_free",      "lh_free",
                         "OPENSSL_LH_free",      "OPENSSL_sk_free",
                         "OPENSSL_sk_pop_free",  "avl_free",
                         "ldap_avl_free",        "tavl_free",
                         "ldap_tavl_free"})
    {
      t.emplace(n, std::make_pair(std::size_t{0}, "destroy"));
    }
    t.emplace("tdelete", std::make_pair(std::size_t{1}, "remove"));
    t.emplace("tdestroy", std::make_pair(std::size_t{0}, "destroy"));
    return t;
  }();
  return table;
}

/// \return true if \p name returns the size of the container it is passed
///   as its first argument
bool is_size_function(const std::string &name)
{
  static const std::set<std::string> names{
    "g_hash_table_size",
    "g_tree_nnodes",
    "g_list_length",
    "g_slist_length",
    "g_queue_get_length",
    "g_sequence_get_length",
    "apr_hash_count",
    "lh_num_items",
    "OPENSSL_LH_num_items",
    "OPENSSL_sk_num",
    "avl_count",
    "tavl_count"};
  return names.count(name) != 0;
}

/// \return true if \p name only reads its pointer arguments, or writes
///   bytes into them, without keeping them (string and memory functions,
///   formatted output, input into buffers)
bool keeps_no_pointer(const std::string &name)
{
  static const std::set<std::string> names{
    "memcpy",
    "memmove",
    "memset",
    "memcmp",
    "memchr",
    "bzero",
    "strcpy",
    "strncpy",
    "strlcpy",
    "strcat",
    "strncat",
    "strlcat",
    "strcmp",
    "strncmp",
    "strlen",
    "strnlen",
    "strchr",
    "strrchr",
    "strstr",
    "sprintf",
    "snprintf",
    "printf",
    "fprintf",
    "vsnprintf",
    "sscanf",
    "read",
    "recv",
    "fread",
    "fgets",
    "write",
    "send",
    "fwrite",
    "puts",
    "fputs",
    "strcasecmp",
    "explicit_bzero",
    "__memcpy_chk",
    "__memset_chk",
    "__strcpy_chk",
    "__sprintf_chk",
    "__snprintf_chk",
    "__fprintf_chk",
    "__printf_chk",
    "__builtin_memcpy",
    "__builtin_memset",
    "__builtin___memcpy_chk",
    "__builtin___memset_chk",
    "__builtin___strcpy_chk",
    "__builtin___snprintf_chk",
    "__builtin___sprintf_chk",
    "pthread_mutex_init",
    "pthread_mutex_lock",
    "pthread_mutex_unlock",
    "pthread_mutex_destroy",
    "pthread_cond_init",
    "pthread_cond_destroy"};
  return names.count(name) != 0;
}

/// \return true if \p name registers callbacks that run per event or per
///   request (event libraries and server frameworks, and registrars of the
///   program named for adding a watch, an event or a handler)
bool is_event_registrar(const std::string &name)
{
  static const std::set<std::string> names{
    "event_new",
    "event_assign",
    "event_set",
    "event_base_once",
    "evconnlistener_new",
    "evconnlistener_new_bind",
    "bufferevent_setcb",
    "evhttp_set_cb",
    "evhttp_set_gencb",
    "uv_read_start",
    "uv_listen",
    "uv_udp_recv_start",
    "uv_poll_start",
    "g_io_add_watch",
    "g_io_add_watch_full",
    "g_source_set_callback",
    "g_signal_connect_data",
    "g_socket_create_source",
    "sd_event_add_io",
    "sd_event_add_defer",
    "verto_add_io",
    "ap_register_output_filter",
    "ap_register_input_filter",
    "ap_register_output_filter_protocol",
    "aeCreateFileEvent",
    "ev_io_init",
    "ev_set_cb"};
  if(names.count(name) != 0)
    return true;
  static const std::set<std::string> init_hooks{
    "ap_hook_post_config",
    "ap_hook_pre_config",
    "ap_hook_open_logs",
    "ap_hook_child_init",
    "ap_hook_test_config",
    "ap_hook_check_config",
    "ap_hook_optional_fn_retrieve",
    "ap_hook_drop_privileges",
    "ap_hook_pre_mpm",
    "ap_hook_mpm"};
  if(name.rfind("ap_hook_", 0) == 0)
    return init_hooks.count(name) == 0;
  // the words of a registrar of per-event callbacks of the program itself
  // (CUPS's cupsdAddSelect, Unbound's comm_point callbacks)
  bool add = false;
  bool event = false;
  for(const auto &w : perf_aspace_name_words(name))
  {
    add |= w == "add" || w == "set" || w == "register" || w == "watch" ||
           w == "create" || w == "new";
    event |= w == "select" || w == "poll" || w == "epoll" || w == "watch" ||
             w == "io" || w == "fd" || w == "event" || w == "listen" ||
             w == "accept" || w == "handler" || w == "callback";
  }
  return add && event;
}

/// \return true if a function stored in the member \p member (text
///   `type.member`) handles events or requests
bool is_handler_member(const std::string &member)
{
  const auto dot = member.rfind('.');
  const std::string name =
    dot == std::string::npos ? member : member.substr(dot + 1);
  static const std::set<std::string> words{
    "handler",
    "handlers",
    "handle",
    "callback",
    "callbacks",
    "cb",
    "read",
    "write",
    "recv",
    "send",
    "accept",
    "request",
    "process",
    "event",
    "events",
    "input",
    "output",
    "filter",
    "on"};
  for(const auto &w : perf_aspace_name_words(name))
  {
    if(words.count(w) != 0)
      return true;
  }
  return false;
}

/// \return true if the name of \p function says that it handles requests
///   or connections (accept, or read, handle or process with request,
///   client, connection, session, query, message or packet)
bool is_request_handler_name(const irep_idt &function)
{
  bool verb = false;
  bool object = false;
  for(const auto &w :
      perf_aspace_name_words(perf_aspace_display_name(function)))
  {
    if(w == "accept")
      return true;
    verb |= w == "read" || w == "recv" || w == "handle" || w == "handler" ||
            w == "process" || w == "serve" || w == "dispatch";
    object |= w == "request" || w == "req" || w == "client" || w == "conn" ||
              w == "connection" || w == "session" || w == "query" ||
              w == "message" || w == "msg" || w == "packet" || w == "pkt";
  }
  return verb && object;
}

/// \return true if the name of \p function says that it configures or
///   parses options (as the probe: config, conf, cfg, configuration,
///   settings, option(s), opt(s), rc, args, argv, getopt, cmdline, usage)
bool is_config_name(const irep_idt &function)
{
  static const std::set<std::string> words{
    "register", "registration", "install",  "setup",         "cnf",
    "config",   "conf",         "cfg",      "configuration", "settings",
    "option",   "options",      "opt",      "opts",          "rc",
    "args",     "argv",         "getopt",   "cmdline",       "usage",
    "reload",   "reread",       "rehash",   "reconfigure",   "reconfig",
    "sighup",   "hup",          "readconf", "reinit"};
  const auto all = perf_aspace_name_words(perf_aspace_display_name(function));
  for(const auto &w : all)
  {
    if(words.count(w) != 0)
      return true;
  }
  // a hook registration function generated by APR's hook macros
  // (ap_hook_handler, apr_hook_...): a prefix, then the word hook
  return all.size() > 2 && all[1] == "hook";
}

/// \return true if the name of \p function says that it ends an object's
///   life or removes from a collection (close, destroy, free, cleanup, ...)
bool is_release_name(const std::string &function)
{
  static const std::set<std::string> words{
    "close",      "destroy", "free",    "cleanup",  "clean",    "fini",
    "finish",     "release", "delete",  "del",      "remove",   "rm",
    "unref",      "drop",    "expire",  "evict",    "purge",    "flush",
    "reset",      "clear",   "dispose", "finalize", "teardown", "shutdown",
    "unregister", "unlink",  "detach",  "pop",      "dequeue",  "gc",
    "prune",      "trim",    "dealloc", "deinit",   "term",     "kill",
    "end",        "done",    "discard", "reap",     "cfree"};
  for(const auto &w : perf_aspace_name_words(function))
  {
    if(words.count(w) != 0)
      return true;
  }
  return false;
}

/// \return true if the name \p name says that the function removes an
///   element from a container (remove, del, delete, erase, unlink, pop,
///   dequeue, steal, evict, expire, purge, prune, detach, extract, clear)
bool is_removal_call_name(const std::string &name)
{
  static const std::set<std::string> words{
    "remove",
    "rm",
    "del",
    "delete",
    "erase",
    "unlink",
    "pop",
    "dequeue",
    "steal",
    "evict",
    "expire",
    "purge",
    "prune",
    "detach",
    "extract",
    "clear"};
  for(const auto &w : perf_aspace_name_words(name))
  {
    if(words.count(w) != 0)
      return true;
  }
  return false;
}

/// \return true if \p name registers a cleanup or destructor callback
bool is_cleanup_registrar(const std::string &name)
{
  for(const auto &w : perf_aspace_name_words(name))
  {
    if(
      w == "cleanup" || w == "destructor" || w == "destroy" || w == "free" ||
      w == "atexit" || w == "dtor" || w == "unref")
    {
      return true;
    }
  }
  return false;
}

/// \return true if \p name registers httpd hooks that run at start-up or
///   once per child process (post_config, open_logs, child_init, ...; not
///   ap_hook_mpm, whose function runs the server)
bool is_startup_hook(const std::string &name)
{
  static const std::set<std::string> names{
    "ap_hook_post_config",
    "ap_hook_pre_config",
    "ap_hook_open_logs",
    "ap_hook_child_init",
    "ap_hook_test_config",
    "ap_hook_check_config",
    "ap_hook_optional_fn_retrieve",
    "ap_hook_drop_privileges",
    "ap_hook_pre_mpm",
    "ap_hook_mpm_register_timed_callback",
    "ap_hook_mpm_query",
    "ap_hook_mpm_get_name",
    "ap_hook_child_status",
    "ap_hook_end_generation",
    "ap_hook_child_stopping",
    "ap_hook_child_stopped"};
  return names.count(name) != 0;
}

/// \return true if \p name registers httpd hooks that run per request
///   (the request hooks of httpd 2.4's include/http_request.h,
///   http_protocol.h and http_config.h)
bool is_httpd_request_hook(const std::string &name)
{
  static const std::set<std::string> names{
    "ap_hook_create_request",
    "ap_hook_pre_read_request",
    "ap_hook_post_read_request",
    "ap_hook_pre_translate_name",
    "ap_hook_translate_name",
    "ap_hook_map_to_storage",
    "ap_hook_header_parser",
    "ap_hook_access_checker",
    "ap_hook_access_checker_ex",
    "ap_hook_check_user_id",
    "ap_hook_auth_checker",
    "ap_hook_type_checker",
    "ap_hook_fixups",
    "ap_hook_handler",
    "ap_hook_quick_handler",
    "ap_hook_insert_filter",
    "ap_hook_insert_error_filter",
    "ap_hook_log_transaction"};
  return names.count(name) != 0;
}

/// \return true if \p name registers httpd hooks that run once per
///   connection (include/http_connection.h, and the protocol hooks of
///   include/http_protocol.h that switch a connection's protocol)
bool is_httpd_connection_hook(const std::string &name)
{
  static const std::set<std::string> names{
    "ap_hook_create_connection",
    "ap_hook_pre_connection",
    "ap_hook_process_connection",
    "ap_hook_pre_close_connection",
    "ap_hook_protocol_switch",
    "ap_hook_protocol_propose",
    "ap_hook_protocol_get"};
  return names.count(name) != 0;
}

/// \return true if \p name registers handlers of configuration directives
///   or options (rsyslog's `regCfSysLineHdlr`, `register_directive`,
///   `add_config_handler`): the handlers run while the configuration is
///   read, not per request
bool is_config_registrar(const std::string &name)
{
  bool verb = false;
  bool config = false;
  for(const auto &w : perf_aspace_name_words(name))
  {
    verb |= w == "reg" || w == "register" || w == "add" || w == "set" ||
            w == "install" || w == "define" || w == "declare";
    config |= w == "cf" || w == "cfsysline" || w == "cfg" || w == "conf" ||
              w == "config" || w == "configuration" || w == "directive" ||
              w == "directives" || w == "cmd" || w == "command" ||
              w == "option" || w == "options" || w == "opt" || w == "keyword" ||
              w == "param" || w == "parameter" || w == "setting" ||
              w == "settings";
  }
  return verb && config;
}

/// \return true if the identifier \p name says it is a time, an expiry or
///   a lifetime (expires, ttl, deadline, timeout, ...)
bool is_expiry_name(const std::string &name)
{
  static const std::set<std::string> words{
    "expire",    "expires",  "expired", "expiry",   "expiration", "expiring",
    "ttl",       "deadline", "timeout", "stale",    "lifetime",   "age",
    "maxage",    "mtime",    "atime",   "lastused", "last_used",  "idle",
    "timestamp", "now",      "time"};
  for(const auto &w : perf_aspace_name_words(name))
  {
    if(words.count(w) != 0)
      return true;
  }
  return false;
}

/// Lookups by key: the container argument.
const std::map<std::string, std::size_t> &lookups()
{
  static const std::map<std::string, std::size_t> table{
    {"g_hash_table_lookup", 0},
    {"g_hash_table_lookup_extended", 0},
    {"g_hash_table_contains", 0},
    {"g_tree_lookup", 0},
    {"g_tree_lookup_extended", 0},
    {"g_tree_search", 0},
    {"apr_hash_get", 0},
    {"apr_table_get", 0},
    {"tfind", 1},
    {"lh_retrieve", 0},
    {"OPENSSL_LH_retrieve", 0},
    {"avl_find", 0},
    {"ldap_avl_find", 0},
    {"tavl_find", 0},
    {"ldap_tavl_find", 0},
    {"hash_lookup", 0},
    {"hash_find", 0}};
  return table;
}

/// \return the key argument of the keyed insertion \p name (hash tables
///   and trees), if it has one
std::optional<std::size_t> key_argument(const std::string &name)
{
  static const std::set<std::string> second{
    "g_hash_table_insert",
    "g_hash_table_replace",
    "g_hash_table_add",
    "g_tree_insert",
    "g_tree_replace",
    "g_tree_insert_node",
    "g_tree_replace_node",
    "apr_hash_set",
    "apr_table_set",
    "apr_table_setn",
    "apr_table_add",
    "apr_table_addn"};
  if(second.count(name) != 0)
    return 1;
  return {};
}

/// \return the lifetime class of a pool that is a member of a struct named
///   \p tag (`request_rec`, `conn_rec`, `ngx_cycle_s`, ...) or a member or
///   global named \p member (`pconf`, `pglobal`)
perf_pool_classt
pool_class_of_names(const std::string &tag, const std::string &member)
{
  for(const auto &w : perf_aspace_name_words(member))
  {
    if(w == "pconf" || w == "pglobal" || w == "gpool" || w == "global")
      return perf_pool_classt::PROCESS;
    if(w == "ptemp" || w == "temp" || w == "tmp" || w == "scratch")
      return perf_pool_classt::TRANSIENT;
    if(w == "ptrans" || w == "pconn")
      return perf_pool_classt::CONNECTION;
  }
  const auto words = perf_aspace_name_words(tag);
  const auto any = [&words](std::initializer_list<const char *> list)
  {
    for(const auto &w : words)
    {
      for(const char *x : list)
      {
        if(w == x)
          return true;
      }
    }
    return false;
  };
  if(any(
       {"cmd",
        "conf",
        "config",
        "cfg",
        "parms",
        "directive",
        "configuration",
        "loadparm",
        "param",
        "params",
        "settings",
        "options"}))
  {
    return perf_pool_classt::CONFIGURATION;
  }
  if(any({"request", "req", "stream", "transaction", "txn", "subrequest"}))
    return perf_pool_classt::REQUEST;
  if(any({"conn", "connection", "session", "client", "peer"}))
    return perf_pool_classt::CONNECTION;
  if(any({"server", "srv", "vhost", "listener", "worker"}))
    return perf_pool_classt::SERVER;
  if(any({"process", "cycle", "global", "globals", "daemon", "main", "module"}))
    return perf_pool_classt::PROCESS;
  return perf_pool_classt::UNKNOWN;
}

/// \return true if the function \p name reads a message or a file into
///   its arguments (`ndr_pull_uint32`, `msg_recv`, `decode_header`)
static bool is_input_name(const std::string &name)
{
  for(const auto &w : perf_aspace_name_words(name))
  {
    if(
      w == "pull" || w == "read" || w == "recv" || w == "decode" ||
      w == "unpack" || w == "unmarshal" || w == "deserialize" ||
      w == "deserialise" || w == "fread")
    {
      return true;
    }
  }
  return false;
}

/// \return true if \p name runs a function once per process
bool is_once_call(const irep_idt &name)
{
  static const std::set<std::string> names = {
    "pthread_once", "__pthread_once", "call_once", "g_once_impl"};
  return names.count(perf_aspace_display_name(name)) != 0;
}

/// \return true if the identifier \p name says it is a maximum or limit
bool is_max_name(const std::string &name)
{
  for(const auto &w : perf_aspace_name_words(name))
  {
    if(
      w == "max" || w == "maximum" || w == "limit" || w == "maxfd" ||
      w == "maxfds" || w == "nofile" || w == "dtblsize" || w == "maxconn" ||
      w == "maxclients" || w == "capacity")
    {
      return true;
    }
    if(w.size() > 3 && w.rfind("max", 0) == 0)
      return true;
  }
  return false;
}

/// \return true if the identifier \p name counts items (count, num, size,
///   len, ...), as the counter of a cap
bool is_count_name(const std::string &name)
{
  static const std::set<std::string> words{
    "count",  "cnt",   "num",      "n",       "nr",       "size",  "len",
    "length", "total", "used",     "entries", "nentries", "items", "nitems",
    "nelts",  "nmemb", "elements", "depth",   "nb",       "number"};
  for(const auto &w : perf_aspace_name_words(name))
  {
    if(words.count(w) != 0)
      return true;
  }
  return false;
}

/// \return the display name of a struct tag: without `tag-` and
///   `$link<n>`
std::string tag_display_name(
  const irep_idt &tag,
  const std::map<irep_idt, irep_idt> &typedefs)
{
  const std::string name = perf_aspace_display_name(tag);
  if(name.find("#anon") != std::string::npos)
  {
    const auto t = typedefs.find(tag);
    if(t != typedefs.end())
      return id2string(t->second);
    // an anonymous struct without a typedef: its tag spells the members
    std::ostringstream h;
    h << "#anon-" << std::hex << (std::hash<std::string>{}(name) & 0xffffffff);
    return h.str();
  }
  if(name.rfind("tag-", 0) == 0)
    return name.substr(4);
  return name;
}

/// \return true if \p type is a character type
bool is_char(const typet &type)
{
  return (type.id() == ID_signedbv || type.id() == ID_unsignedbv ||
          type.id() == ID_c_bool) &&
         to_bitvector_type(type).get_width() == 8;
}

/// \return true if \p type is an array of characters (or of arrays of
///   characters)
bool is_char_array(const typet &type)
{
  if(type.id() != ID_array)
    return false;
  const typet &e = to_array_type(type).element_type();
  return is_char(e) || is_char_array(e);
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

/// \return the struct tag of a `sizeof` in \p expr, and in \p array
///   whether it is multiplied by something that is not constant, with the
///   count in \p count
std::optional<irep_idt>
sizeof_tag(const exprt &expr, bool &array, std::optional<exprt> &count)
{
  const irept &t = expr.find(ID_C_c_sizeof_type);
  if(t.is_not_nil() && static_cast<const typet &>(t).id() == ID_struct_tag)
    return to_struct_tag_type(static_cast<const typet &>(t)).get_identifier();
  if(expr.id() == ID_mult)
  {
    std::optional<irep_idt> found;
    std::optional<exprt> variable;
    for(const auto &op : expr.operands())
    {
      bool inner = false;
      std::optional<exprt> c;
      if(const auto tag = sizeof_tag(op, inner, c))
        found = tag;
      else if(!skip_typecast(op).is_constant())
        variable = op;
    }
    if(found.has_value())
    {
      array = variable.has_value();
      count = variable;
    }
    return found;
  }
  if(expr.id() == ID_typecast)
    return sizeof_tag(to_typecast_expr(expr).op(), array, count);
  return {};
}

/// \return true if the member \p member of the struct \p tag points to the
///   same struct type (a list link: `next`, or `prev` of a doubly-linked
///   list)
bool is_self_member(
  const irep_idt &tag,
  const irep_idt &member,
  const symbol_table_baset &symbols)
{
  const symbolt *s = symbols.lookup(tag);
  if(s == nullptr || s->type.id() != ID_struct)
    return false;
  const struct_typet &type = to_struct_type(s->type);
  if(!type.has_component(member))
    return false;
  const auto t = pointee_tag(type.get_component(member).type());
  return t.has_value() && *t == tag;
}

/// \return the member of the struct \p tag that points to the same struct
///   type (a list link), if any
std::optional<irep_idt>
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

json_numbert json_number(const mp_integer &n)
{
  return json_numbert{integer2string(n)};
}
} // namespace

// ---------------------------------------------------------------------
// Layout facts
// ---------------------------------------------------------------------

std::string as_string(perf_abi_statust status)
{
  switch(status)
  {
  case perf_abi_statust::INSTALLED:
    return "installed";
  case perf_abi_statust::NOT_INSTALLED:
    return "not-installed";
  case perf_abi_statust::SOURCE:
    return "source";
  case perf_abi_statust::SYSTEM:
    return "system";
  case perf_abi_statust::UNKNOWN:
    return "unknown";
  }
  UNREACHABLE;
}

/// \return the last \p n components of the path \p path
static std::string last_components(const std::string &path, std::size_t n)
{
  std::size_t at = path.size();
  for(std::size_t i = 0; i < n; ++i)
  {
    if(at == 0)
      return path;
    const auto slash = path.rfind('/', at - 1);
    if(slash == std::string::npos)
      return path;
    at = slash;
  }
  return path.substr(at + 1);
}

bool perf_installed_headerst::load(const std::string &path)
{
  std::error_code error;
  if(std::filesystem::is_directory(path, error))
  {
    for(auto it = std::filesystem::recursive_directory_iterator{path, error};
        !error && it != std::filesystem::recursive_directory_iterator{};
        it.increment(error))
    {
      if(!it->is_regular_file(error))
        continue;
      const std::string p =
        std::filesystem::relative(it->path(), path, error).string();
      paths.insert(p);
      base_names.insert(it->path().filename().string());
    }
    return !error;
  }
  std::ifstream in{path};
  if(!in)
    return false;
  std::string line;
  while(std::getline(in, line))
  {
    while(!line.empty() && (line.back() == '\r' || line.back() == ' '))
      line.pop_back();
    if(line.empty())
      continue;
    if(line.find('/') != std::string::npos)
      paths.insert(line);
    base_names.insert(last_components(line, 1));
  }
  return true;
}

bool perf_installed_headerst::contains(const std::string &file) const
{
  const std::string base = last_components(file, 1);
  if(base_names.count(base) == 0)
    return false;
  if(paths.empty())
    return true;
  // a listed path with the same directory and name, or the same name in a
  // list of names only
  const std::string two = last_components(file, 2);
  for(const auto &p : paths)
  {
    if(
      p == two || (p.size() > two.size() &&
                   p.compare(p.size() - two.size(), two.size(), two) == 0 &&
                   p[p.size() - two.size() - 1] == '/'))
    {
      return true;
    }
  }
  // the header's directory is the source tree's include directory, which
  // is flattened when installed (include/apr.h to apr-1.0/apr.h)
  for(const auto &p : paths)
  {
    if(last_components(p, 1) == base)
      return true;
  }
  return false;
}

/// \return true if \p file is a header of the build environment
static bool is_system_file(const std::string &file)
{
  return file.rfind("/usr/include/", 0) == 0 ||
         file.rfind("/usr/lib/", 0) == 0 ||
         file.find("<built-in>") != std::string::npos;
}

/// \return true if \p file is a header (by its extension)
static bool is_header_file(const std::string &file)
{
  const auto dot = file.rfind('.');
  if(dot == std::string::npos)
    return true;
  const std::string ext = file.substr(dot + 1);
  return ext == "h" || ext == "hh" || ext == "hpp" || ext == "hxx" ||
         ext == "inc" || ext == "H";
}

std::optional<perf_member_ordert> perf_member_order(
  const struct_typet &st,
  const mp_integer &align,
  const namespacet &ns,
  std::size_t fixed)
{
  struct membert
  {
    std::size_t index;
    mp_integer size;
    mp_integer align;
  };
  std::vector<membert> members;
  const auto &components = st.components();
  for(std::size_t i = 0; i < components.size(); ++i)
  {
    const auto &c = components[i];
    if(c.get_is_padding())
      continue;
    if(c.type().id() == ID_c_bit_field)
      return {};
    const auto bits = pointer_offset_bits(c.type(), ns);
    if(!bits.has_value() || bits->get() % 8 != 0)
      return {};
    if(
      c.type().id() == ID_array && i + 1 == components.size() &&
      bits->get() == 0)
      return {};
    members.push_back(
      {i,
       bits->get() / 8,
       std::max(alignment(c.type(), ns).get(), mp_integer{1})});
  }
  fixed = std::min(fixed, members.size());
  std::stable_sort(
    members.begin() + fixed,
    members.end(),
    [](const membert &a, const membert &b) { return a.align > b.align; });
  // free gaps [begin, end) before the end of the layout, lowest first
  std::vector<std::pair<mp_integer, mp_integer>> holes;
  std::vector<std::pair<mp_integer, std::size_t>> placed;
  mp_integer end = 0;
  for(std::size_t k = 0; k < members.size(); ++k)
  {
    const membert &m = members[k];
    bool done = false;
    for(auto h = holes.begin(); k >= fixed && h != holes.end(); ++h)
    {
      const mp_integer offset = round_up(h->first, m.align);
      if(offset + m.size > h->second)
        continue;
      placed.emplace_back(offset, m.index);
      const std::pair<mp_integer, mp_integer> after{offset + m.size, h->second};
      const bool before = offset > h->first;
      if(before)
        h->second = offset;
      else
        h = holes.erase(h);
      if(after.first < after.second)
        holes.insert(before ? std::next(h) : h, after);
      done = true;
      break;
    }
    if(done)
      continue;
    const mp_integer offset = round_up(end, m.align);
    if(offset > end)
      holes.emplace_back(end, offset);
    placed.emplace_back(offset, m.index);
    end = offset + m.size;
    // no member goes between the members kept in place: they stay a
    // common initial sequence
    if(k + 1 == fixed)
      holes.clear();
  }
  std::stable_sort(
    placed.begin(),
    placed.end(),
    [](
      const std::pair<mp_integer, std::size_t> &a,
      const std::pair<mp_integer, std::size_t> &b)
    { return a.first < b.first; });
  perf_member_ordert result;
  for(const auto &p : placed)
    result.components.push_back(p.second);
  result.size = round_up(end, std::max(align, mp_integer{1}));
  return result;
}

std::optional<perf_type_layoutt> perf_type_layout(
  const symbolt &symbol,
  const namespacet &ns,
  const perf_installed_headerst &installed,
  const std::string &name)
{
  if(!symbol.is_type || symbol.type.id() != ID_struct)
    return {};
  const struct_typet &st = to_struct_type(symbol.type);
  if(st.is_incomplete() || st.components().empty())
    return {};
  const struct_tag_typet tag_type{symbol.name};
  const auto size = pointer_offset_size(tag_type, ns);
  if(!size.has_value() || size->get() == 0)
    return {};
  perf_type_layoutt layout;
  layout.tag = symbol.name;
  layout.name = name;
  layout.size = size->get();
  layout.align = alignment(tag_type, ns).get();
  layout.packed = st.get_bool(ID_C_packed);
  layout.tag_file = id2string(symbol.location.get_file());
  irep_idt previous;
  mp_integer end_of_last = 0;
  const auto &components = st.components();
  for(std::size_t i = 0; i < components.size(); ++i)
  {
    const auto &c = components[i];
    if(c.find(ID_C_pragma_pack).is_not_nil())
      layout.packed = true;
    if(!c.get_is_padding() && layout.file.empty())
    {
      layout.file = id2string(c.source_location().get_file());
      layout.line = id2string(c.source_location().get_line());
    }
    const auto bits = pointer_offset_bits(c.type(), ns);
    const auto offset = member_offset_bits(st, c.get_name(), ns);
    if(
      c.type().id() == ID_array && i + 1 == components.size() &&
      (!bits.has_value() || bits->get() == 0))
    {
      layout.flexible = true;
      continue;
    }
    if(!bits.has_value())
    {
      layout.packed = true;
      continue;
    }
    if(c.get_is_padding())
    {
      const mp_integer bytes = bits->get() / 8;
      layout.padding += bytes;
      if(offset.has_value())
      {
        perf_holet h;
        h.offset = offset->get() / 8;
        h.bytes = bytes;
        h.after = previous;
        layout.holes.push_back(h);
        if(i + 1 == components.size())
          layout.tail_padding = bytes;
      }
      continue;
    }
    previous = c.get_name();
    if(c.type().id() == ID_c_bit_field)
      layout.bitfields = true;
    if(offset.has_value())
      end_of_last = (offset->get() + bits->get() + 7) / 8;
    if(is_char_array(c.type()) && offset.has_value())
    {
      perf_inline_buffert b;
      b.member = c.get_name();
      b.offset = offset->get() / 8;
      b.bytes = bits->get() / 8;
      layout.buffers.push_back(b);
      layout.buffer_bytes += b.bytes;
    }
  }
  if(layout.tail_padding == 0 && end_of_last < layout.size && !layout.flexible)
    layout.tail_padding = layout.size - end_of_last;
  if(layout.file.empty())
  {
    layout.file = layout.tag_file;
    layout.line = id2string(symbol.location.get_line());
  }
  if(layout.tag_file == layout.file)
    layout.tag_file.clear();
  layout.best = layout.size;
  if(
    !layout.bitfields && !layout.packed && !layout.flexible && layout.align > 0)
  {
    const auto order = perf_member_order(st, layout.align, ns);
    if(order.has_value() && order->size < layout.size)
    {
      layout.best = order->size;
      for(const std::size_t i : order->components)
        layout.best_order.push_back(components[i].get_name());
    }
  }
  layout.cache_aligned = layout.align >= 64;
  if(is_system_file(layout.file))
    layout.abi = perf_abi_statust::SYSTEM;
  else if(!is_header_file(layout.file))
    layout.abi = perf_abi_statust::SOURCE;
  else if(installed.empty())
    layout.abi = perf_abi_statust::UNKNOWN;
  else if(installed.contains(layout.file))
    layout.abi = perf_abi_statust::INSTALLED;
  else
    layout.abi = perf_abi_statust::NOT_INSTALLED;
  return layout;
}

// ---------------------------------------------------------------------
// Summary facts
// ---------------------------------------------------------------------

std::string as_string(perf_memory_fatet::kindt kind)
{
  switch(kind)
  {
  case perf_memory_fatet::kindt::FREE:
    return "free";
  case perf_memory_fatet::kindt::STORE:
    return "store";
  case perf_memory_fatet::kindt::INSERT:
    return "insert";
  case perf_memory_fatet::kindt::RETURN:
    return "return";
  case perf_memory_fatet::kindt::ESCAPE:
    return "escape";
  }
  UNREACHABLE;
}

bool perf_memory_fatet::operator<(const perf_memory_fatet &other) const
{
  // where is for reports only
  return std::tie(kind, key, root) <
         std::tie(other.kind, other.key, other.root);
}

bool perf_memory_fatet::operator==(const perf_memory_fatet &other) const
{
  return kind == other.kind && key == other.key && root == other.root;
}

bool perf_container_effectt::operator<(
  const perf_container_effectt &other) const
{
  return std::tie(key, root, how, capped, evicts, guard, element) <
         std::tie(
           other.key,
           other.root,
           other.how,
           other.capped,
           other.evicts,
           other.guard,
           other.element);
}

std::string as_string(perf_removal_guardt guard)
{
  switch(guard)
  {
  case perf_removal_guardt::NONE:
    return "";
  case perf_removal_guardt::OTHER:
    return "other";
  case perf_removal_guardt::COUNT:
    return "count";
  case perf_removal_guardt::EXPIRY:
    return "expiry";
  }
  UNREACHABLE;
}

perf_removal_guardt perf_removal_guard_of(const std::string &text)
{
  if(text == "other")
    return perf_removal_guardt::OTHER;
  if(text == "count")
    return perf_removal_guardt::COUNT;
  if(text == "expiry")
    return perf_removal_guardt::EXPIRY;
  return perf_removal_guardt::NONE;
}

std::string as_string(perf_pool_classt pool)
{
  switch(pool)
  {
  case perf_pool_classt::UNKNOWN:
    return "unknown";
  case perf_pool_classt::TRANSIENT:
    return "transient";
  case perf_pool_classt::REQUEST:
    return "request";
  case perf_pool_classt::CONNECTION:
    return "connection";
  case perf_pool_classt::SERVER:
    return "server";
  case perf_pool_classt::PROCESS:
    return "process";
  case perf_pool_classt::CONFIGURATION:
    return "configuration";
  }
  UNREACHABLE;
}

bool perf_memory_summaryt::operator==(const perf_memory_summaryt &other) const
{
  auto same = [](
                const std::set<perf_container_effectt> &a,
                const std::set<perf_container_effectt> &b)
  {
    return a.size() == b.size() &&
           std::equal(
             a.begin(),
             a.end(),
             b.begin(),
             [](
               const perf_container_effectt &x, const perf_container_effectt &y)
             { return !(x < y) && !(y < x); });
  };
  return parameter_fates == other.parameter_fates &&
         same(inserts, other.inserts) && same(removes, other.removes) &&
         fresh_sites == other.fresh_sites && fresh_out == other.fresh_out &&
         returned_loads == other.returned_loads;
}

std::string as_string(perf_instance_kindt kind)
{
  switch(kind)
  {
  case perf_instance_kindt::NONE:
    return "none";
  case perf_instance_kindt::ONE_OFF:
    return "one-off";
  case perf_instance_kindt::EXPORTED:
    return "exported";
  case perf_instance_kindt::CALLBACK:
    return "callback";
  case perf_instance_kindt::CLIENT_LOOP:
    return "client-loop";
  case perf_instance_kindt::PER_REQUEST:
    return "per-request";
  case perf_instance_kindt::LOOP:
    return "loop";
  case perf_instance_kindt::EVENT_LOOP:
    return "event-loop";
  }
  UNREACHABLE;
}

std::string as_string(perf_lifetimet lifetime)
{
  switch(lifetime)
  {
  case perf_lifetimet::UNKNOWN:
    return "unknown";
  case perf_lifetimet::TRANSIENT:
    return "transient";
  case perf_lifetimet::ESCAPES:
    return "escapes";
  case perf_lifetimet::RETURNED:
    return "returned";
  case perf_lifetimet::OWNED:
    return "owned";
  case perf_lifetimet::PARAMETER:
    return "parameter";
  case perf_lifetimet::LONG_LIVED:
    return "long-lived";
  case perf_lifetimet::GLOBAL:
    return "global";
  }
  UNREACHABLE;
}

std::optional<perf_allocatort> perf_allocator_family(const std::string &name)
{
  const auto &table = base_allocators();
  const auto entry = table.find(name);
  if(entry == table.end())
    return {};
  return entry->second.family;
}

// ---------------------------------------------------------------------
// The analysis
// ---------------------------------------------------------------------

namespace
{
/// A location that a pointer is loaded from or stored to: a member
/// (`tag.member`), a global (`global:name`), a local (`local:id`), or the
/// object that a parameter or a fresh value points to (empty key), with
/// what it is reached from.
struct locationt
{
  std::string key;
  /// Reached from the object of this parameter.
  std::optional<std::size_t> root;
  /// Reached from a global.
  bool global = false;
  /// Reached from this fresh value of the function (an owner object).
  std::optional<std::size_t> owner;
  /// A local variable (or reached only from one).
  bool local = false;
  /// An element of an array.
  bool element = false;
  /// For a member of an object that a pointer loaded from a location
  /// points to: that location's key (`lru->next`: `global:lru`).
  std::string base;
  /// For a location in a container of a generic type that a function of
  /// the model fills through a pointer to it (`Curl_llist_append(
  /// &ci->cookielist[h], ...)`): the key of the member or global that holds
  /// the container (`CookieInfo.cookielist`); kept by the locations
  /// reached from it (the nodes walked from its head).
  std::string instance;

  bool operator<(const locationt &other) const
  {
    return std::tie(key, root, global, owner, local, element, base, instance) <
           std::tie(
             other.key,
             other.root,
             other.global,
             other.owner,
             other.local,
             other.element,
             other.base,
             other.instance);
  }
  /// \return the key of the container: the instance if there is one
  const std::string &container() const
  {
    return instance.empty() ? key : instance;
  }
  bool known() const
  {
    return global || root.has_value() || owner.has_value() || !key.empty();
  }
};

/// What a pointer-valued expression may be.
struct valuet
{
  enum class kindt
  {
    /// A fresh value of the function (an allocation or a call that returns
    /// a fresh object): index into local_factst::fresh.
    FRESH,
    /// The value of a parameter on entry.
    PARAMETER,
    /// The value loaded from a location.
    LOAD,
    /// The address of a location.
    ADDRESS
  };
  kindt kind = kindt::LOAD;
  std::size_t index = 0;
  locationt location;

  bool operator<(const valuet &other) const
  {
    return std::tie(kind, index, location) <
           std::tie(other.kind, other.index, other.location);
  }
};

/// A fresh value of a function: an allocation site, or the result of a call
/// of a function that returns a fresh object (directly or through an
/// out-parameter).
struct fresh_valuet
{
  targett at;
  /// For an allocation: the allocator; for a call: the callee.
  std::string callee;
  bool allocation = false;
  /// For a call: the out-parameter, if the object is returned through one.
  std::optional<std::size_t> out;
};

/// What happens to a fresh value or a parameter's object in a function.
struct fatet
{
  perf_memory_fatet::kindt kind = perf_memory_fatet::kindt::ESCAPE;
  locationt location;
  /// For ESCAPE: the callee.
  std::string callee;
  targett at;
  /// The callee through whose summary it is seen, and where the fate
  /// happens in the callees (the innermost function and line).
  std::string via;
  std::string origin;
  /// For INSERT: the style.
  std::string style;
};

/// An insertion into or removal from a container in a function.
struct container_eventt
{
  locationt location;
  std::string how;
  targett at;
  /// The callee through whose summary it is seen, and where it happens in
  /// the callees (the innermost function and line).
  std::string via;
  std::string origin;
  /// The node type of a list.
  std::optional<irep_idt> node;
  bool capped = false;
  bool evicts = false;
  std::string cap;
  /// Lifted from a callee with a body in the model (whose own events are
  /// recorded with it).
  bool from_model_callee = false;
  /// For removals: the strongest condition that can skip it (in the
  /// function, or in the callee for a removal through a callee).
  perf_removal_guardt guard = perf_removal_guardt::NONE;
  /// For insertions into keyed tables: the key, and whether it is constant.
  std::string key_text;
  bool constant_key = false;
  /// For insertions into a container of a generic list type: the member of
  /// the element that is linked (perf_container_effectt::element).
  std::string element;
};

/// The facts of one function's body.
struct local_factst
{
  std::vector<fresh_valuet> fresh;
  std::map<irep_idt, std::set<valuet>> sources;
  std::vector<std::vector<fatet>> fresh_fates;
  std::map<std::size_t, std::vector<fatet>> parameter_fates;
  std::vector<container_eventt> inserts;
  std::vector<container_eventt> removes;
  /// Lookups by key in containers (direct calls of the lookup table).
  std::vector<container_eventt> lookups;
  /// The insertions and removals lifted from callees' summaries (at most
  /// 64 each are kept, so that a function that calls many functions with
  /// effects keeps its own events, at most 256 in all).
  std::size_t lifted_inserts = 0;
  std::size_t lifted_removes = 0;
  /// Locals that hold the size of a container (the result of a size
  /// function).
  std::map<irep_idt, locationt> size_locals;
  /// The fresh values of each instruction (by location number).
  std::map<unsigned, std::vector<std::size_t>> fresh_at;
  /// The nodes linked to the old head of a list (`n->next = head`): the
  /// value of `n` and the head's location.
  std::set<std::pair<valuet, std::string>> linked;
};

/// How a function's address is used (as X1 records it).
struct address_uset
{
  std::set<std::string> members;
  std::set<std::string> table_members;
  std::set<irep_idt> registrars;
  bool thread_start = false;
  bool other = false;
};

/// A call site of a function.
struct call_sitet
{
  irep_idt caller;
  targett call;
  irep_idt callee;
  bool through_pointer = false;
};

/// An allocation wrapper found by the fixpoint.
struct wrappert
{
  std::vector<std::size_t> size_arguments;
  perf_allocatort family = perf_allocatort::GLIBC;
  bool pool = false;
};

/// A loop of a function: the instructions from the target of a backward
/// jump that can be taken to the jump (by location number), as for the
/// loops that C compilers' structured statements give.
struct range_loopt
{
  targett header;
  targett latch;
  unsigned first = 0;
  unsigned last = 0;
  /// It calls a function that waits for events.
  bool event = false;

  bool contains(targett t) const
  {
    return t->location_number >= first && t->location_number <= last;
  }
};

/// Instance evidence with the loop it was found at.
struct evidence_entryt
{
  perf_instance_evidencet evidence;
  std::optional<targett> header;
};
} // namespace

/// The memory analysis of one model.
class perf_memory_analysist
{
public:
  perf_memory_analysist(
    const goto_modelt &goto_model,
    const namespacet &ns,
    const perf_function_pointerst &function_pointers,
    const perf_summary_databaset &database,
    const std::optional<std::set<irep_idt>> &exported,
    const perf_memory_facts_optionst &options,
    messaget &log)
    : goto_model{goto_model},
      ns{ns},
      function_pointers{function_pointers},
      database{database},
      exported{exported},
      options{options},
      log{log}
  {
  }

  /// Compute the call graph, the wrappers and the summaries.
  void prepare();
  /// Compute everything (prepare first).
  void run();

  /// The summaries computed by prepare().
  std::map<irep_idt, perf_memory_summaryt> summaries;

  std::vector<perf_allocation_sitet> sites;
  std::map<irep_idt, perf_type_layoutt> layouts;
  std::map<std::string, perf_containert> containers;
  std::vector<perf_allocator_objectt> allocators;
  bool library = false;
  bool forks = false;
  bool long_running = false;
  void output(std::ostream &out) const;
  /// \return the location of the first instruction of \p function
  std::optional<source_locationt>
  function_location(const irep_idt &function) const
  {
    const goto_functiont *body = body_of(function);
    if(body == nullptr || body->body.instructions.empty())
      return {};
    return body->body.instructions.front().source_location();
  }

private:
  const goto_modelt &goto_model;
  const namespacet &ns;
  const perf_function_pointerst &function_pointers;
  const perf_summary_databaset &database;
  const std::optional<std::set<irep_idt>> &exported;
  const perf_memory_facts_optionst &options;
  messaget &log;

  std::map<irep_idt, irep_idt> typedefs;
  std::map<irep_idt, std::vector<call_sitet>> callers;
  std::map<irep_idt, std::vector<call_sitet>> call_sites;
  std::map<irep_idt, address_uset> address_uses;
  /// X1's init-only functions: set-up by name, registrar or table, or only
  /// called by such functions or by main outside its loops (they run once).
  std::set<irep_idt> init_only;
  /// The init-only functions without the main rule: set-up by name,
  /// registrar or table, or only called by such functions; their loops
  /// are bounded by the configuration or start-up work.
  std::set<irep_idt> configuration_only;
  std::set<irep_idt> reachable;
  std::set<irep_idt> thread_reachable;
  std::set<irep_idt> cleanup_functions;
  /// The calls that register each cleanup function.
  std::map<irep_idt, std::vector<call_sitet>> cleanup_registrations;
  std::map<std::string, wrappert> wrappers;
  std::map<irep_idt, local_factst> facts;
  std::map<std::string, std::set<std::string>> client_loops;
  std::map<irep_idt, std::vector<range_loopt>> loops_cache;
  std::map<irep_idt, std::vector<evidence_entryt>> evidence_cache;
  std::map<irep_idt, bool> one_off_cache;
  std::unique_ptr<perf_gatingt> gating;
  std::map<irep_idt, std::unique_ptr<function_contextt>> contexts;
  /// The natural loops of the functions in contexts.
  std::map<irep_idt, std::unique_ptr<natural_loopst>> natural_loops;
  /// The first loop evidence of the sites whose trip count was not
  /// computed (perf_memory_factst::compute_trip_count).
  std::map<std::size_t, evidence_entryt> site_loops;
  /// The time spent on trip counts, and their number.
  double trip_seconds = 0;
  std::size_t trip_counts = 0;
  summariest no_summaries;
  perf_type_factst no_type_facts;
  std::map<
    std::pair<irep_idt, unsigned>,
    std::pair<perf_size_categoryt, std::string>>
    trip_cache;
  /// Assignments to each global and member (`global:name`, `tag.member`),
  /// for the P-max provenance.
  std::map<std::string, std::vector<std::pair<irep_idt, exprt>>> assignments;
  std::set<irep_idt> address_in_initializers;
  /// How each global and member (`global:name`, `tag.member`) is set
  /// apart from its default (perf_pmaxt::set_by): `table` or `option`, for
  /// the P-max provenance.
  std::map<std::string, std::string> set_by_keys;
  /// The globals and members whose address is passed to a function that
  /// pulls, reads, receives or decodes a message into it: values of the
  /// input, not maxima (for the P-max provenance).
  std::set<std::string> input_keys;
  std::map<std::string, std::vector<perf_pmaxt>> pmax_cache;
  std::set<std::string> pmax_in_progress;
  /// The instructions that define each local (assignments and call
  /// results), per function, for the P-max provenance.
  std::map<irep_idt, std::map<irep_idt, std::vector<targett>>> definitions;
  const std::vector<targett> &
  definitions_of(const irep_idt &function, const irep_idt &local);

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
    return goto_model.symbol_table.lookup(id);
  }

  bool is_public(const irep_idt &function) const
  {
    const symbolt *symbol = lookup(function);
    return symbol != nullptr && !symbol->is_file_local;
  }

  bool is_exported(const irep_idt &function) const
  {
    return library && (exported.has_value() ? exported->count(function) != 0
                                            : is_public(function));
  }

  std::string tag_name(const irep_idt &tag) const
  {
    return tag_display_name(tag, typedefs);
  }

  std::string where(const irep_idt &function, targett at) const
  {
    return perf_aspace_display_name(function) + " " +
           perf_aspace_location_text(at->source_location());
  }

  std::string text(const irep_idt &function, const exprt &expr) const
  {
    std::string t = from_expr(ns, function, expr);
    if(t.size() > 120)
      t = t.substr(0, 117) + "...";
    return t;
  }

  void collect();
  void note_addresses(
    const exprt &expr,
    const std::optional<std::string> &member,
    const std::optional<irep_idt> &registrar,
    bool in_array = false);
  bool only_in_tables(const irep_idt &function) const;
  void compute_init_only();
  void compute_wrappers();
  void read_client_loops();
  /// \return the allocator \p name, for a call with \p arguments if given:
  ///   palloc with a pool pointer and a size is an Apache 1.3-style pool
  ///   (ProFTPD), not PostgreSQL's palloc(Size); MemoryContextAlloc in a
  ///   context that a Generation, Slab or Bump context creation stores
  ///   (generation_contexts) is not an AllocSet
  std::optional<allocatort> allocator_of(
    const std::string &name,
    const exprt::operandst *arguments = nullptr) const;
  /// The members (`tag.member`) and globals (`global:name`) that a
  /// Generation, Slab or Bump context creation is stored into, directly or
  /// through locals of the same function: the creating function.
  std::map<std::string, std::string> generation_contexts;
  void compute_generation_contexts();

  /// The summary of \p callee: computed for the model, or from the
  /// database for functions without a body.
  const perf_memory_summaryt *summary_of(const irep_idt &callee) const;

  /// \return true if \p e is a local variable (not a global or function)
  bool is_local_symbol(const exprt &e) const
  {
    if(e.id() != ID_symbol)
      return false;
    const symbolt *s = lookup(to_symbol_expr(e).get_identifier());
    return s != nullptr && !s->is_static_lifetime && s->type.id() != ID_code;
  }

  // the local analysis
  /// \return the facts of \p function's body with the current summaries
  local_factst analyse(const irep_idt &function);
  /// Record the fates and container events of the assignment \p t.
  void analyse_assignment(const irep_idt &function, local_factst &l, targett t)
    const;
  /// Record the fates and container events of the call \p t.
  void analyse_call(const irep_idt &function, local_factst &l, targett t) const;
  /// Record a pop of a list's head through the result of the call \p t
  /// (`head = f(head)`, where f's summary frees its argument and returns
  /// the node's own next link, xmotd's freeMessage) in \p l.
  void pop_through_result(const irep_idt &function, local_factst &l, targett t)
    const;
  std::set<valuet> eval(
    const irep_idt &function,
    const local_factst &l,
    const exprt &expr,
    std::size_t depth = 0) const;
  locationt location_of(
    const irep_idt &function,
    const local_factst &l,
    const exprt &lvalue,
    std::size_t depth = 0) const;
  locationt object_roots(
    const irep_idt &function,
    const local_factst &l,
    const exprt &object,
    std::size_t depth) const;
  locationt
  deref_location(const std::set<valuet> &values, const std::string &key) const;
  std::optional<std::size_t>
  parameter_index(const irep_idt &function, const irep_idt &id) const;
  void add_fate(local_factst &l, const valuet &v, fatet fate) const;
  void lift_call(
    const irep_idt &function,
    local_factst &l,
    targett t,
    const irep_idt &callee,
    const perf_memory_summaryt &summary) const;
  void find_caps(const irep_idt &function, local_factst &l) const;
  /// Remove from \p l, the facts of \p function, the writes of the own
  /// links of a parameter's node that the function links into a container
  /// (`lh->next = head->next` in a function that inserts `lh`): they are
  /// part of the insertion, not an unlinking of the node.
  void drop_own_links(const irep_idt &function, local_factst &l) const;
  perf_memory_summaryt
  summarise(const irep_idt &function, const local_factst &l) const;
  void compute_summaries();

  // frequency
  /// \return the loops of \p function (cached), smallest first
  const std::vector<range_loopt> &loops(const irep_idt &function);
  /// \return the loop of \p function with header \p header
  const range_loopt *loop_at(const irep_idt &function, targett header);
  std::vector<targett> loops_of(const irep_idt &function, targett t);
  bool event_loop(const irep_idt &function, targett header);
  /// \return the instance evidence of a site at \p site in \p function,
  ///   strongest first, and in \p one_off whether only set-up paths reach
  ///   it
  std::vector<evidence_entryt>
  evidence_of(const irep_idt &function, targett site, bool &one_off);
  /// \return the evidence of \p function's entry (callers' loops,
  ///   callbacks, request roots, exported functions), cached
  const std::vector<evidence_entryt> &
  function_evidence(const irep_idt &function, bool &one_off);
  void trip_count(const irep_idt &function, evidence_entryt &e);

public:
  /// Compute the trip count of the first evidence of site \p id, if it is
  /// a loop and was not computed.
  void compute_trip_count(std::size_t id)
  {
    const auto entry = site_loops.find(id);
    if(entry == site_loops.end() || id >= sites.size())
      return;
    evidence_entryt e = entry->second;
    site_loops.erase(entry);
    trip_count(e.evidence.function, e);
    if(!sites[id].evidence.empty())
    {
      sites[id].evidence.front().trip = e.evidence.trip;
      sites[id].evidence.front().trip_text = e.evidence.trip_text;
    }
  }

private:
  // sites
  void make_sites();
  void retention(
    perf_allocation_sitet &site,
    const fresh_valuet &value,
    std::size_t index);
  void collect_fates(
    const irep_idt &function,
    const std::vector<fatet> &fates,
    std::size_t depth,
    const std::string &via,
    std::set<std::pair<irep_idt, std::size_t>> &seen,
    perf_allocation_sitet &site);
  std::string root_text(
    const irep_idt &function,
    const locationt &location,
    std::size_t depth,
    bool &global,
    bool &long_lived) const;
  bool is_request_root(const irep_idt &function) const;
  /// \return true if passing \p function to \p registrar makes it a
  ///   per-request root: an event registrar, and for httpd's hooks one of
  ///   the request or connection hooks, or another hook whose function
  ///   gets a request_rec or a conn_rec
  bool request_registrar(const irep_idt &function, const std::string &registrar)
    const;
  /// \return true if \p registrar is an httpd hook outside the request and
  ///   connection hooks whose function \p function gets a server_rec but
  ///   no request_rec or conn_rec (mod_ssl's ssl_ocsp_prime_hook, which
  ///   runs while a server is configured): a set-up hook
  bool setup_hook(const irep_idt &function, const std::string &registrar) const;
  /// \return true if \p function is only stored in members named for
  ///   preparing, compiling, initialising or setting up (syslog-ng's
  ///   template functions' `prepare`): a set-up callback
  bool setup_member_callback(const irep_idt &function) const;
  void compute_pmax(
    perf_allocation_sitet &site,
    const exprt &size,
    const std::optional<exprt> &count,
    const std::vector<evidence_entryt> &entries);
  std::vector<perf_pmaxt>
  provenance(const irep_idt &function, const exprt &expr, std::size_t depth);
  /// \return the maxima whose value the global or member \p key (named \p
  ///   name, of type \p type) holds: those of the values assigned to it,
  ///   else the variable itself if its name or its structure says it is
  ///   configured; none for pointers, retry counts, byte limits, numbers
  ///   of processors, values read from a message and capacities that grow
  std::vector<perf_pmaxt> variable_pmax(
    const std::string &key,
    const std::string &name,
    const typet &type,
    std::size_t depth);
  /// \return the P-max key of \p expr: `global:name` for a variable of
  ///   static lifetime, `tag.member` for a member; empty otherwise
  std::string variable_key(const exprt &expr) const;
  /// Record that the variable whose address \p expr is (an integer global
  /// or member) is set by an option or configuration table
  /// (perf_pmaxt::set_by).
  /// \param expr: an address, `&x` or `&s.m`
  /// \param how: `table` or `option`
  void note_set_by(const exprt &expr, const std::string &how);
  /// \return true if \p expr, in \p function, reads `optarg` or `argv`, or
  ///   a local defined from them or from `getenv` (up to three definitions
  ///   deep, counting from \p depth)
  bool
  reads_options(const irep_idt &function, const exprt &expr, std::size_t depth);
  /// \return true if the variable \p key is assigned a multiple of itself
  ///   (`n *= 2`, `n = n * 1.6`) in a function that reallocates: a
  ///   capacity that grows, not a maximum
  bool grows_capacity(const std::string &key) const;
  /// \return true if \p function assigns \p rhs to the variable \p key
  ///   (as variable_key gives it, or `local:<id>` for a local) only where
  ///   the variable is greater: a clamp (`if(n > max) n = max;`) bounds the
  ///   variable but does not set it (unlike `if(v > n) n = v;`)
  bool
  is_clamp(const irep_idt &function, const std::string &key, const exprt &rhs);
  /// \return true if \p expr, in \p function, is or reads a number of
  ///   processors: `sysconf(_SC_NPROCESSORS_CONF)` or `_ONLN`,
  ///   `get_nprocs()`, or a variable named for CPUs (also through local
  ///   definitions)
  bool reads_cpu_count(
    const irep_idt &function,
    const exprt &expr,
    std::size_t depth);
  /// \return the thread, process or file start (pthread_create, fork,
  ///   open, ...) that a call of \p function makes, directly or through
  ///   its callees up to \p depth calls down; empty if none
  std::string starts(const irep_idt &function, std::size_t depth);
  /// \return the start that a loop of \p function bounded by a variable
  ///   of \p expr makes per iteration (directly or in a function that it
  ///   calls): every slot of such a count is used by a thread, process or
  ///   descriptor; empty if none
  std::string per_slot_start(const irep_idt &function, const exprt &expr);
  /// \return the start that the body of \p loop of \p function makes
  ///   (directly or in a function that it calls); empty if none
  std::string loop_start(const irep_idt &function, const range_loopt &loop);
  /// \return why \p site allocates when slots are full rather than for a
  ///   maximum, or empty: its capacity is grown from itself before it in
  ///   the function (`n *= 2`, `n += 20`; anywhere in the function for a
  ///   realloc); it runs under a condition whose
  ///   compared variable the guarded block assigns (`if(used == CELLS) {
  ///   ...; used = 0; }`, a new chunk when the current one is full); or it
  ///   is the first block of a pool that a caller extends with a size taken
  ///   from the pool's own struct (sprai's `init_ElPool(pool->ext,
  ///   pool->size * 1.4)` in getEl)
  std::string pmax_growth(const perf_allocation_sitet &site);
  /// \return the static flag under which \p site allocates at most once
  ///   per process (OpenBLAS's `if(memory_overflowed) goto terminate; ...
  ///   memory_overflowed = 1; ... malloc(...)`), or empty: a static integer
  ///   that a condition before the site tests, jumping past the site, and
  ///   that the function sets to a non-zero constant between that condition
  ///   and the site
  std::string once_flag(const perf_allocation_sitet &site);
  /// \return the value of \p expr in \p function if it is a constant, also
  ///   through locals with a single constant definition and sums,
  ///   differences and products of such (up to three definitions deep from
  ///   \p depth)
  std::optional<mp_integer>
  pmax_constant(const irep_idt &function, const exprt &expr, std::size_t depth);
  /// \return the constant factor of the product \p expr in \p function
  ///   with exactly one operand that is not constant (pmax_constant), or 1
  mp_integer constant_factor(const irep_idt &function, const exprt &expr);
  /// The starts (perf_memory_analysist::starts) that each function makes
  /// itself.
  std::map<irep_idt, std::string> direct_starts;
  /// The clamps (perf_memory_analysist::is_clamp) of each function: the
  /// variable's key and the value, without casts.
  std::map<irep_idt, std::vector<std::pair<std::string, exprt>>> clamps;
  /// The locals (by function) defined from a number of processors, and from
  /// options or the environment (memoised reads_cpu_count, reads_options).
  std::map<std::pair<irep_idt, irep_idt>, bool> cpu_locals;
  std::map<std::pair<irep_idt, irep_idt>, bool> option_locals;
  /// \return true if a definition of \p local in \p function reads a
  ///   number of processors (reads_cpu_count, at \p depth)
  bool defined_from_cpu_count(
    const irep_idt &function,
    const irep_idt &local,
    std::size_t depth);
  void make_containers();
  /// \return the members of a struct type that hold the two ends of one
  ///   list (`h->head = h->tail = n`: two members of the same object that
  ///   point to the same node type, other than the node type's own links,
  ///   assigned the same local in nearby assignments), each mapped to one
  ///   key for both (`queue_handle_.{head,tail}`)
  std::map<std::string, std::string> list_ends() const;
  /// Set the frees of the talloc allocation \p site (fresh value \p index
  /// of the facts \p l of its function): perf_allocation_sitet::own_free,
  /// own_free_every_path and type_free.
  void individual_frees(
    perf_allocation_sitet &site,
    const local_factst &l,
    std::size_t index);
  /// The functions that free a parameter that points to a struct, by the
  /// struct's tag, with their frequency (computed on first use).
  std::map<irep_idt, std::string> type_frees;
  bool type_frees_done = false;
  void make_layouts();
  void compute_forks();
  void make_allocators();
  void compute_long_running();
  /// \return the strongest condition that can skip the instruction \p at
  ///   of \p function (a jump before it that can jump past it)
  perf_removal_guardt
  guard_of(const irep_idt &function, const local_factst &l, targett at) const;
  /// \return the lifetime class of the pool \p expr in \p function, with
  ///   its text in \p text
  perf_pool_classt pool_class(
    const irep_idt &function,
    const exprt &expr,
    std::size_t depth,
    std::string &text);
  /// \return true if \p function saves the member \p key (`tag.member`) in
  ///   a local and assigns that local back to it (NDR's
  ///   `_mem_save = ndr->current_mem_ctx; ...; ndr->current_mem_ctx =
  ///   _mem_save`): the member's value in between is set for one call
  bool saves_and_restores(const irep_idt &function, const std::string &key);
  std::map<std::pair<irep_idt, std::string>, bool> save_restore_cache;
  /// \return true if a jump before \p at in \p function tests a member or
  ///   global with key \p key (location_of) for null, directly or through
  ///   a local that holds it (its definitions are loads of the member or
  ///   fresh values); for a store \p store into an array element
  ///   (`o->m[i]`), a test of the same element or of the element with the
  ///   same index of a sibling array of the same object (`o->n[i]`)
  bool null_tested(
    const irep_idt &function,
    const local_factst &l,
    targett at,
    const std::string &key,
    const exprt *store = nullptr);
  /// \return true if \p expr in \p function is a constant, a string
  ///   literal, or a local that only gets such values
  bool constant_value(
    const irep_idt &function,
    const exprt &expr,
    std::size_t depth);
  /// \return how often \p function runs to remove from a container that it
  ///   reaches from its parameter \p root: the strongest evidence of its
  ///   callers' calls, without the calls of callers that free the object
  ///   they pass (the end of the container's owner) unless that object is
  ///   a node of the container (\p node, the node type's display name: its
  ///   free ends the element, not the owner); ONE_OFF if every caller frees
  ///   the owner; the evidence's text in \p text
  perf_instance_kindt removal_entry(
    const irep_idt &function,
    std::size_t root,
    std::string &text,
    const std::string &node = {});
  /// \return the frequency of the registrations of the cleanup function
  ///   \p function, with their text in \p text
  perf_instance_kindt
  registration_frequency(const irep_idt &function, std::string &text);
};

// The call graph and address uses, as X1 (perf_library_ops.cpp)

void perf_memory_analysist::note_addresses(
  const exprt &expr,
  const std::optional<std::string> &member,
  const std::optional<irep_idt> &registrar,
  bool in_array)
{
  const exprt &e = skip_typecast(expr);
  const exprt *f = &e;
  if(f->id() == ID_address_of)
    f = &skip_typecast(to_address_of_expr(*f).object());
  if(f->id() == ID_symbol && f->type().id() == ID_code)
  {
    address_uset &use = address_uses[to_symbol_expr(*f).get_identifier()];
    if(member.has_value())
      use.members.insert(*member);
    else if(registrar.has_value())
      use.registrars.insert(*registrar);
    else
      use.other = true;
    return;
  }
  if(e.id() == ID_struct && e.type().id() == ID_struct_tag)
  {
    const struct_typet &type = ns.follow_tag(to_struct_tag_type(e.type()));
    const auto &components = type.components();
    const std::string prefix =
      (member.has_value()
         ? *member
         : tag_name(to_struct_tag_type(e.type()).get_identifier())) +
      ".";
    bool named = false;
    if(in_array)
    {
      for(const auto &op : e.operands())
      {
        named |= perf_string_literal(op).has_value() ||
                 skip_typecast(op).id() == ID_string_constant;
      }
    }
    for(std::size_t i = 0; i < components.size() && i < e.operands().size();
        ++i)
    {
      const std::string name = prefix + id2string(components[i].get_name());
      if(named)
      {
        const exprt *g = &skip_typecast(e.operands()[i]);
        if(g->id() == ID_address_of)
          g = &skip_typecast(to_address_of_expr(*g).object());
        if(g->id() == ID_symbol && g->type().id() == ID_code)
        {
          address_uses[to_symbol_expr(*g).get_identifier()]
            .table_members.insert(name);
        }
      }
      note_addresses(e.operands()[i], name, {});
    }
    return;
  }
  if(e.id() == ID_array)
  {
    for(const auto &op : e.operands())
    {
      if(member.has_value())
        note_addresses(op, *member + "[]", {}, true);
      else
        note_addresses(op, {}, registrar, true);
    }
    return;
  }
  if(e.id() == ID_union && e.operands().size() == 1)
  {
    note_addresses(
      e.operands().front(),
      id2string(to_union_expr(e).get_component_name()),
      {});
    return;
  }
  for(const auto &op : e.operands())
    note_addresses(op, {}, registrar);
}

bool perf_memory_analysist::only_in_tables(const irep_idt &function) const
{
  const auto use = address_uses.find(function);
  if(use == address_uses.end() || use->second.table_members.empty())
    return false;
  const address_uset &u = use->second;
  if(!u.registrars.empty() || u.other || u.thread_start)
    return false;
  return std::includes(
    u.table_members.begin(),
    u.table_members.end(),
    u.members.begin(),
    u.members.end());
}

void perf_memory_analysist::collect()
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
        irep_idt callee;
        if(function.id() == ID_symbol)
        {
          callee = to_symbol_expr(function).get_identifier();
          call_sites[f.first].push_back({f.first, t, callee, false});
          callers[callee].push_back({f.first, t, callee, false});
        }
        else if(
          const auto targets = function_pointers.candidates(function, ns, 32))
        {
          for(const auto &target : *targets)
          {
            call_sites[f.first].push_back({f.first, t, target, true});
            callers[target].push_back({f.first, t, target, true});
          }
        }
        const auto start = callee.empty()
                             ? std::nullopt
                             : perf_aspace_thread_start_argument(callee);
        const auto &arguments = t->call_arguments();
        const std::string name = perf_aspace_display_name(callee);
        for(std::size_t i = 0; i < arguments.size(); ++i)
        {
          const exprt *a = &skip_typecast(arguments[i]);
          if(a->id() == ID_address_of)
            a = &skip_typecast(to_address_of_expr(*a).object());
          const bool code = a->id() == ID_symbol && a->type().id() == ID_code;
          if(start.has_value() && i == *start)
          {
            if(code)
              address_uses[to_symbol_expr(*a).get_identifier()].thread_start =
                true;
            continue;
          }
          if(code && !name.empty() && is_cleanup_registrar(name))
          {
            cleanup_functions.insert(to_symbol_expr(*a).get_identifier());
            cleanup_registrations[to_symbol_expr(*a).get_identifier()]
              .push_back({f.first, t, callee, false});
          }
          note_addresses(
            arguments[i],
            {},
            callee.empty() ? std::optional<irep_idt>{}
                           : std::optional<irep_idt>{callee});
          // a variable whose address an option or configuration function
          // takes is set by it (`opt_add(..., &config->max_qps)`)
          if(!callee.empty() && is_config_name(callee))
            note_set_by(arguments[i], "option");
          else if(!callee.empty() && is_input_name(name))
          {
            // `ndr_pull_uint32(ndr, NDR_SCALARS, &r->maxret)`: the value is
            // read from the message
            const exprt &arg = skip_typecast(arguments[i]);
            if(arg.id() == ID_address_of)
            {
              const std::string k =
                variable_key(to_address_of_expr(arg).object());
              if(!k.empty())
                input_keys.insert(k);
            }
          }
        }
      }
      else if(t->is_assign())
      {
        std::optional<std::string> member;
        const exprt &lhs = t->assign_lhs();
        if(lhs.id() == ID_member)
        {
          const exprt &compound = to_member_expr(lhs).compound();
          std::string type = compound.type().id_string();
          if(compound.type().id() == ID_struct_tag)
            type =
              tag_name(to_struct_tag_type(compound.type()).get_identifier());
          member =
            type + "." + id2string(to_member_expr(lhs).get_component_name());
        }
        note_addresses(t->assign_rhs(), member, {});
      }
    }
  }
  for(const auto &entry : goto_model.symbol_table.symbols)
  {
    const symbolt &symbol = entry.second;
    if(
      symbol.is_static_lifetime && !symbol.is_type &&
      symbol.type.id() != ID_code && symbol.value.is_not_nil())
    {
      note_addresses(
        symbol.value, perf_aspace_display_name(symbol.base_name), {});
      // the addresses of variables in initialisers (option and GUC tables)
      std::vector<const exprt *> work{&symbol.value};
      while(!work.empty())
      {
        const exprt *e = work.back();
        work.pop_back();
        if(e->id() == ID_address_of)
        {
          const exprt &o = perf_lhs_root(to_address_of_expr(*e).object());
          if(o.id() == ID_symbol && o.type().id() != ID_code)
            address_in_initializers.insert(to_symbol_expr(o).get_identifier());
          note_set_by(*e, "table");
        }
        for(const auto &op : e->operands())
          work.push_back(&op);
      }
    }
  }
  compute_init_only();
  if(!library)
  {
    std::vector<irep_idt> work{"main", INITIALIZE_FUNCTION};
    for(const auto &use : address_uses)
      work.push_back(use.first);
    while(!work.empty())
    {
      const irep_idt f = work.back();
      work.pop_back();
      if(!reachable.insert(f).second)
        continue;
      const auto s = call_sites.find(f);
      if(s == call_sites.end())
        continue;
      for(const auto &site : s->second)
        work.push_back(site.callee);
    }
  }
  // the functions that thread start routines reach
  {
    std::vector<irep_idt> work;
    for(const auto &use : address_uses)
    {
      if(use.second.thread_start)
        work.push_back(use.first);
    }
    while(!work.empty())
    {
      const irep_idt f = work.back();
      work.pop_back();
      if(!thread_reachable.insert(f).second)
        continue;
      const auto s = call_sites.find(f);
      if(s == call_sites.end())
        continue;
      for(const auto &site : s->second)
        work.push_back(site.callee);
    }
  }
  // assignments to globals and members, for the P-max provenance
  for(const auto &f : functions)
  {
    if(!f.second.body_available())
      continue;
    const bool setup =
      init_only.count(f.first) != 0 || configuration_only.count(f.first) != 0;
    for(const auto &t : f.second.body.instructions)
    {
      if(!t.is_assign())
        continue;
      // the addresses of variables stored in set-up code: option and
      // configuration tables built at run time
      if(setup)
      {
        t.assign_rhs().visit_pre(
          [this](const exprt &e)
          {
            if(e.id() == ID_address_of)
              note_set_by(e, "table");
          });
      }
      const exprt &lhs = skip_typecast(t.assign_lhs());
      // the assigned variables, with the value as read through each
      std::vector<std::pair<std::string, exprt>> keys;
      if(lhs.id() == ID_dereference)
      {
        // `*p = ...` with `p = &x` in the function: an assignment to x
        // (libcgroup's `*max *= 2` with `max = &MAX_CGROUPS`)
        const exprt &p = skip_typecast(to_dereference_expr(lhs).pointer());
        if(p.id() == ID_symbol && is_local_symbol(p))
        {
          for(const auto &d :
              definitions_of(f.first, to_symbol_expr(p).get_identifier()))
          {
            if(!d->is_assign())
              continue;
            // `p = &x`, or `p = c ? &x : &y`
            std::vector<const exprt *> work{&d->assign_rhs()};
            std::vector<const exprt *> objects;
            while(!work.empty())
            {
              const exprt &a = skip_typecast(*work.back());
              work.pop_back();
              if(a.id() == ID_address_of)
                objects.push_back(&to_address_of_expr(a).object());
              else if(a.id() == ID_if)
              {
                work.push_back(&to_if_expr(a).true_case());
                work.push_back(&to_if_expr(a).false_case());
              }
            }
            for(const exprt *object : objects)
            {
              const std::string k = variable_key(*object);
              if(k.empty() || object->type() != lhs.type())
                continue;
              exprt value = t.assign_rhs();
              replace_expr(lhs, *object, value);
              keys.emplace_back(k, std::move(value));
            }
          }
        }
      }
      else
      {
        const std::string k = variable_key(lhs);
        if(!k.empty())
          keys.emplace_back(k, t.assign_rhs());
      }
      for(auto &key : keys)
      {
        auto &list = assignments[key.first];
        if(list.size() < 16)
          list.emplace_back(f.first, std::move(key.second));
      }
      // a struct assigned a struct expression (`struct args a = {x, y}`):
      // its components are assigned the operands
      const exprt &rhs = skip_typecast(t.assign_rhs());
      if(
        rhs.id() == ID_struct && lhs.type().id() == ID_struct_tag &&
        (lhs.id() == ID_symbol || lhs.id() == ID_member))
      {
        const irep_idt &id = to_struct_tag_type(lhs.type()).get_identifier();
        const struct_typet &st = ns.follow_tag(to_struct_tag_type(lhs.type()));
        const auto &components = st.components();
        for(std::size_t i = 0;
            i < components.size() && i < rhs.operands().size();
            ++i)
        {
          if(components[i].get_is_padding())
            continue;
          auto &list = assignments
            [tag_name(id) + "." + id2string(components[i].get_name())];
          if(list.size() < 16)
            list.emplace_back(f.first, rhs.operands()[i]);
        }
      }
    }
  }
}

std::string perf_memory_analysist::variable_key(const exprt &expr) const
{
  const exprt &e = skip_typecast(expr);
  if(e.id() == ID_symbol)
  {
    const symbolt *s = lookup(to_symbol_expr(e).get_identifier());
    if(s != nullptr && s->is_static_lifetime && s->type.id() != ID_code)
      return "global:" + perf_aspace_display_name(s->name);
  }
  else if(
    e.id() == ID_member &&
    to_member_expr(e).compound().type().id() == ID_struct_tag)
  {
    return tag_name(to_struct_tag_type(to_member_expr(e).compound().type())
                      .get_identifier()) +
           "." + id2string(to_member_expr(e).get_component_name());
  }
  return {};
}

void perf_memory_analysist::note_set_by(
  const exprt &expr,
  const std::string &how)
{
  const exprt &e = skip_typecast(expr);
  if(e.id() != ID_address_of)
    return;
  const exprt &object = to_address_of_expr(e).object();
  // integers only: the addresses of buffers and structs are not settings
  if(
    object.type().id() != ID_signedbv && object.type().id() != ID_unsignedbv &&
    object.type().id() != ID_c_enum_tag && object.type().id() != ID_c_bool)
  {
    return;
  }
  const std::string key = variable_key(object);
  if(!key.empty())
    set_by_keys.emplace(key, how);
}

void perf_memory_analysist::compute_init_only()
{
  const auto &functions = goto_model.goto_functions.function_map;
  std::vector<irep_idt> candidates;
  for(const auto &f : functions)
  {
    if(!f.second.body_available())
      continue;
    if(
      f.first == INITIALIZE_FUNCTION || perf_aspace_is_init_name(f.first) ||
      is_config_name(f.first))
    {
      init_only.insert(f.first);
    }
    else if(library && is_exported(f.first))
    {
      // an entry point of the library
    }
    else if(f.first != "main")
    {
      const auto use = address_uses.find(f.first);
      if(use != address_uses.end())
      {
        // a callback only registered for start-up or to run once, or only
        // stored in command or directive tables, runs at set-up
        const bool init_callback =
          !use->second.registrars.empty() && use->second.members.empty() &&
          !use->second.other && !use->second.thread_start &&
          std::all_of(
            use->second.registrars.begin(),
            use->second.registrars.end(),
            [this, &f](const irep_idt &r)
            {
              const std::string n = perf_aspace_display_name(r);
              return perf_aspace_is_init_registrar(r) || is_once_call(r) ||
                     is_config_registrar(n) || is_startup_hook(n) ||
                     setup_hook(f.first, n);
            });
        if(
          init_callback || only_in_tables(f.first) ||
          setup_member_callback(f.first))
        {
          init_only.insert(f.first);
        }
        continue;
      }
      if(callers.count(f.first) != 0)
        candidates.push_back(f.first);
    }
  }
  configuration_only = init_only;
  // a call counts as set-up if its caller is a configuration function
  // (also in its loops, which walk the configuration), or if the caller
  // runs once by the main rule (main outside its loops, or a function
  // that only such calls reach) and the call is not in one of the
  // caller's loops: a main loop's callees run per iteration
  const auto fixpoint = [&](std::set<irep_idt> &set, bool main_rule)
  {
    for(bool changed = true; changed;)
    {
      changed = false;
      for(const auto &f : candidates)
      {
        if(set.count(f) != 0)
          continue;
        bool all = true;
        for(const auto &site : callers.at(f))
        {
          if(configuration_only.count(site.caller) != 0)
            continue;
          if(
            main_rule &&
            (site.caller == "main" || set.count(site.caller) != 0) &&
            loops_of(site.caller, site.call).empty())
          {
            continue;
          }
          all = false;
          break;
        }
        if(all)
        {
          set.insert(f);
          changed = true;
        }
      }
    }
  };
  fixpoint(configuration_only, false);
  init_only.insert(configuration_only.begin(), configuration_only.end());
  fixpoint(init_only, true);
}

/// \return the key of the memory context or pool \p expr: `tag.member`
///   for a member of a struct, `global:name` for a global, or nothing
static std::optional<std::string>
context_key(const exprt &expr, const namespacet &ns)
{
  const exprt &e = skip_typecast(expr);
  if(
    e.id() == ID_member &&
    to_member_expr(e).compound().type().id() == ID_struct_tag)
  {
    return id2string(to_struct_tag_type(to_member_expr(e).compound().type())
                       .get_identifier()) +
           "." + id2string(to_member_expr(e).get_component_name());
  }
  if(e.id() == ID_symbol)
  {
    const symbolt *s = nullptr;
    if(
      !ns.lookup(to_symbol_expr(e).get_identifier(), s) &&
      s->is_static_lifetime)
    {
      return "global:" + id2string(s->name);
    }
  }
  return {};
}

std::optional<allocatort> perf_memory_analysist::allocator_of(
  const std::string &name,
  const exprt::operandst *arguments) const
{
  const auto &base = base_allocators();
  const auto entry = base.find(name);
  if(entry != base.end())
  {
    allocatort a = entry->second;
    if(a.family != perf_allocatort::PALLOC || arguments == nullptr)
      return a;
    // palloc(pool *, size_t): Apache 1.3-style pools (ProFTPD's
    // src/pool.c), not PostgreSQL's palloc(Size)
    if(
      (name == "palloc" || name == "palloc0") && arguments->size() == 2 &&
      (*arguments)[0].type().id() == ID_pointer)
    {
      a.family = perf_allocatort::POOL;
      a.size_arguments = {1};
      return a;
    }
    // MemoryContextAlloc(context, size) in a Generation, Slab or Bump
    // context
    if(name.rfind("MemoryContextAlloc", 0) == 0 && !arguments->empty())
    {
      const auto key = context_key((*arguments)[0], ns);
      if(key.has_value() && generation_contexts.count(*key) != 0)
        a.family = perf_allocatort::PALLOC_GENERATION;
    }
    return a;
  }
  // the program's own string duplications (zstrdup, Curl_cstrdup)
  const auto ends_with = [&name](const char *suffix)
  {
    const std::size_t n = std::strlen(suffix);
    return name.size() > n && name.compare(name.size() - n, n, suffix) == 0;
  };
  if(ends_with("strdup") || ends_with("strndup") || ends_with("memdup"))
  {
    allocatort a;
    a.copied = 0;
    // memdup(source, size) (curlx_memdup, xmemdup)
    if(ends_with("memdup"))
      a.size_arguments = {1};
    return a;
  }
  const auto wrapper = wrappers.find(name);
  if(wrapper != wrappers.end())
  {
    allocatort a;
    a.size_arguments = wrapper->second.size_arguments;
    a.family = wrapper->second.family;
    a.pool = wrapper->second.pool;
    return a;
  }
  return {};
}

void perf_memory_analysist::compute_generation_contexts()
{
  static const std::set<std::string> creators{
    "GenerationContextCreate", "SlabContextCreate", "BumpContextCreate"};
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!f.second.body_available())
      continue;
    // locals that get a new context, then the members and globals that
    // get them
    std::set<irep_idt> locals;
    for(const auto &i : f.second.body.instructions)
    {
      if(i.is_function_call())
      {
        const std::string callee =
          perf_aspace_display_name(perf_callee_name(i.call_function()));
        if(creators.count(callee) == 0 || i.call_lhs().is_nil())
          continue;
        if(const auto key = context_key(i.call_lhs(), ns))
          generation_contexts.emplace(*key, id2string(f.first));
        else if(skip_typecast(i.call_lhs()).id() == ID_symbol)
        {
          locals.insert(
            to_symbol_expr(skip_typecast(i.call_lhs())).get_identifier());
        }
      }
      else if(i.is_assign() && !locals.empty())
      {
        const exprt &rhs = skip_typecast(i.assign_rhs());
        if(
          rhs.id() == ID_symbol &&
          locals.count(to_symbol_expr(rhs).get_identifier()) != 0)
        {
          if(const auto key = context_key(i.assign_lhs(), ns))
            generation_contexts.emplace(*key, id2string(f.first));
          else if(skip_typecast(i.assign_lhs()).id() == ID_symbol)
          {
            locals.insert(
              to_symbol_expr(skip_typecast(i.assign_lhs())).get_identifier());
          }
        }
      }
    }
  }
}

void perf_memory_analysist::compute_wrappers()
{
  // as the probe: a function returning a pointer that passes one of its
  // parameters as the size to an allocator (3 rounds)
  const auto &functions = goto_model.goto_functions.function_map;
  for(int round = 0; round < 3; ++round)
  {
    bool changed = false;
    for(const auto &f : functions)
    {
      if(!f.second.body_available())
        continue;
      const std::string name = perf_aspace_display_name(f.first);
      if(
        name.rfind("__CPROVER", 0) == 0 || wrappers.count(name) != 0 ||
        base_allocators().count(name) != 0)
      {
        continue;
      }
      const symbolt *symbol = lookup(f.first);
      if(
        symbol == nullptr || symbol->type.id() != ID_code ||
        to_code_type(symbol->type).return_type().id() != ID_pointer)
      {
        continue;
      }
      const auto &parameters = f.second.parameter_identifiers;
      for(const auto &i : f.second.body.instructions)
      {
        if(!i.is_function_call())
          continue;
        const auto a = allocator_of(
          perf_aspace_display_name(perf_callee_name(i.call_function())),
          &i.call_arguments());
        if(
          !a.has_value() || a->size_arguments.empty() || a->resized ||
          a->copied)
        {
          continue;
        }
        const auto &arguments = i.call_arguments();
        wrappert w;
        w.family = a->family;
        w.pool = a->pool;
        bool ok = true;
        for(const std::size_t s : a->size_arguments)
        {
          if(s >= arguments.size())
          {
            ok = false;
            break;
          }
          const exprt &e = skip_typecast(arguments[s]);
          if(e.id() == ID_symbol)
          {
            const auto it = std::find(
              parameters.begin(),
              parameters.end(),
              to_symbol_expr(e).get_identifier());
            if(it != parameters.end())
            {
              w.size_arguments.push_back(
                static_cast<std::size_t>(it - parameters.begin()));
              continue;
            }
          }
          if(!e.is_constant())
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
    if(!changed)
      break;
  }
}

void perf_memory_analysist::read_client_loops()
{
  if(options.client_loops_file.empty())
    return;
  std::ifstream in{options.client_loops_file};
  if(!in)
  {
    log.warning() << "perf-findings: cannot read client loops from '"
                  << options.client_loops_file << "'" << messaget::eom;
    return;
  }
  std::string line;
  while(std::getline(in, line))
  {
    std::istringstream fields{line};
    std::string function, count, packages;
    if(!std::getline(fields, function, '\t') || function.empty())
      continue;
    std::getline(fields, count, '\t');
    std::getline(fields, packages, '\t');
    auto &set = client_loops[function];
    std::istringstream names{packages};
    std::string package;
    while(std::getline(names, package, ','))
    {
      if(!package.empty())
        set.insert(package);
    }
    if(set.empty())
    {
      const long n = std::strtol(count.c_str(), nullptr, 10);
      for(long i = 0; i < n; ++i)
        set.insert("#" + std::to_string(i + 1));
    }
    if(set.empty())
      client_loops.erase(function);
  }
}

const perf_memory_summaryt *
perf_memory_analysist::summary_of(const irep_idt &callee) const
{
  const auto s = summaries.find(callee);
  if(s != summaries.end())
    return &s->second;
  if(body_of(callee) != nullptr)
    return nullptr;
  const function_summaryt *d = database.find(callee);
  if(d == nullptr)
    d = database.find(perf_aspace_display_name(callee));
  if(d == nullptr || d->memory_ops.empty())
    return nullptr;
  return &d->memory_ops;
}

// The local analysis

std::optional<std::size_t> perf_memory_analysist::parameter_index(
  const irep_idt &function,
  const irep_idt &id) const
{
  const goto_functiont *body = body_of(function);
  if(body == nullptr)
    return {};
  const auto &p = body->parameter_identifiers;
  const auto it = std::find(p.begin(), p.end(), id);
  if(it == p.end())
    return {};
  return static_cast<std::size_t>(it - p.begin());
}

/// \return the stronger of two locations' roots: global, then a parameter,
///   then an owner, then a local; the key of \p a if it has one
static locationt merge_roots(const locationt &a, const locationt &b)
{
  locationt r = a;
  if(r.key.empty())
    r.key = b.key;
  if(r.base.empty())
    r.base = b.base;
  if(r.instance.empty())
    r.instance = b.instance;
  if(r.global || b.global)
  {
    r.global = true;
    r.root.reset();
    r.owner.reset();
    r.local = false;
    return r;
  }
  if(!r.root.has_value() && b.root.has_value())
  {
    r.root = b.root;
    r.owner.reset();
    r.local = false;
  }
  if(!r.root.has_value() && !r.owner.has_value() && b.owner.has_value())
  {
    r.owner = b.owner;
    r.local = false;
  }
  if(!r.root.has_value() && !r.owner.has_value())
    r.local = r.local || b.local;
  return r;
}

locationt perf_memory_analysist::deref_location(
  const std::set<valuet> &values,
  const std::string &key) const
{
  locationt result;
  result.key = key;
  bool first = true;
  for(const auto &v : values)
  {
    locationt l;
    switch(v.kind)
    {
    case valuet::kindt::ADDRESS:
      l = v.location;
      if(!key.empty())
        l.key = key;
      break;
    case valuet::kindt::LOAD:
      // the object that the pointer loaded from the location points to: a
      // container held in a member or a global is named by that location
      l = v.location;
      l.element = false;
      l.base = v.location.key;
      if(!key.empty())
        l.key = key;
      break;
    case valuet::kindt::PARAMETER:
      l.key = key;
      l.root = v.index;
      break;
    case valuet::kindt::FRESH:
      l.key = key;
      l.owner = v.index;
      break;
    }
    if(first)
      result = l;
    else
      result = merge_roots(result, l);
    first = false;
  }
  if(first)
    result.local = true;
  return result;
}

locationt perf_memory_analysist::object_roots(
  const irep_idt &function,
  const local_factst &l,
  const exprt &object,
  std::size_t depth) const
{
  const exprt &e = skip_typecast(object);
  if(depth > 8)
  {
    locationt r;
    r.local = true;
    return r;
  }
  if(e.id() == ID_symbol)
  {
    locationt r;
    const symbolt *s = lookup(to_symbol_expr(e).get_identifier());
    if(s != nullptr && s->is_static_lifetime)
      r.global = true;
    else
      r.local = true;
    return r;
  }
  if(e.id() == ID_member)
    return object_roots(function, l, to_member_expr(e).compound(), depth + 1);
  if(e.id() == ID_index)
  {
    const exprt &a = to_index_expr(e).array();
    if(a.type().id() == ID_array)
      return object_roots(function, l, a, depth + 1);
    return deref_location(eval(function, l, a, depth + 1), {});
  }
  if(e.id() == ID_dereference)
  {
    return deref_location(
      eval(function, l, to_dereference_expr(e).pointer(), depth + 1), {});
  }
  locationt r;
  r.local = true;
  return r;
}

locationt perf_memory_analysist::location_of(
  const irep_idt &function,
  const local_factst &l,
  const exprt &lvalue,
  std::size_t depth) const
{
  const exprt &e = skip_typecast(lvalue);
  locationt r;
  if(depth > 8)
  {
    r.local = true;
    return r;
  }
  if(e.id() == ID_symbol)
  {
    const irep_idt &id = to_symbol_expr(e).get_identifier();
    const symbolt *s = lookup(id);
    if(s != nullptr && s->is_static_lifetime)
    {
      r.key = "global:" + perf_aspace_display_name(s->name);
      r.global = true;
    }
    else
    {
      r.key = "local:" + id2string(id);
      r.local = true;
    }
    return r;
  }
  if(e.id() == ID_member)
  {
    const member_exprt &m = to_member_expr(e);
    r = object_roots(function, l, m.compound(), depth + 1);
    r.element = false;
    if(m.compound().type().id() == ID_struct_tag)
    {
      r.key =
        tag_name(to_struct_tag_type(m.compound().type()).get_identifier()) +
        "." + id2string(m.get_component_name());
    }
    else
      r.key.clear();
    return r;
  }
  if(e.id() == ID_index)
  {
    const exprt &a = to_index_expr(e).array();
    if(a.type().id() == ID_array)
      r = location_of(function, l, a, depth + 1);
    else
      r = deref_location(eval(function, l, a, depth + 1), {});
    r.element = true;
    return r;
  }
  if(e.id() == ID_dereference)
  {
    return deref_location(
      eval(function, l, to_dereference_expr(e).pointer(), depth + 1), {});
  }
  r.local = true;
  return r;
}

std::set<valuet> perf_memory_analysist::eval(
  const irep_idt &function,
  const local_factst &l,
  const exprt &expr,
  std::size_t depth) const
{
  std::set<valuet> result;
  const exprt &e = skip_typecast(expr);
  if(depth > 8)
    return result;
  if(e.id() == ID_symbol)
  {
    const irep_idt &id = to_symbol_expr(e).get_identifier();
    const symbolt *s = lookup(id);
    if(s == nullptr || s->type.id() == ID_code)
      return result;
    if(s->is_static_lifetime)
    {
      valuet v;
      v.kind = valuet::kindt::LOAD;
      v.location = location_of(function, l, e, depth + 1);
      result.insert(v);
      return result;
    }
    if(const auto p = parameter_index(function, id))
    {
      valuet v;
      v.kind = valuet::kindt::PARAMETER;
      v.index = *p;
      result.insert(v);
    }
    const auto src = l.sources.find(id);
    if(src != l.sources.end())
      result.insert(src->second.begin(), src->second.end());
    return result;
  }
  if(
    e.id() == ID_member || e.id() == ID_dereference ||
    (e.id() == ID_index && e.type().id() == ID_pointer))
  {
    valuet v;
    v.kind = valuet::kindt::LOAD;
    v.location = location_of(function, l, e, depth + 1);
    result.insert(v);
    return result;
  }
  if(e.id() == ID_index)
  {
    valuet v;
    v.kind = valuet::kindt::LOAD;
    v.location = location_of(function, l, e, depth + 1);
    result.insert(v);
    return result;
  }
  if(e.id() == ID_address_of)
  {
    valuet v;
    v.kind = valuet::kindt::ADDRESS;
    v.location =
      location_of(function, l, to_address_of_expr(e).object(), depth + 1);
    result.insert(v);
    return result;
  }
  if(e.id() == ID_plus || e.id() == ID_minus)
  {
    for(const auto &op : e.operands())
    {
      if(op.type().id() == ID_pointer)
      {
        const auto s = eval(function, l, op, depth + 1);
        result.insert(s.begin(), s.end());
      }
    }
    return result;
  }
  if(e.id() == ID_if)
  {
    const auto a = eval(function, l, to_if_expr(e).true_case(), depth + 1);
    const auto b = eval(function, l, to_if_expr(e).false_case(), depth + 1);
    result.insert(a.begin(), a.end());
    result.insert(b.begin(), b.end());
    return result;
  }
  return result;
}

void perf_memory_analysist::add_fate(
  local_factst &l,
  const valuet &v,
  fatet fate) const
{
  if(v.kind == valuet::kindt::FRESH)
  {
    auto &list = l.fresh_fates[v.index];
    if(list.size() < 32)
      list.push_back(std::move(fate));
  }
  else if(v.kind == valuet::kindt::PARAMETER)
  {
    auto &list = l.parameter_fates[v.index];
    if(list.size() < 32)
      list.push_back(std::move(fate));
  }
}

/// \return a location for the key \p key of a summary, reached from the
///   object of argument \p root of the call (or from a global)
static locationt summary_location(
  const std::string &key,
  const std::optional<std::size_t> &root,
  const std::vector<std::set<valuet>> &arguments,
  const std::function<locationt(const std::set<valuet> &, const std::string &)>
    &deref,
  const std::vector<std::string> &pointee_tags = {})
{
  locationt l;
  if(!root.has_value() || *root >= arguments.size())
  {
    l.key = key;
    l.global = key.rfind("global:", 0) == 0;
    if(!l.global)
      l.local = true;
    return l;
  }
  l = deref(arguments[*root], key);
  // the object of the argument is a container held in a member or global
  // (`&ci->cookielist[h]`): the callee's effect on a member of that object
  // (the argument points to a struct whose member the key is) is on the
  // container held there
  if(
    !key.empty() && l.instance.empty() && *root < pointee_tags.size() &&
    !pointee_tags[*root].empty() &&
    key.rfind(pointee_tags[*root] + ".", 0) == 0)
  {
    for(const auto &v : arguments[*root])
    {
      if(
        v.kind == valuet::kindt::ADDRESS && !v.location.key.empty() &&
        !v.location.local && v.location.key.rfind("local:", 0) != 0 &&
        v.location.key != key)
      {
        l.instance = v.location.key;
        break;
      }
    }
  }
  return l;
}

/// \return the member of the element that the insertion \p e of a callee's
///   \p summary links into its container, as the call's argument values
///   \p arguments give it: the callee's own record of it, else the address
///   of a member (`&entry->list`) passed for a parameter that the callee
///   links into the container (an INSERT fate reached from the container's
///   parameter); empty if there is none
static std::string linked_element(
  const perf_memory_summaryt &summary,
  const perf_container_effectt &e,
  const std::vector<std::set<valuet>> &arguments)
{
  if(!e.element.empty())
    return e.element;
  if(!e.root.has_value())
    return {};
  for(const auto &entry : summary.parameter_fates)
  {
    if(entry.first == *e.root || entry.first >= arguments.size())
      continue;
    const bool linked = std::any_of(
      entry.second.begin(),
      entry.second.end(),
      [&e](const perf_memory_fatet &f) {
        return f.kind == perf_memory_fatet::kindt::INSERT && f.root == e.root;
      });
    if(!linked)
      continue;
    for(const auto &v : arguments[entry.first])
    {
      if(
        v.kind == valuet::kindt::ADDRESS &&
        v.location.key.find('.') != std::string::npos &&
        v.location.key.rfind("local:", 0) != 0 &&
        v.location.key.rfind("global:", 0) != 0)
      {
        return v.location.key;
      }
    }
  }
  return {};
}

void perf_memory_analysist::lift_call(
  const irep_idt &function,
  local_factst &l,
  targett t,
  const irep_idt &callee,
  const perf_memory_summaryt &summary) const
{
  const auto &arguments = t->call_arguments();
  std::vector<std::set<valuet>> values;
  std::vector<std::string> tags;
  for(const auto &a : arguments)
  {
    values.push_back(eval(function, l, a));
    const auto tag = pointee_tag(a.type());
    tags.push_back(tag.has_value() ? tag_name(*tag) : std::string{});
  }
  const auto deref = [this](const std::set<valuet> &v, const std::string &k)
  { return deref_location(v, k); };
  const std::string name = perf_aspace_display_name(callee);
  for(const auto &entry : summary.parameter_fates)
  {
    if(entry.first >= values.size())
      continue;
    for(const auto &v : values[entry.first])
    {
      if(v.kind != valuet::kindt::FRESH && v.kind != valuet::kindt::PARAMETER)
        continue;
      for(const auto &f : entry.second)
      {
        if(f.kind == perf_memory_fatet::kindt::RETURN)
          continue;
        fatet fate;
        fate.kind = f.kind;
        fate.at = t;
        fate.via = name;
        fate.origin = f.where;
        if(f.kind == perf_memory_fatet::kindt::ESCAPE)
          fate.callee = f.key;
        else if(
          f.kind == perf_memory_fatet::kindt::STORE ||
          f.kind == perf_memory_fatet::kindt::INSERT)
        {
          fate.location = summary_location(f.key, f.root, values, deref, tags);
        }
        add_fate(l, v, std::move(fate));
      }
    }
  }
  const bool model_callee = body_of(callee) != nullptr;
  for(const auto &e : summary.inserts)
  {
    container_eventt c;
    c.location = summary_location(e.key, e.root, values, deref, tags);
    // the callee's own event is recorded with its key (an event on a
    // container held where the caller points it is the caller's)
    c.from_model_callee =
      model_callee && !e.key.empty() && c.location.instance.empty();
    c.how = e.how;
    c.at = t;
    c.via = name;
    c.origin = e.where;
    c.capped = e.capped;
    c.evicts = e.evicts;
    c.element = linked_element(summary, e, values);
    if(l.lifted_inserts++ < 64)
      l.inserts.push_back(std::move(c));
  }
  for(const auto &e : summary.removes)
  {
    container_eventt c;
    c.location = summary_location(e.key, e.root, values, deref, tags);
    c.from_model_callee =
      model_callee && !e.key.empty() && c.location.instance.empty();
    c.how = e.how;
    c.at = t;
    c.via = name;
    c.origin = e.where;
    c.guard = perf_removal_guard_of(e.guard);
    if(l.lifted_removes++ < 64)
      l.removes.push_back(std::move(c));
  }
}

local_factst perf_memory_analysist::analyse(const irep_idt &function)
{
  local_factst l;
  const goto_functiont *body = body_of(function);
  if(body == nullptr || id2string(function).rfind(CPROVER_PREFIX, 0) == 0)
    return l;
  const auto &instructions = body->body.instructions;
  // the fresh values
  auto &fresh_at = l.fresh_at;
  for(auto t = instructions.begin(); t != instructions.end(); ++t)
  {
    if(t->is_function_call())
    {
      const irep_idt callee = perf_callee_name(t->call_function());
      const std::string name = perf_aspace_display_name(callee);
      if(allocator_of(name).has_value())
      {
        fresh_at[t->location_number].push_back(l.fresh.size());
        l.fresh.push_back({t, name, true, {}});
      }
      else if(t->call_function().id() == ID_symbol)
      {
        if(const auto *s = summary_of(callee))
        {
          if(!s->fresh_sites.empty())
          {
            fresh_at[t->location_number].push_back(l.fresh.size());
            l.fresh.push_back({t, name, false, {}});
          }
          for(const auto out : s->fresh_out)
          {
            fresh_at[t->location_number].push_back(l.fresh.size());
            l.fresh.push_back({t, name, false, out});
          }
        }
      }
    }
    else if(t->is_assign() && t->assign_rhs().id() == ID_side_effect)
    {
      const irep_idt &statement =
        to_side_effect_expr(t->assign_rhs()).get_statement();
      if(statement == ID_cpp_new || statement == ID_cpp_new_array)
      {
        fresh_at[t->location_number].push_back(l.fresh.size());
        l.fresh.push_back({t, id2string(statement), true, {}});
      }
    }
  }
  l.fresh_fates.resize(l.fresh.size());
  // the sources of locals, flow-insensitively
  const auto is_local = [this](const exprt &e) { return is_local_symbol(e); };
  for(int round = 0; round < 4; ++round)
  {
    bool changed = false;
    const auto add = [this, &l, &changed](const irep_idt &id, const valuet &v)
    {
      // only pointers carry objects
      const symbolt *symbol = lookup(id);
      if(symbol == nullptr || symbol->type.id() != ID_pointer)
        return;
      auto &set = l.sources[id];
      if(set.size() < 16 && set.insert(v).second)
        changed = true;
    };
    for(auto t = instructions.begin(); t != instructions.end(); ++t)
    {
      if(t->is_assign())
      {
        const exprt &lhs = skip_typecast(t->assign_lhs());
        if(!is_local(lhs))
          continue;
        const irep_idt &id = to_symbol_expr(lhs).get_identifier();
        const auto f = fresh_at.find(t->location_number);
        if(f != fresh_at.end())
        {
          for(const auto i : f->second)
          {
            valuet v;
            v.kind = valuet::kindt::FRESH;
            v.index = i;
            add(id, v);
          }
          continue;
        }
        for(const auto &v : eval(function, l, t->assign_rhs()))
          add(id, v);
      }
      else if(t->is_function_call())
      {
        const auto f = fresh_at.find(t->location_number);
        const exprt &lhs = skip_typecast(t->call_lhs());
        if(f != fresh_at.end())
        {
          for(const auto i : f->second)
          {
            valuet v;
            v.kind = valuet::kindt::FRESH;
            v.index = i;
            if(!l.fresh[i].out.has_value())
            {
              if(is_local(lhs))
                add(to_symbol_expr(lhs).get_identifier(), v);
            }
            else if(*l.fresh[i].out < t->call_arguments().size())
            {
              // returned through an out-parameter `&local`
              const exprt &a =
                skip_typecast(t->call_arguments()[*l.fresh[i].out]);
              if(
                a.id() == ID_address_of &&
                is_local(to_address_of_expr(a).object()))
              {
                add(
                  to_symbol_expr(to_address_of_expr(a).object())
                    .get_identifier(),
                  v);
              }
            }
          }
        }
        if(!is_local(lhs))
          continue;
        // a callee that returns one of its arguments
        const irep_idt callee = perf_callee_name(t->call_function());
        const std::string name = perf_aspace_display_name(callee);
        const auto ins = insertions().find(name);
        if(ins != insertions().end() && ins->second.returns_head)
        {
          for(const auto &v :
              eval(function, l, t->call_arguments()[ins->second.container]))
          {
            add(to_symbol_expr(lhs).get_identifier(), v);
          }
          continue;
        }
        if(t->call_function().id() != ID_symbol)
          continue;
        if(const auto *s = summary_of(callee))
        {
          for(const auto &entry : s->parameter_fates)
          {
            if(entry.first >= t->call_arguments().size())
              continue;
            for(const auto &fate : entry.second)
            {
              if(fate.kind != perf_memory_fatet::kindt::RETURN)
                continue;
              for(const auto &v :
                  eval(function, l, t->call_arguments()[entry.first]))
                add(to_symbol_expr(lhs).get_identifier(), v);
            }
          }
          // a pointer loaded from the object of an argument (the head of a
          // list, the next node): it points into the argument's container
          for(const auto &load : s->returned_loads)
          {
            if(load.second >= t->call_arguments().size())
              continue;
            std::vector<std::set<valuet>> arguments(t->call_arguments().size());
            arguments[load.second] =
              eval(function, l, t->call_arguments()[load.second]);
            if(arguments[load.second].empty())
              continue;
            valuet v;
            v.kind = valuet::kindt::LOAD;
            std::vector<std::string> tags(t->call_arguments().size());
            const auto tag =
              pointee_tag(t->call_arguments()[load.second].type());
            if(tag.has_value())
              tags[load.second] = tag_name(*tag);
            v.location = summary_location(
              load.first,
              load.second,
              arguments,
              [this](const std::set<valuet> &x, const std::string &k)
              { return deref_location(x, k); },
              tags);
            add(to_symbol_expr(lhs).get_identifier(), v);
          }
        }
      }
    }
    if(!changed)
      break;
  }
  // the nodes linked to the old head of a list
  auto &linked = l.linked;
  for(const auto &t : instructions)
  {
    if(!t.is_assign())
      continue;
    const exprt &lhs = skip_typecast(t.assign_lhs());
    if(lhs.id() != ID_member)
      continue;
    const member_exprt &m = to_member_expr(lhs);
    if(m.compound().type().id() != ID_struct_tag)
      continue;
    const irep_idt &tag =
      to_struct_tag_type(m.compound().type()).get_identifier();
    if(!is_self_member(tag, m.get_component_name(), goto_model.symbol_table))
      continue;
    const exprt &object = skip_typecast(m.compound());
    if(object.id() != ID_dereference)
      continue;
    // a node appended after another (`tail->next = n`): linked
    for(const auto &v : eval(function, l, t.assign_rhs()))
    {
      if(v.kind == valuet::kindt::FRESH || v.kind == valuet::kindt::PARAMETER)
        linked.insert({v, {}});
    }
    for(const auto &head : eval(function, l, t.assign_rhs()))
    {
      if(
        head.kind != valuet::kindt::LOAD || head.location.key.empty() ||
        head.location.local)
      {
        continue;
      }
      for(const auto &v :
          eval(function, l, to_dereference_expr(object).pointer()))
        linked.insert({v, head.location.key});
    }
  }
  // a list whose tail is kept as a pointer to the last node's link
  // (`*tail = n; tail = &n->next;`): n is linked
  for(const auto &t : instructions)
  {
    if(!t.is_assign())
      continue;
    const exprt &rhs = skip_typecast(t.assign_rhs());
    if(rhs.id() != ID_address_of)
      continue;
    const exprt &object = skip_typecast(to_address_of_expr(rhs).object());
    if(object.id() != ID_member)
      continue;
    const member_exprt &m = to_member_expr(object);
    if(m.compound().type().id() != ID_struct_tag)
      continue;
    const irep_idt &tag =
      to_struct_tag_type(m.compound().type()).get_identifier();
    if(!is_self_member(tag, m.get_component_name(), goto_model.symbol_table))
      continue;
    const exprt &node = skip_typecast(m.compound());
    if(node.id() != ID_dereference)
      continue;
    for(const auto &v : eval(function, l, to_dereference_expr(node).pointer()))
    {
      if(v.kind == valuet::kindt::FRESH || v.kind == valuet::kindt::PARAMETER)
        linked.insert({v, {}});
    }
  }
  // fates and container events
  for(auto t = instructions.begin(); t != instructions.end(); ++t)
  {
    if(t->is_assign())
      analyse_assignment(function, l, t);
    else if(t->is_set_return_value())
    {
      for(const auto &v : eval(function, l, t->return_value()))
      {
        fatet fate;
        fate.kind = perf_memory_fatet::kindt::RETURN;
        fate.at = t;
        add_fate(l, v, fate);
      }
    }
    else if(t->is_function_call())
      analyse_call(function, l, t);
  }
  // the conditions that can skip each removal (for a removal through a
  // callee, also the callee's own)
  for(auto &r : l.removes)
  {
    const perf_removal_guardt own = guard_of(function, l, r.at);
    if(static_cast<int>(own) > static_cast<int>(r.guard))
      r.guard = own;
  }
  drop_own_links(function, l);
  find_caps(function, l);
  return l;
}

void perf_memory_analysist::drop_own_links(
  const irep_idt &function,
  local_factst &l) const
{
  const symbolt *symbol = lookup(function);
  if(symbol == nullptr || symbol->type.id() != ID_code)
    return;
  const auto &parameters = to_code_type(symbol->type).parameters();
  l.removes.erase(
    std::remove_if(
      l.removes.begin(),
      l.removes.end(),
      [&](const container_eventt &r)
      {
        if(
          (r.how != "unlink" && r.how != "unlink-middle") || !r.via.empty() ||
          !r.location.root.has_value() || r.location.global ||
          !r.location.base.empty() || *r.location.root >= parameters.size())
        {
          return false;
        }
        // a link member of the parameter's own node
        const auto node = pointee_tag(parameters[*r.location.root].type());
        const std::string prefix =
          node.has_value() ? tag_name(*node) + "." : std::string{};
        if(
          prefix.empty() || r.location.key.rfind(prefix, 0) != 0 ||
          !is_self_member(
            *node,
            r.location.key.substr(prefix.size()),
            goto_model.symbol_table))
        {
          return false;
        }
        const auto fates = l.parameter_fates.find(*r.location.root);
        return fates != l.parameter_fates.end() &&
               std::any_of(
                 fates->second.begin(),
                 fates->second.end(),
                 [](const fatet &f)
                 { return f.kind == perf_memory_fatet::kindt::INSERT; });
      }),
    l.removes.end());
}

void perf_memory_analysist::analyse_assignment(
  const irep_idt &function,
  local_factst &l,
  targett t) const
{
  const auto &fresh_at = l.fresh_at;
  const auto &linked = l.linked;
  const auto is_local = [this](const exprt &e) { return is_local_symbol(e); };
  const exprt &lhs = t->assign_lhs();
  if(is_local(skip_typecast(lhs)))
    return;
  // the locations written: one per pointer value of a dereference
  std::vector<locationt> locations;
  {
    const exprt &e = skip_typecast(lhs);
    if(e.id() == ID_dereference)
    {
      for(const auto &v : eval(function, l, to_dereference_expr(e).pointer()))
      {
        locations.push_back(deref_location({v}, {}));
      }
    }
    if(locations.empty())
      locations.push_back(location_of(function, l, lhs));
  }
  const locationt &loc = locations.front();
  const exprt &rhs = skip_typecast(t->assign_rhs());
  std::set<valuet> values;
  const auto f = fresh_at.find(t->location_number);
  if(f != fresh_at.end())
  {
    for(const auto i : f->second)
    {
      valuet v;
      v.kind = valuet::kindt::FRESH;
      v.index = i;
      values.insert(v);
    }
  }
  else
    values = eval(function, l, rhs);
  const auto node = pointee_tag(lhs.type());
  const bool node_pointer =
    node.has_value() && self_member(*node, goto_model.symbol_table).has_value();
  // a list link: the member is the node type's own link
  bool link_member = false;
  if(node_pointer && skip_typecast(lhs).id() == ID_member)
  {
    const member_exprt &m = to_member_expr(skip_typecast(lhs));
    link_member =
      m.compound().type().id() == ID_struct_tag &&
      to_struct_tag_type(m.compound().type()).get_identifier() == *node;
  }
  bool inserted = false;
  for(const auto &v : values)
  {
    // a node linked into a list: stored into a link, or into a head
    // after its link got the old head
    bool list = false;
    if(node_pointer && !v.location.element)
    {
      list = link_member;
      for(const auto &x : locations)
        list |= !x.key.empty() && (linked.count({v, x.key}) != 0 ||
                                   linked.count({v, std::string{}}) != 0);
    }
    // a link member gets a new node (not a node loaded from a list, as
    // when unlinking `prev->next = p->next`)
    if(
      list && (!link_member || v.kind == valuet::kindt::FRESH ||
               v.kind == valuet::kindt::PARAMETER))
    {
      inserted = true;
    }
    if(v.kind != valuet::kindt::FRESH && v.kind != valuet::kindt::PARAMETER)
      continue;
    for(const auto &x : locations)
    {
      fatet fate;
      fate.at = t;
      fate.location = x;
      if(list)
      {
        fate.kind = perf_memory_fatet::kindt::INSERT;
        fate.style = link_member ? "linked-list-next" : "linked-list";
      }
      else if(x.element && !x.key.empty())
      {
        fate.kind = perf_memory_fatet::kindt::INSERT;
        fate.style = "array";
      }
      else
        fate.kind = perf_memory_fatet::kindt::STORE;
      add_fate(l, v, fate);
    }
  }
  if(inserted)
  {
    for(const auto &x : locations)
    {
      if(l.inserts.size() >= 256)
        break;
      container_eventt c;
      c.location = x;
      c.how = link_member ? "linked-list-tail" : "linked-list";
      c.at = t;
      c.node = node;
      // a node appended after the one a pointer loaded from a location
      // points to (`last->next = n`): the list of that location
      if(link_member)
      {
        if(x.base.empty() || x.base == x.key)
          continue;
        c.location.key = x.base;
      }
      l.inserts.push_back(c);
    }
  }
  // unlinking: the head or a link gets a node's link
  if(rhs.id() == ID_member && node_pointer)
  {
    const member_exprt &m = to_member_expr(rhs);
    if(
      m.compound().type().id() == ID_struct_tag &&
      to_struct_tag_type(m.compound().type()).get_identifier() == *node &&
      is_self_member(*node, m.get_component_name(), goto_model.symbol_table))
    {
      for(const auto &x : locations)
      {
        if(l.removes.size() >= 256)
          break;
        container_eventt c;
        c.location = x;
        c.how = link_member && x.key == loc.key && locations.size() == 1
                  ? "unlink-middle"
                  : "unlink";
        c.at = t;
        c.node = node;
        l.removes.push_back(c);
      }
    }
  }
  // unlinking through a local that holds a node's link (`next =
  // serv->next; ... *up = next;`)
  else if(node_pointer && is_local(rhs))
  {
    const std::string prefix = tag_name(*node) + ".";
    bool link = false;
    for(const auto &v : values)
    {
      if(
        v.kind == valuet::kindt::LOAD && v.location.key.rfind(prefix, 0) == 0 &&
        is_self_member(
          *node, v.location.key.substr(prefix.size()), goto_model.symbol_table))
      {
        link = true;
      }
    }
    for(const auto &x : locations)
    {
      if(!link || l.removes.size() >= 256)
        break;
      container_eventt c;
      c.location = x;
      c.how = "unlink";
      c.at = t;
      c.node = node;
      l.removes.push_back(c);
    }
  }
  // clearing the head of a list (not the initialisation of a fresh
  // object's member)
  if(rhs.is_zero() && node_pointer)
  {
    for(const auto &x : locations)
    {
      if(x.key.empty() || x.owner.has_value() || l.removes.size() >= 256)
        continue;
      container_eventt c;
      c.location = x;
      c.how = "clear";
      c.at = t;
      c.node = node;
      l.removes.push_back(c);
    }
  }
}

void perf_memory_analysist::analyse_call(
  const irep_idt &function,
  local_factst &l,
  targett t) const
{
  const auto &fresh_at = l.fresh_at;
  const auto is_local = [this](const exprt &e) { return is_local_symbol(e); };
  const auto &arguments = t->call_arguments();
  const irep_idt callee = perf_callee_name(t->call_function());
  const std::string name = perf_aspace_display_name(callee);
  // the fresh value of the call stored into a member or global
  {
    const auto f = fresh_at.find(t->location_number);
    if(f != fresh_at.end())
    {
      for(const auto i : f->second)
      {
        valuet v;
        v.kind = valuet::kindt::FRESH;
        v.index = i;
        std::optional<locationt> loc;
        if(!l.fresh[i].out.has_value())
        {
          if(
            t->call_lhs().is_not_nil() &&
            !is_local(skip_typecast(t->call_lhs())))
            loc = location_of(function, l, t->call_lhs());
        }
        else if(*l.fresh[i].out < arguments.size())
        {
          const auto a = eval(function, l, arguments[*l.fresh[i].out]);
          bool local_address = false;
          for(const auto &x : a)
          {
            local_address |= x.kind == valuet::kindt::ADDRESS &&
                             x.location.local && !x.location.key.empty() &&
                             x.location.key.rfind("local:", 0) == 0;
          }
          if(!local_address)
            loc = deref_location(a, {});
        }
        if(loc.has_value())
        {
          fatet fate;
          fate.kind = perf_memory_fatet::kindt::STORE;
          fate.at = t;
          fate.location = *loc;
          if(loc->element && !loc->key.empty())
          {
            fate.kind = perf_memory_fatet::kindt::INSERT;
            fate.style = "array";
          }
          add_fate(l, v, fate);
        }
      }
    }
  }
  // frees
  bool handled = false;
  for(std::size_t i = 0; i < arguments.size(); ++i)
  {
    if(!frees_argument(name, i))
      continue;
    handled = true;
    for(const auto &v : eval(function, l, arguments[i]))
    {
      if(
        v.kind == valuet::kindt::LOAD && !v.location.key.empty() &&
        !v.location.local && l.removes.size() < 256)
      {
        container_eventt c;
        c.location = v.location;
        c.how = "free";
        c.at = t;
        l.removes.push_back(c);
        continue;
      }
      fatet fate;
      fate.kind = perf_memory_fatet::kindt::FREE;
      fate.at = t;
      add_fate(l, v, fate);
    }
  }
  // insertions
  const auto ins = insertions().find(name);
  if(ins != insertions().end() && ins->second.container < arguments.size())
  {
    handled = true;
    locationt c;
    if(
      ins->second.returns_head && t->call_lhs().is_not_nil() &&
      !is_local(skip_typecast(t->call_lhs())))
    {
      c = location_of(function, l, t->call_lhs());
    }
    else
      c =
        deref_location(eval(function, l, arguments[ins->second.container]), {});
    const bool removal = name == "apr_hash_set" && arguments.size() == 4 &&
                         skip_typecast(arguments[3]).is_zero();
    container_eventt event;
    event.location = c;
    event.at = t;
    if(removal)
    {
      event.how = "remove";
      if(l.removes.size() < 256)
        l.removes.push_back(event);
    }
    else
    {
      event.how = ins->second.style;
      if(l.inserts.size() < 256)
        l.inserts.push_back(event);
      for(const auto e : ins->second.elements)
      {
        if(e >= arguments.size())
          continue;
        for(const auto &v : eval(function, l, arguments[e]))
        {
          fatet fate;
          fate.kind = perf_memory_fatet::kindt::INSERT;
          fate.at = t;
          fate.location = c;
          fate.style = ins->second.style;
          add_fate(l, v, fate);
        }
      }
    }
  }
  const auto rem = removals().find(name);
  if(rem != removals().end() && rem->second.first < arguments.size())
  {
    handled = true;
    container_eventt event;
    event.location =
      deref_location(eval(function, l, arguments[rem->second.first]), {});
    event.how = rem->second.second;
    event.at = t;
    if(l.removes.size() < 256)
      l.removes.push_back(event);
  }
  const auto look = lookups().find(name);
  if(look != lookups().end() && look->second < arguments.size())
  {
    container_eventt event;
    event.location =
      deref_location(eval(function, l, arguments[look->second]), {});
    event.how = "lookup";
    event.at = t;
    if(l.lookups.size() < 64)
      l.lookups.push_back(event);
  }
  if(is_size_function(name) && !arguments.empty())
  {
    handled = true;
    const exprt &lhs = skip_typecast(t->call_lhs());
    if(is_local(lhs))
    {
      l.size_locals[to_symbol_expr(lhs).get_identifier()] =
        deref_location(eval(function, l, arguments[0]), {});
    }
  }
  if(handled || allocator_of(name).has_value())
    return;
  pop_through_result(function, l, t);
  // a call of a function named for removing that gets the address of a
  // member or global (`vertices_del(&ted->vertices, v)`, `rb_erase(&n->rb,
  // &m->io_events)`): a removal from the container held there, whatever
  // the callee's own facts say (balanced trees relink nodes when they
  // remove one)
  if(is_removal_call_name(name))
  {
    for(const auto &a : arguments)
    {
      for(const auto &v : eval(function, l, a))
      {
        // a member (keys are type-based, so also of an object reached
        // through a local whose source is not known) or a global
        if(
          v.kind != valuet::kindt::ADDRESS || v.location.key.empty() ||
          v.location.key.rfind("local:", 0) == 0 ||
          (v.location.local && v.location.key.find('.') == std::string::npos) ||
          l.removes.size() >= 256)
        {
          continue;
        }
        container_eventt c;
        c.location = v.location;
        c.location.element = false;
        c.location.local = false;
        c.how = "remove";
        c.at = t;
        c.via = name;
        l.removes.push_back(c);
      }
    }
  }
  // callees with summaries (direct, or the candidates of a pointer)
  std::vector<irep_idt> targets;
  if(t->call_function().id() == ID_symbol)
    targets.push_back(callee);
  else if(
    const auto c = function_pointers.candidates(t->call_function(), ns, 8))
  {
    targets.insert(targets.end(), c->begin(), c->end());
  }
  bool summarised = false;
  for(const auto &target : targets)
  {
    if(const auto *s = summary_of(target))
    {
      lift_call(function, l, t, target, *s);
      summarised = true;
    }
    else if(body_of(target) != nullptr)
      summarised = true;
  }
  if(summarised || name.empty())
    return;
  // a function without a body or summary
  const typet &type = t->call_function().type();
  for(std::size_t i = 0; i < arguments.size(); ++i)
  {
    if(arguments[i].type().id() != ID_pointer)
      continue;
    bool to_const = false;
    if(type.id() == ID_code && i < to_code_type(type).parameters().size())
    {
      const typet &p = to_code_type(type).parameters()[i].type();
      to_const = p.id() == ID_pointer &&
                 to_pointer_type(p).base_type().get_bool(ID_C_constant);
    }
    if(to_const || keeps_no_pointer(name))
      continue;
    for(const auto &v : eval(function, l, arguments[i]))
    {
      fatet fate;
      fate.at = t;
      if(i == 0 && is_release_name(name))
        fate.kind = perf_memory_fatet::kindt::FREE;
      else
      {
        fate.kind = perf_memory_fatet::kindt::ESCAPE;
        fate.callee = name;
      }
      add_fate(l, v, fate);
    }
  }
}

void perf_memory_analysist::pop_through_result(
  const irep_idt &function,
  local_factst &l,
  targett t) const
{
  const exprt &lhs = skip_typecast(t->call_lhs());
  if(
    lhs.is_nil() || is_local_symbol(lhs) ||
    t->call_function().id() != ID_symbol || l.removes.size() >= 256)
  {
    return;
  }
  const irep_idt callee = perf_callee_name(t->call_function());
  const perf_memory_summaryt *summary = summary_of(callee);
  if(summary == nullptr)
    return;
  const locationt head = location_of(function, l, lhs);
  if(head.key.empty() || head.local)
    return;
  const auto &arguments = t->call_arguments();
  for(const auto &load : summary->returned_loads)
  {
    if(load.second >= arguments.size())
      continue;
    // the callee returns the next link of the node it gets
    const auto node = pointee_tag(arguments[load.second].type());
    const std::string prefix =
      node.has_value() ? tag_name(*node) + "." : std::string{};
    if(
      prefix.empty() || load.first.rfind(prefix, 0) != 0 ||
      !is_self_member(
        *node, load.first.substr(prefix.size()), goto_model.symbol_table))
    {
      continue;
    }
    // and frees that node
    const auto fates = summary->parameter_fates.find(load.second);
    if(
      fates == summary->parameter_fates.end() ||
      std::none_of(
        fates->second.begin(),
        fates->second.end(),
        [](const perf_memory_fatet &f)
        { return f.kind == perf_memory_fatet::kindt::FREE; }))
    {
      continue;
    }
    // and the node is the head that the result is stored into
    bool same = false;
    for(const auto &v : eval(function, l, arguments[load.second]))
      same |= v.kind == valuet::kindt::LOAD && v.location.key == head.key;
    if(!same)
      continue;
    container_eventt c;
    c.location = head;
    c.how = "pop";
    c.at = t;
    c.node = node;
    c.via = perf_aspace_display_name(callee);
    l.removes.push_back(c);
    return;
  }
}

/// \return true if \p a and \p b name the same container
static bool same_container(const locationt &a, const locationt &b)
{
  if(!a.container().empty() || !b.container().empty())
    return a.container() == b.container();
  return (a.root.has_value() && a.root == b.root) ||
         (a.owner.has_value() && a.owner == b.owner);
}

void perf_memory_analysist::find_caps(const irep_idt &function, local_factst &l)
  const
{
  if(l.inserts.empty())
    return;
  const goto_functiont *body = body_of(function);
  // eviction: a removal from the same container in the same function
  for(auto &i : l.inserts)
  {
    for(const auto &r : l.removes)
    {
      if(r.how == "clear" || r.how == "free")
        continue;
      // the same container, or an unlinking of a node of the same list type
      if(
        same_container(i.location, r.location) ||
        (i.node.has_value() && i.node == r.node &&
         (r.how == "unlink" || r.how == "unlink-middle") &&
         r.location.base == i.location.key))
      {
        i.evicts = true;
      }
    }
  }
  // caps: a comparison of a count of the container with a limit before
  // the insertion
  for(auto &i : l.inserts)
  {
    std::string tag;
    const auto dot = i.location.key.find('.');
    if(dot != std::string::npos && i.location.key.rfind("global:", 0) != 0)
      tag = i.location.key.substr(0, dot);
    for(const auto &t : body->body.instructions)
    {
      if(t.location_number >= i.at->location_number)
        break;
      if(!t.is_goto() || t.condition().is_true())
        continue;
      // a guard: the jump skips the insertion
      bool skips = false;
      for(const auto &target : t.targets)
        skips |= target->location_number > i.at->location_number;
      if(!skips)
        continue;
      exprt c = t.condition();
      if(c.id() == ID_not)
        c = to_not_expr(c).op();
      if(
        c.id() != ID_lt && c.id() != ID_le && c.id() != ID_gt &&
        c.id() != ID_ge && c.id() != ID_equal && c.id() != ID_notequal)
      {
        continue;
      }
      if(c.operands().size() != 2)
        continue;
      const auto counter = [&](const exprt &x)
      {
        const exprt &e = skip_typecast(x);
        if(e.id() == ID_symbol)
        {
          const auto s = l.size_locals.find(to_symbol_expr(e).get_identifier());
          if(s != l.size_locals.end() && same_container(s->second, i.location))
            return true;
          const symbolt *sym = lookup(to_symbol_expr(e).get_identifier());
          return sym != nullptr && sym->is_static_lifetime &&
                 i.location.global &&
                 is_count_name(perf_aspace_display_name(sym->base_name));
        }
        if(e.id() == ID_member)
        {
          const member_exprt &m = to_member_expr(e);
          if(!is_count_name(id2string(m.get_component_name())))
            return false;
          if(m.compound().type().id() != ID_struct_tag)
            return false;
          const std::string t2 =
            tag_name(to_struct_tag_type(m.compound().type()).get_identifier());
          return !tag.empty() && t2 == tag;
        }
        return false;
      };
      const auto limit = [&](const exprt &x)
      {
        const exprt &e = skip_typecast(x);
        if(e.is_constant())
          return !e.is_zero();
        if(e.id() == ID_symbol)
        {
          const symbolt *sym = lookup(to_symbol_expr(e).get_identifier());
          return sym != nullptr && (sym->is_static_lifetime ||
                                    is_max_name(id2string(sym->base_name)));
        }
        if(e.id() == ID_member)
          return true;
        return false;
      };
      const exprt &a = c.operands()[0];
      const exprt &b = c.operands()[1];
      if((counter(a) && limit(b)) || (counter(b) && limit(a)))
      {
        i.capped = true;
        i.cap = text(function, c) + " at " +
                perf_aspace_location_text(t.source_location());
        break;
      }
    }
  }
}

perf_memory_summaryt perf_memory_analysist::summarise(
  const irep_idt &function,
  const local_factst &l) const
{
  perf_memory_summaryt s;
  const auto visible = [](const locationt &loc)
  {
    return loc.global || loc.root.has_value() ||
           (!loc.key.empty() && !loc.local && !loc.owner.has_value() &&
            loc.key.rfind("local:", 0) != 0);
  };
  const auto convert = [&](const fatet &f) -> std::optional<perf_memory_fatet>
  {
    perf_memory_fatet r;
    r.kind = f.kind;
    r.where = f.origin.empty() ? where(function, f.at) : f.origin;
    if(f.kind == perf_memory_fatet::kindt::ESCAPE)
      r.key = f.callee;
    else if(
      f.kind == perf_memory_fatet::kindt::STORE ||
      f.kind == perf_memory_fatet::kindt::INSERT)
    {
      if(f.location.key.rfind("local:", 0) == 0)
        return {};
      r.key = f.location.key;
      if(!f.location.global)
        r.root = f.location.root;
      if(!visible(f.location) && r.key.empty())
        return {};
    }
    return r;
  };
  for(const auto &entry : l.parameter_fates)
  {
    for(const auto &f : entry.second)
    {
      if(const auto r = convert(f))
      {
        auto &set = s.parameter_fates[entry.first];
        if(set.size() < 12)
          set.insert(*r);
      }
    }
  }
  const auto effect =
    [&](const container_eventt &e) -> std::optional<perf_container_effectt>
  {
    if(!visible(e.location) || e.location.container().rfind("local:", 0) == 0)
      return {};
    // a callee's effect on a global container is in the callee's own
    // summary; only effects on containers reached from parameters are
    // passed on to callers
    if(!e.via.empty() && !e.location.root.has_value())
      return {};
    perf_container_effectt r;
    r.key = e.location.container();
    if(!e.location.global)
      r.root = e.location.root;
    r.how = e.how;
    r.where = e.origin.empty() ? where(function, e.at) : e.origin;
    r.capped = e.capped;
    r.evicts = e.evicts;
    r.guard = as_string(e.guard);
    r.element = e.element;
    return r;
  };
  for(const auto &e : l.inserts)
  {
    if(const auto r = effect(e); r.has_value() && s.inserts.size() < 12)
      s.inserts.insert(*r);
  }
  for(const auto &e : l.removes)
  {
    if(const auto r = effect(e); r.has_value() && s.removes.size() < 12)
      s.removes.insert(*r);
  }
  // pointers loaded from the objects of parameters that are returned
  if(const goto_functiont *body = body_of(function))
  {
    for(const auto &t : body->body.instructions)
    {
      if(!t.is_set_return_value() || t.return_value().type().id() != ID_pointer)
        continue;
      for(const auto &v : eval(function, l, t.return_value()))
      {
        if(
          v.kind == valuet::kindt::LOAD && v.location.root.has_value() &&
          !v.location.global && !v.location.key.empty() &&
          v.location.key.rfind("local:", 0) != 0 && s.returned_loads.size() < 4)
        {
          s.returned_loads.insert({v.location.key, *v.location.root});
        }
      }
    }
  }
  for(std::size_t i = 0; i < l.fresh.size(); ++i)
  {
    for(const auto &f : l.fresh_fates[i])
    {
      if(f.kind == perf_memory_fatet::kindt::RETURN)
      {
        if(s.fresh_sites.size() >= 4)
          break;
        if(l.fresh[i].allocation)
        {
          s.fresh_sites.push_back(where(function, l.fresh[i].at));
          if(s.fresh_tag.empty())
          {
            const exprt &lhs = l.fresh[i].at->is_function_call()
                                 ? l.fresh[i].at->call_lhs()
                                 : l.fresh[i].at->assign_lhs();
            std::optional<irep_idt> tag = pointee_tag(lhs.type());
            if(!tag.has_value() && l.fresh[i].at->is_function_call())
            {
              for(const auto &a : l.fresh[i].at->call_arguments())
              {
                bool array = false;
                std::optional<exprt> count;
                if((tag = sizeof_tag(a, array, count)).has_value())
                  break;
              }
            }
            if(tag.has_value())
              s.fresh_tag = tag_name(*tag);
          }
        }
        else if(
          const auto *c =
            summary_of(perf_callee_name(l.fresh[i].at->call_function())))
        {
          for(const auto &x : c->fresh_sites)
          {
            if(s.fresh_sites.size() < 4)
              s.fresh_sites.push_back(x);
          }
          if(s.fresh_tag.empty())
            s.fresh_tag = c->fresh_tag;
        }
        break;
      }
      if(
        f.kind == perf_memory_fatet::kindt::STORE && f.location.key.empty() &&
        f.location.root.has_value())
      {
        s.fresh_out.insert(*f.location.root);
      }
    }
  }
  return s;
}

void perf_memory_analysist::compute_summaries()
{
  const auto &functions = goto_model.goto_functions.function_map;
  std::vector<irep_idt> work;
  std::set<irep_idt> queued;
  for(const auto &f : functions)
  {
    if(f.second.body_available())
    {
      work.push_back(f.first);
      queued.insert(f.first);
    }
  }
  // callees first: reverse the order in which callers are listed
  std::reverse(work.begin(), work.end());
  std::size_t analyses = 0;
  const std::size_t limit = 6 * work.size() + 16;
  while(!work.empty() && analyses < limit)
  {
    const irep_idt f = work.back();
    work.pop_back();
    queued.erase(f);
    ++analyses;
    local_factst l = analyse(f);
    perf_memory_summaryt s = summarise(f, l);
    facts[f] = std::move(l);
    auto &old = summaries[f];
    if(old == s)
      continue;
    old = std::move(s);
    const auto c = callers.find(f);
    if(c == callers.end())
      continue;
    for(const auto &site : c->second)
    {
      if(queued.insert(site.caller).second)
        work.insert(work.begin(), site.caller);
    }
  }
  // the facts with the final summaries
  for(const auto &f : queued)
    facts[f] = analyse(f);
  log.statistics() << "perf-findings: memory facts: " << analyses
                   << " function analyses for " << functions.size()
                   << " functions" << messaget::eom;
}

// Frequency

const std::vector<range_loopt> &
perf_memory_analysist::loops(const irep_idt &function)
{
  auto entry = loops_cache.find(function);
  if(entry != loops_cache.end())
    return entry->second;
  std::vector<range_loopt> result;
  if(const goto_functiont *body = body_of(function))
  {
    const auto &instructions = body->body.instructions;
    for(auto t = instructions.begin(); t != instructions.end(); ++t)
    {
      if(
        !t->is_backwards_goto() || simplify_expr(t->condition(), ns).is_false())
      {
        continue;
      }
      range_loopt l;
      l.header = t->get_target();
      l.latch = t;
      l.first = l.header->location_number;
      l.last = t->location_number;
      result.push_back(l);
    }
    // the calls that wait for events
    std::vector<unsigned> waits;
    for(const auto &i : instructions)
    {
      if(
        i.is_function_call() &&
        perf_aspace_is_event_wait(perf_callee_name(i.call_function())))
      {
        waits.push_back(i.location_number);
      }
    }
    for(auto &l : result)
    {
      for(const auto w : waits)
        l.event |= w >= l.first && w <= l.last;
    }
    std::sort(
      result.begin(),
      result.end(),
      [](const range_loopt &a, const range_loopt &b)
      {
        return std::make_pair(a.last - a.first, a.first) <
               std::make_pair(b.last - b.first, b.first);
      });
  }
  return loops_cache.emplace(function, std::move(result)).first->second;
}

const range_loopt *
perf_memory_analysist::loop_at(const irep_idt &function, targett header)
{
  for(const auto &l : loops(function))
  {
    if(l.header == header)
      return &l;
  }
  return nullptr;
}

std::vector<targett>
perf_memory_analysist::loops_of(const irep_idt &function, targett t)
{
  std::vector<targett> result;
  for(const auto &l : loops(function))
  {
    if(
      l.contains(t) &&
      std::find(result.begin(), result.end(), l.header) == result.end())
    {
      result.push_back(l.header);
    }
  }
  return result;
}

bool perf_memory_analysist::event_loop(const irep_idt &function, targett header)
{
  for(const auto &l : loops(function))
  {
    if(l.header == header && l.event)
      return true;
  }
  return false;
}

bool perf_memory_analysist::is_request_root(const irep_idt &function) const
{
  if(init_only.count(function) != 0)
    return false;
  if(is_request_handler_name(function))
    return true;
  const auto use = address_uses.find(function);
  if(use == address_uses.end())
    return false;
  for(const auto &r : use->second.registrars)
  {
    if(request_registrar(function, perf_aspace_display_name(r)))
      return true;
  }
  for(const auto &m : use->second.members)
  {
    if(is_handler_member(m))
      return true;
  }
  return false;
}

/// \return the struct names that the parameters of the function \p symbol
///   point to
static std::set<std::string> pointee_names(
  const symbolt *symbol,
  const std::function<std::string(const irep_idt &)> &name_of)
{
  std::set<std::string> result;
  if(symbol == nullptr || symbol->type.id() != ID_code)
    return result;
  for(const auto &p : to_code_type(symbol->type).parameters())
  {
    if(const auto tag = pointee_tag(p.type()))
      result.insert(name_of(*tag));
  }
  return result;
}

bool perf_memory_analysist::request_registrar(
  const irep_idt &function,
  const std::string &registrar) const
{
  if(!is_event_registrar(registrar))
    return false;
  if(
    registrar.rfind("ap_hook_", 0) != 0 || is_httpd_request_hook(registrar) ||
    is_httpd_connection_hook(registrar))
  {
    return true;
  }
  // another httpd hook (of a module): per request or connection if its
  // function gets a request or a connection
  const auto names = pointee_names(
    lookup(function), [this](const irep_idt &t) { return tag_name(t); });
  return names.count("request_rec") != 0 || names.count("conn_rec") != 0;
}

bool perf_memory_analysist::setup_hook(
  const irep_idt &function,
  const std::string &registrar) const
{
  if(
    registrar.rfind("ap_hook_", 0) != 0 || is_httpd_request_hook(registrar) ||
    is_httpd_connection_hook(registrar))
  {
    return false;
  }
  const auto names = pointee_names(
    lookup(function), [this](const irep_idt &t) { return tag_name(t); });
  return names.count("server_rec") != 0 && names.count("request_rec") == 0 &&
         names.count("conn_rec") == 0;
}

bool perf_memory_analysist::setup_member_callback(
  const irep_idt &function) const
{
  const auto use = address_uses.find(function);
  if(
    use == address_uses.end() || use->second.members.empty() ||
    !use->second.registrars.empty() || use->second.other ||
    use->second.thread_start)
  {
    return false;
  }
  // GLib's GSourceFuncs.prepare runs on every iteration of a main loop
  const auto names = pointee_names(
    lookup(function), [this](const irep_idt &t) { return tag_name(t); });
  if(names.count("_GSource") != 0 || names.count("GSource") != 0)
    return false;
  return std::all_of(
    use->second.members.begin(),
    use->second.members.end(),
    [](const std::string &m)
    {
      const auto dot = m.rfind('.');
      const std::string member =
        dot == std::string::npos ? m : m.substr(dot + 1);
      for(const auto &w : perf_aspace_name_words(member))
      {
        if(w == "prepare" || w == "compile" || w == "init" || w == "setup")
          return true;
      }
      return false;
    });
}

/// \return loop evidence for a call or site \p at in the loops \p inner
///   (innermost first) of \p function: an event loop if one of them waits
///   for events
static evidence_entryt loop_evidence(
  const irep_idt &function,
  const std::vector<targett> &inner,
  bool event,
  bool setup)
{
  evidence_entryt e;
  e.evidence.kind =
    event ? perf_instance_kindt::EVENT_LOOP : perf_instance_kindt::LOOP;
  e.evidence.function = function;
  e.evidence.setup = setup;
  e.evidence.text =
    std::string{event ? "in the event loop of " : "in the loop of "} +
    perf_aspace_display_name(function) + " at " +
    perf_aspace_location_text(inner.front()->source_location());
  if(setup)
    e.evidence.text += " (set-up)";
  e.header = inner.front();
  return e;
}

std::vector<evidence_entryt> perf_memory_analysist::evidence_of(
  const irep_idt &function,
  targett site,
  bool &one_off)
{
  // a site in a loop of its function: that loop first, then the function's
  // evidence
  const auto inner = loops_of(function, site);
  const auto &own = function_evidence(function, one_off);
  if(inner.empty())
    return own;
  bool event = false;
  for(const auto &h : inner)
    event |= event_loop(function, h);
  const bool setup = configuration_only.count(function) != 0 && !event;
  std::vector<evidence_entryt> result;
  for(const auto &x : own)
  {
    if(!x.evidence.setup)
      result.push_back(x);
  }
  result.insert(
    setup ? result.end() : result.begin(),
    loop_evidence(function, inner, event, setup));
  for(const auto &x : own)
  {
    if(x.evidence.setup)
      result.push_back(x);
  }
  if(result.size() > 4)
    result.resize(4);
  return result;
}

const std::vector<evidence_entryt> &perf_memory_analysist::function_evidence(
  const irep_idt &function,
  bool &one_off)
{
  const auto cached = evidence_cache.find(function);
  if(cached != evidence_cache.end())
  {
    one_off = one_off_cache[function];
    return cached->second;
  }
  std::vector<evidence_entryt> result;
  bool setup_only = init_only.count(function) != 0 || function == "main";
  if(!library && reachable.count(function) == 0)
    setup_only = false;
  struct nodet
  {
    irep_idt function;
    std::size_t depth;
  };
  std::vector<nodet> queue{{function, 0}};
  std::set<irep_idt> seen{function};
  bool skipped_setup = false;
  bool other_caller = false;
  for(std::size_t next = 0; next < queue.size() && next < 400; ++next)
  {
    const nodet node = queue[next];
    if(init_only.count(node.function) != 0)
    {
      skipped_setup = true;
      continue;
    }
    if(!library && reachable.count(node.function) == 0 && node.depth > 0)
      continue;
    // entry evidence
    const auto use = address_uses.find(node.function);
    if(is_request_root(node.function))
    {
      evidence_entryt e;
      e.evidence.kind = perf_instance_kindt::PER_REQUEST;
      e.evidence.depth = node.depth;
      e.evidence.function = node.function;
      std::string as;
      if(use != address_uses.end())
      {
        for(const auto &r : use->second.registrars)
        {
          if(request_registrar(node.function, perf_aspace_display_name(r)))
          {
            as = "passed to " + perf_aspace_display_name(r);
            e.evidence.registrar = perf_aspace_display_name(r);
            break;
          }
        }
        if(as.empty())
        {
          for(const auto &m : use->second.members)
          {
            if(is_handler_member(m))
            {
              as = "stored in " + m;
              break;
            }
          }
        }
      }
      if(as.empty())
        as = "a request handler by its name";
      e.evidence.text = "request root " +
                        perf_aspace_display_name(node.function) + " (" + as +
                        ")";
      result.push_back(e);
    }
    else if(
      use != address_uses.end() && !only_in_tables(node.function) &&
      (!use->second.members.empty() || !use->second.registrars.empty() ||
       use->second.other))
    {
      evidence_entryt e;
      e.evidence.kind = perf_instance_kindt::CALLBACK;
      e.evidence.depth = node.depth;
      e.evidence.function = node.function;
      std::string as;
      if(!use->second.members.empty())
        as = "stored in " + *use->second.members.begin();
      else if(!use->second.registrars.empty())
        as = "passed to " +
             perf_aspace_display_name(*use->second.registrars.begin());
      else
        as = "address taken";
      e.evidence.text =
        "callback " + perf_aspace_display_name(node.function) + " (" + as + ")";
      result.push_back(e);
    }
    if(is_exported(node.function))
    {
      evidence_entryt e;
      const auto clients =
        client_loops.find(perf_aspace_display_name(node.function));
      e.evidence.kind = clients != client_loops.end()
                          ? perf_instance_kindt::CLIENT_LOOP
                          : perf_instance_kindt::EXPORTED;
      e.evidence.depth = node.depth;
      e.evidence.function = node.function;
      e.evidence.text = "exported " + perf_aspace_display_name(node.function);
      if(clients != client_loops.end())
      {
        e.evidence.clients = clients->second.size();
        e.evidence.text += " (called in a loop by " +
                           std::to_string(clients->second.size()) +
                           " client packages)";
      }
      result.push_back(e);
    }
    if(node.depth >= 6)
      continue;
    const auto sites = callers.find(node.function);
    if(sites == callers.end())
      continue;
    for(const auto &s : sites->second)
    {
      if(!library && reachable.count(s.caller) == 0)
        continue;
      const auto l = loops_of(s.caller, s.call);
      const bool setup = configuration_only.count(s.caller) != 0;
      bool event = false;
      for(const auto &h : l)
        event |= event_loop(s.caller, h);
      if(!l.empty())
      {
        evidence_entryt e = loop_evidence(s.caller, l, event, setup && !event);
        e.evidence.depth = node.depth + 1;
        result.push_back(e);
      }
      if(init_only.count(s.caller) != 0 || (s.caller == "main" && l.empty()))
      {
        skipped_setup = true;
        continue;
      }
      other_caller = true;
      if(seen.insert(s.caller).second)
        queue.push_back({s.caller, node.depth + 1});
    }
    if(result.size() >= 24)
      break;
  }
  std::stable_sort(
    result.begin(),
    result.end(),
    [](const evidence_entryt &a, const evidence_entryt &b)
    {
      return std::make_tuple(
               a.evidence.setup,
               -static_cast<int>(a.evidence.kind),
               a.evidence.depth) <
             std::make_tuple(
               b.evidence.setup,
               -static_cast<int>(b.evidence.kind),
               b.evidence.depth);
    });
  // one per kind and function
  std::vector<evidence_entryt> kept;
  std::set<std::pair<int, irep_idt>> kinds;
  for(auto &e : result)
  {
    if(kept.size() >= 4)
      break;
    if(kinds.insert({static_cast<int>(e.evidence.kind), e.evidence.function})
         .second)
    {
      kept.push_back(std::move(e));
    }
  }
  bool any = false;
  for(const auto &e : kept)
    any |= !e.evidence.setup;
  one_off = !any && (setup_only || (skipped_setup && !other_caller));
  one_off_cache[function] = one_off;
  return evidence_cache.emplace(function, std::move(kept)).first->second;
}

void perf_memory_analysist::trip_count(
  const irep_idt &function,
  evidence_entryt &e)
{
  // (make_sites calls this only with loop_bounds; compute_trip_count, for
  // the candidates of a detector, also without)
  if(!e.header.has_value())
    return;
  const auto id = std::make_pair(function, (*e.header)->location_number);
  const auto known = trip_cache.find(id);
  if(known != trip_cache.end())
  {
    e.evidence.trip = known->second.first;
    e.evidence.trip_text = known->second.second;
    return;
  }
  const goto_functiont *body = body_of(function);
  if(body == nullptr || !perf_analysed(*body))
    return;
  if(trip_seconds >= options.trip_count_seconds)
  {
    e.evidence.trip_text =
      "not computed (the time budget of the trip counts "
      "is used up)";
    return;
  }
  const auto start = std::chrono::steady_clock::now();
  if(gating == nullptr)
  {
    perf_gating_optionst o;
    o.exported_functions = exported;
    gating = std::make_unique<perf_gatingt>(
      goto_model, ns, o, log.get_message_handler());
  }
  // the contexts' alias analyses are large: at most a few are kept
  if(contexts.size() >= 8 && contexts.count(function) == 0)
  {
    contexts.clear();
    natural_loops.clear();
  }
  auto &context = contexts[function];
  if(context == nullptr)
  {
    context = std::make_unique<function_contextt>(
      function, *body, ns, no_summaries, no_type_facts);
    context->function_pointers = &function_pointers;
  }
  auto &natural = natural_loops[function];
  if(natural == nullptr)
  {
    natural = std::make_unique<natural_loopst>();
    (*natural)(body->body);
  }
  const auto found = natural->loop_map.find(*e.header);
  if(found == natural->loop_map.end())
    return;
  const natural_loopst::loopt &loop = found->second;
  loop_contextt lc;
  lc.header = *e.header;
  lc.loop = &loop;
  for(const auto &t : loop)
  {
    const exprt *lhs = t->is_assign()          ? &t->assign_lhs()
                       : t->is_function_call() ? &t->call_lhs()
                                               : nullptr;
    if(t->is_function_call())
      lc.calls.push_back(t);
    if(t->is_decl())
      lc.declared.insert(t->decl_symbol().identifier());
    if(lhs != nullptr && lhs->is_not_nil())
    {
      if(lhs->id() == ID_symbol)
        lc.assigned.insert(to_symbol_expr(*lhs).identifier());
      else
      {
        const exprt &root = perf_lhs_root(*lhs);
        if(root.id() == ID_symbol)
          lc.partially_assigned.insert(to_symbol_expr(root).identifier());
        lc.memory_writes.push_back(t);
      }
    }
    for(const auto &s : body->body.get_successors(t))
    {
      if(s == *e.header)
      {
        lc.latches.push_back(t);
        break;
      }
    }
  }
  perf_findingt finding;
  finding.finding_class = "memory";
  finding.work.kind = perf_workt::kindt::ITERATIONS;
  gating->gate(*context, lc, {}, finding);
  if(finding.size.has_value())
  {
    e.evidence.trip = finding.size->category;
    e.evidence.trip_text = finding.size->trip_count;
    const std::string &reason = finding.size->reason;
    if(
      !reason.empty() && reason.find(e.evidence.trip_text) == std::string::npos)
      e.evidence.trip_text += " (" + reason + ")";
  }
  trip_cache[id] = {
    e.evidence.trip.value_or(perf_size_categoryt::UNKNOWN),
    e.evidence.trip_text};
  trip_seconds +=
    std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
      .count();
  ++trip_counts;
}

// Removal guards, pools, allocators

/// Collect the names of the symbols and members that \p expr reads into
/// \p names, and the identifiers of its symbols into \p ids.
static void condition_names(
  const exprt &expr,
  std::vector<std::string> &names,
  std::vector<irep_idt> &ids)
{
  if(expr.id() == ID_symbol)
  {
    const irep_idt &id = to_symbol_expr(expr).get_identifier();
    ids.push_back(id);
    names.push_back(perf_aspace_display_name(id));
    const std::string &s = id2string(id);
    // the base name of a local (`f::1::now` -> `now`)
    const auto colon = s.rfind("::");
    if(colon != std::string::npos)
      names.push_back(s.substr(colon + 2));
    return;
  }
  if(expr.id() == ID_member)
    names.push_back(id2string(to_member_expr(expr).get_component_name()));
  for(const auto &op : expr.operands())
    condition_names(op, names, ids);
}

/// \return true if \p expr is a null pointer constant
static bool is_null_pointer(const exprt &expr)
{
  const exprt &e = skip_typecast(expr);
  return e.is_constant() && (e.is_zero() || e.get(ID_value) == ID_NULL);
}

perf_removal_guardt perf_memory_analysist::guard_of(
  const irep_idt &function,
  const local_factst &l,
  targett at) const
{
  const goto_functiont *body = body_of(function);
  if(body == nullptr)
    return perf_removal_guardt::NONE;
  perf_removal_guardt result = perf_removal_guardt::NONE;
  for(const auto &t : body->body.instructions)
  {
    if(t.location_number >= at->location_number)
      break;
    if(!t.is_goto() || t.condition().is_true())
      continue;
    bool skips = false;
    for(const auto &target : t.targets)
      skips |= target->location_number > at->location_number;
    if(!skips)
      continue;
    exprt c = t.condition();
    while(c.id() == ID_not)
      c = to_not_expr(c).op();
    // null tests of pointers do not decide anything about the container
    if(
      (c.id() == ID_equal || c.id() == ID_notequal) &&
      c.operands().size() == 2 &&
      ((c.operands()[0].type().id() == ID_pointer &&
        is_null_pointer(c.operands()[1])) ||
       (c.operands()[1].type().id() == ID_pointer &&
        is_null_pointer(c.operands()[0]))))
    {
      continue;
    }
    if(c.type().id() == ID_pointer)
      continue;
    std::vector<std::string> names;
    std::vector<irep_idt> ids;
    condition_names(c, names, ids);
    bool expiry = false;
    for(const auto &n : names)
      expiry |= is_expiry_name(n);
    if(expiry)
      return perf_removal_guardt::EXPIRY;
    perf_removal_guardt g = perf_removal_guardt::OTHER;
    if(
      (c.id() == ID_lt || c.id() == ID_le || c.id() == ID_gt ||
       c.id() == ID_ge) &&
      c.operands().size() == 2)
    {
      for(const auto &op : c.operands())
      {
        std::vector<std::string> n;
        std::vector<irep_idt> i;
        condition_names(op, n, i);
        bool counter = false;
        for(const auto &x : n)
          counter |= is_count_name(x);
        for(const auto &x : i)
          counter |= l.size_locals.count(x) != 0;
        if(counter)
          g = perf_removal_guardt::COUNT;
      }
    }
    if(static_cast<int>(g) > static_cast<int>(result))
      result = g;
  }
  return result;
}

/// \return a rank of \p c by lifetime: configuration (set-up) lowest, then
///   transient, request, connection, server, process
static int pool_rank(perf_pool_classt c)
{
  switch(c)
  {
  case perf_pool_classt::CONFIGURATION:
    return 0;
  case perf_pool_classt::TRANSIENT:
    return 1;
  case perf_pool_classt::REQUEST:
    return 2;
  case perf_pool_classt::CONNECTION:
    return 3;
  case perf_pool_classt::SERVER:
    return 4;
  case perf_pool_classt::PROCESS:
    return 5;
  case perf_pool_classt::UNKNOWN:
    return 6;
  }
  UNREACHABLE;
}

/// \return true if a pool or memory context can have the type \p type: a
///   pointer to void (talloc's TALLOC_CTX) or to a struct or union (APR's
///   and nginx's pools, talloc objects that are parents of others), not a
///   pointer to characters or numbers (a string or byte buffer)
static bool is_context_type(const typet &type)
{
  if(type.id() != ID_pointer)
    return false;
  const irep_idt &base = to_pointer_type(type).base_type().id();
  return base == ID_empty || base == ID_struct_tag || base == ID_union_tag ||
         base == ID_struct || base == ID_union;
}

bool perf_memory_analysist::saves_and_restores(
  const irep_idt &function,
  const std::string &key)
{
  const auto known = save_restore_cache.find({function, key});
  if(known != save_restore_cache.end())
    return known->second;
  const auto key_of = [this](const exprt &x)
  {
    const exprt &e = skip_typecast(x);
    if(
      e.id() != ID_member ||
      to_member_expr(e).compound().type().id() != ID_struct_tag)
    {
      return std::string{};
    }
    return tag_name(to_struct_tag_type(to_member_expr(e).compound().type())
                      .get_identifier()) +
           "." + id2string(to_member_expr(e).get_component_name());
  };
  bool result = false;
  if(const goto_functiont *body = body_of(function))
  {
    // the locals that save the member, then an assignment of one of them
    // back to the member
    std::set<irep_idt> saved;
    for(const auto &t : body->body.instructions)
    {
      if(
        t.is_assign() && is_local_symbol(skip_typecast(t.assign_lhs())) &&
        key_of(t.assign_rhs()) == key)
      {
        saved.insert(
          to_symbol_expr(skip_typecast(t.assign_lhs())).get_identifier());
      }
    }
    for(const auto &t : body->body.instructions)
    {
      if(!t.is_assign() || key_of(t.assign_lhs()) != key)
        continue;
      const exprt &rhs = skip_typecast(t.assign_rhs());
      result |= rhs.id() == ID_symbol &&
                saved.count(to_symbol_expr(rhs).get_identifier()) != 0;
    }
  }
  save_restore_cache[{function, key}] = result;
  return result;
}

perf_pool_classt perf_memory_analysist::pool_class(
  const irep_idt &function,
  const exprt &expr,
  std::size_t depth,
  std::string &text_out)
{
  const exprt &e = skip_typecast(expr);
  if(depth > 3)
    return perf_pool_classt::UNKNOWN;
  // the shortest-lived of several classes, ignoring unknown ones
  const auto shorter = [](
                         perf_pool_classt &best,
                         std::string &best_text,
                         perf_pool_classt c,
                         const std::string &t)
  {
    if(c == perf_pool_classt::UNKNOWN)
      return;
    if(best == perf_pool_classt::UNKNOWN || pool_rank(c) < pool_rank(best))
    {
      best = c;
      best_text = t;
    }
  };
  if(e.id() == ID_member)
  {
    const member_exprt &m = to_member_expr(e);
    std::string tag;
    if(m.compound().type().id() == ID_struct_tag)
      tag = tag_name(to_struct_tag_type(m.compound().type()).get_identifier());
    const std::string member = id2string(m.get_component_name());
    text_out = text(function, e) +
               (tag.empty() ? std::string{} : " (" + tag + "." + member + ")");
    // a data member (a string or byte buffer, `r->pszServerName`) used as
    // a talloc parent says nothing about a lifetime by its struct's name
    if(!is_context_type(e.type()))
      return perf_pool_classt::UNKNOWN;
    const perf_pool_classt c = pool_class_of_names(tag, member);
    if(c != perf_pool_classt::UNKNOWN)
      return c;
    const std::string key = tag + "." + member;
    // a member that the function sets for the call and restores (NDR's
    // NDR_PULL_SET_MEM_CTX with a _mem_save_* local): per call
    if(saves_and_restores(function, key))
    {
      text_out += ", set and restored in " + perf_aspace_display_name(function);
      return perf_pool_classt::TRANSIENT;
    }
    // what the member is assigned: in the function itself for a member of a
    // local struct that it assigns, else wherever members of the type are
    perf_pool_classt best = perf_pool_classt::UNKNOWN;
    std::string best_text;
    std::vector<std::pair<irep_idt, exprt>> own;
    if(
      is_local_symbol(skip_typecast(m.compound())) &&
      !parameter_index(
        function, to_symbol_expr(skip_typecast(m.compound())).get_identifier()))
    {
      if(const goto_functiont *body = body_of(function))
      {
        for(const auto &t : body->body.instructions)
        {
          if(t.is_assign() && skip_typecast(t.assign_lhs()) == e)
            own.emplace_back(function, t.assign_rhs());
        }
      }
    }
    const auto a = assignments.find(key);
    if(!own.empty() || a != assignments.end())
    {
      const auto list = own.empty() ? a->second : own;
      for(const auto &entry : list)
      {
        std::string t;
        const perf_pool_classt k =
          own.empty() && saves_and_restores(entry.first, key)
            ? perf_pool_classt::TRANSIENT
            : pool_class(entry.first, entry.second, depth + 1, t);
        if(k == perf_pool_classt::TRANSIENT && t.empty())
          t = "set and restored in " + perf_aspace_display_name(entry.first);
        shorter(best, best_text, k, t);
      }
    }
    if(best != perf_pool_classt::UNKNOWN)
      text_out += ", assigned " + best_text;
    return best;
  }
  if(e.id() != ID_symbol)
    return perf_pool_classt::UNKNOWN;
  const irep_idt &id = to_symbol_expr(e).get_identifier();
  const symbolt *s = lookup(id);
  if(s == nullptr)
    return perf_pool_classt::UNKNOWN;
  const std::string base = id2string(s->base_name);
  if(s->is_static_lifetime)
  {
    text_out = "global " + base;
    if(!is_context_type(s->type))
      return perf_pool_classt::UNKNOWN;
    const perf_pool_classt c = pool_class_of_names({}, base);
    return c == perf_pool_classt::UNKNOWN ? perf_pool_classt::PROCESS : c;
  }
  // a subpool created in the function
  if(const goto_functiont *body = body_of(function))
  {
    bool created = false;
    bool destroyed = false;
    std::optional<exprt> parent;
    const auto is_this = [&id](const exprt &x)
    {
      const exprt &y = skip_typecast(x);
      return y.id() == ID_symbol && to_symbol_expr(y).get_identifier() == id;
    };
    for(const auto &t : body->body.instructions)
    {
      if(!t.is_function_call())
        continue;
      const std::string name =
        perf_aspace_display_name(perf_callee_name(t.call_function()));
      const auto &arguments = t.call_arguments();
      if(arguments.empty())
        continue;
      const exprt &a0 = skip_typecast(arguments[0]);
      if(
        name.rfind("apr_pool_create", 0) == 0 && a0.id() == ID_address_of &&
        is_this(to_address_of_expr(a0).object()))
      {
        created = true;
        if(
          (name == "apr_pool_create" || name == "apr_pool_create_ex") &&
          arguments.size() > 1)
        {
          parent = arguments[1];
        }
      }
      else if(name == "ngx_create_pool" && is_this(t.call_lhs()))
        created = true;
      else if(
        (name == "apr_pool_destroy" || name == "apr_pool_clear" ||
         name == "ngx_destroy_pool" || name == "ngx_reset_pool") &&
        is_this(arguments[0]))
      {
        destroyed = true;
      }
    }
    if(created)
    {
      if(destroyed)
      {
        text_out = "subpool " + base + " (destroyed or cleared in " +
                   perf_aspace_display_name(function) + ")";
        return perf_pool_classt::TRANSIENT;
      }
      if(parent.has_value() && !is_null_pointer(*parent))
      {
        std::string t;
        const perf_pool_classt c = pool_class(function, *parent, depth + 1, t);
        text_out = "subpool " + base + " of " + t;
        return c;
      }
      text_out =
        "pool " + base + " created in " + perf_aspace_display_name(function);
      return perf_pool_classt::UNKNOWN;
    }
  }
  if(const auto p = parameter_index(function, id))
  {
    perf_pool_classt best = perf_pool_classt::UNKNOWN;
    std::string best_text;
    const auto c = callers.find(function);
    if(c != callers.end())
    {
      const auto sites = c->second;
      for(const auto &site : sites)
      {
        if(site.through_pointer || *p >= site.call->call_arguments().size())
          continue;
        std::string t;
        const perf_pool_classt k = pool_class(
          site.caller, site.call->call_arguments()[*p], depth + 1, t);
        shorter(
          best,
          best_text,
          k,
          t + " via " + perf_aspace_display_name(site.caller));
      }
    }
    text_out =
      best == perf_pool_classt::UNKNOWN
        ? "parameter " + base + " of " + perf_aspace_display_name(function)
        : best_text;
    return best;
  }
  // a local: its assignments
  perf_pool_classt best = perf_pool_classt::UNKNOWN;
  std::string best_text;
  const auto defs = definitions_of(function, id);
  for(const auto &d : defs)
  {
    if(!d->is_assign())
      continue;
    std::string t;
    const perf_pool_classt k =
      pool_class(function, d->assign_rhs(), depth + 1, t);
    shorter(best, best_text, k, t);
  }
  text_out = best == perf_pool_classt::UNKNOWN ? base : best_text;
  return best;
}

bool perf_memory_analysist::null_tested(
  const irep_idt &function,
  const local_factst &l,
  targett at,
  const std::string &key,
  const exprt *store)
{
  const goto_functiont *body = body_of(function);
  if(body == nullptr || key.empty())
    return false;
  // the store into an array element `o->m[i]`: its index and array
  const exprt *element =
    store != nullptr && skip_typecast(*store).id() == ID_index
      ? &skip_typecast(*store)
      : nullptr;
  // a test of x stands for the member or global tested
  const auto tests = [&](const exprt &x)
  {
    if(element != nullptr)
    {
      // the same element, or the same element of a sibling array of the
      // same object (`if(o->n[i] == NULL) o->m[i] = alloc(...)`): one
      // allocation per index value
      if(x.id() != ID_index)
        return false;
      const index_exprt &a = to_index_expr(*element);
      const index_exprt &b = to_index_expr(x);
      if(skip_typecast(a.index()) != skip_typecast(b.index()))
        return false;
      if(skip_typecast(a.array()) == skip_typecast(b.array()))
        return true;
      const exprt &aa = skip_typecast(a.array());
      const exprt &ba = skip_typecast(b.array());
      return aa.id() == ID_member && ba.id() == ID_member &&
             skip_typecast(to_member_expr(aa).compound()) ==
               skip_typecast(to_member_expr(ba).compound());
    }
    if(location_of(function, l, x).key == key)
      return true;
    // a local that holds the member (`ctx = f->ctx; ... if(!ctx) f->ctx =
    // ctx = alloc(...)`): its definitions are loads of the member or
    // fresh values
    if(
      !is_local_symbol(x) ||
      parameter_index(function, to_symbol_expr(x).get_identifier()))
      return false;
    bool load = false;
    for(const auto &d :
        definitions_of(function, to_symbol_expr(x).get_identifier()))
    {
      if(d->is_function_call())
      {
        if(l.fresh_at.count(d->location_number) == 0)
          return false;
        continue;
      }
      if(!d->is_assign())
        return false;
      const exprt &rhs = skip_typecast(d->assign_rhs());
      if(
        (rhs.id() == ID_member || rhs.id() == ID_symbol ||
         rhs.id() == ID_dereference) &&
        location_of(function, l, rhs).key == key)
      {
        load = true;
        continue;
      }
      const auto values = eval(function, l, rhs);
      if(
        values.empty() ||
        std::any_of(
          values.begin(),
          values.end(),
          [](const valuet &v) { return v.kind != valuet::kindt::FRESH; }))
      {
        return false;
      }
    }
    return load;
  };
  for(const auto &t : body->body.instructions)
  {
    if(t.location_number >= at->location_number)
      break;
    if(!t.is_goto() || t.condition().is_true())
      continue;
    exprt c = t.condition();
    while(c.id() == ID_not)
      c = to_not_expr(c).op();
    if(
      (c.id() != ID_equal && c.id() != ID_notequal) || c.operands().size() != 2)
    {
      continue;
    }
    for(std::size_t i = 0; i < 2; ++i)
    {
      const exprt &x = skip_typecast(c.operands()[i]);
      if(
        x.type().id() == ID_pointer && is_null_pointer(c.operands()[1 - i]) &&
        tests(x))
      {
        return true;
      }
    }
  }
  return false;
}

bool perf_memory_analysist::constant_value(
  const irep_idt &function,
  const exprt &expr,
  std::size_t depth)
{
  const exprt &e = skip_typecast(expr);
  if(e.is_constant() || e.id() == ID_string_constant)
    return true;
  if(e.id() == ID_address_of)
  {
    const exprt &o = skip_typecast(to_address_of_expr(e).object());
    if(o.id() == ID_string_constant)
      return true;
    if(
      o.id() == ID_index &&
      skip_typecast(to_index_expr(o).array()).id() == ID_string_constant)
    {
      return true;
    }
    return false;
  }
  if(e.id() != ID_symbol || depth > 3)
    return false;
  const irep_idt &id = to_symbol_expr(e).get_identifier();
  const symbolt *s = lookup(id);
  if(s == nullptr || s->is_static_lifetime || parameter_index(function, id))
    return false;
  const auto defs = definitions_of(function, id);
  if(defs.empty())
    return false;
  for(const auto &d : defs)
  {
    if(!d->is_assign() || !constant_value(function, d->assign_rhs(), depth + 1))
      return false;
  }
  return true;
}

perf_instance_kindt perf_memory_analysist::removal_entry(
  const irep_idt &function,
  std::size_t root,
  std::string &text_out,
  const std::string &node)
{
  const auto c = callers.find(function);
  if(c == callers.end())
    return perf_instance_kindt::NONE;
  // the parameter points to a node of the container: a caller that frees
  // it frees the element it unlinked (rsyslog's `unlinkSess(pSess)`, then
  // `destructSess(pSess)`), which happens as often as that caller runs
  bool element = false;
  const symbolt *symbol = lookup(function);
  if(!node.empty() && symbol != nullptr)
  {
    if(symbol->type.id() == ID_code)
    {
      const auto &parameters = to_code_type(symbol->type).parameters();
      if(root < parameters.size())
      {
        const auto tag = pointee_tag(parameters[root].type());
        element = tag.has_value() && tag_name(*tag) == node;
      }
    }
  }
  perf_instance_kindt best = perf_instance_kindt::NONE;
  std::string freed_by;
  bool other = false;
  const auto sites = c->second;
  for(const auto &site : sites)
  {
    const auto &arguments = site.call->call_arguments();
    if(root >= arguments.size())
      continue;
    const auto f = facts.find(site.caller);
    bool frees = false;
    if(f != facts.end() && !element)
    {
      for(const auto &v : eval(site.caller, f->second, arguments[root]))
      {
        if(v.kind == valuet::kindt::PARAMETER)
        {
          const auto s = summaries.find(site.caller);
          if(s == summaries.end())
            continue;
          const auto p = s->second.parameter_fates.find(v.index);
          if(p == s->second.parameter_fates.end())
            continue;
          for(const auto &fate : p->second)
            frees |= fate.kind == perf_memory_fatet::kindt::FREE;
        }
        else if(
          v.kind == valuet::kindt::FRESH &&
          v.index < f->second.fresh_fates.size())
        {
          for(const auto &fate : f->second.fresh_fates[v.index])
            frees |= fate.kind == perf_memory_fatet::kindt::FREE;
        }
      }
    }
    if(frees)
    {
      if(freed_by.empty())
        freed_by = perf_aspace_display_name(site.caller);
      continue;
    }
    other = true;
    perf_instance_kindt kind = perf_instance_kindt::NONE;
    std::string t;
    const auto inner = loops_of(site.caller, site.call);
    bool event = false;
    for(const auto &h : inner)
      event |= event_loop(site.caller, h);
    const bool setup = configuration_only.count(site.caller) != 0 && !event;
    if(!inner.empty() && !setup)
    {
      kind =
        event ? perf_instance_kindt::EVENT_LOOP : perf_instance_kindt::LOOP;
      t = loop_evidence(site.caller, inner, event, false).evidence.text;
    }
    bool one_off = false;
    const auto &own = function_evidence(site.caller, one_off);
    for(const auto &x : own)
    {
      if(x.evidence.setup)
        continue;
      if(static_cast<int>(x.evidence.kind) > static_cast<int>(kind))
      {
        kind = x.evidence.kind;
        t = x.evidence.text;
      }
      break;
    }
    if(kind == perf_instance_kindt::NONE && one_off)
      kind = perf_instance_kindt::ONE_OFF;
    if(text_out.empty() || static_cast<int>(kind) > static_cast<int>(best))
    {
      best = kind;
      text_out = (t.empty() ? as_string(kind) : t) + ", called by " +
                 perf_aspace_display_name(site.caller);
    }
  }
  if(!other && !freed_by.empty())
  {
    text_out = "only where the owner is freed (" + freed_by + ")";
    return perf_instance_kindt::ONE_OFF;
  }
  return best;
}

perf_instance_kindt perf_memory_analysist::registration_frequency(
  const irep_idt &function,
  std::string &text_out)
{
  const auto r = cleanup_registrations.find(function);
  if(r == cleanup_registrations.end())
    return perf_instance_kindt::NONE;
  perf_instance_kindt best = perf_instance_kindt::NONE;
  const auto sites = r->second;
  for(const auto &site : sites)
  {
    bool one_off = false;
    const auto evidence = evidence_of(site.caller, site.call, one_off);
    perf_instance_kindt kind = perf_instance_kindt::NONE;
    if(!evidence.empty() && !evidence.front().evidence.setup)
      kind = evidence.front().evidence.kind;
    else if(one_off)
      kind = perf_instance_kindt::ONE_OFF;
    if(text_out.empty() || static_cast<int>(kind) > static_cast<int>(best))
    {
      best = kind;
      std::string pool;
      const auto &arguments = site.call->call_arguments();
      if(
        perf_aspace_display_name(site.callee).rfind("apr_pool_cleanup", 0) ==
          0 &&
        !arguments.empty())
      {
        std::string t;
        const perf_pool_classt c = pool_class(site.caller, arguments[0], 0, t);
        pool = ", on the " + as_string(c) + " pool " + t;
      }
      text_out = "registered with " + perf_aspace_display_name(site.callee) +
                 " in " + where(site.caller, site.call) + " (" +
                 as_string(kind) + pool + ")";
    }
  }
  return best;
}

void perf_memory_analysist::make_allocators()
{
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!f.second.body_available())
      continue;
    const auto &instructions = f.second.body.instructions;
    for(auto t = instructions.begin(); t != instructions.end(); ++t)
    {
      if(!t->is_function_call())
        continue;
      const std::string name =
        perf_aspace_display_name(perf_callee_name(t->call_function()));
      if(name != "apr_allocator_create" || t->call_arguments().empty())
        continue;
      const exprt &a0 = skip_typecast(t->call_arguments()[0]);
      if(a0.id() != ID_address_of)
        continue;
      const exprt &object = skip_typecast(to_address_of_expr(a0).object());
      const auto same = [&object](const exprt &x)
      { return skip_typecast(x) == object; };
      perf_allocator_objectt a;
      a.id = allocators.size();
      a.function = f.first;
      a.at = t;
      a.location = perf_aspace_location_text(t->source_location());
      bool one_off = false;
      for(const auto &e : evidence_of(f.first, t, one_off))
        a.evidence.push_back(e.evidence);
      a.one_off = one_off;
      a.limit_source = "unlimited";
      a.limit_text =
        "no apr_allocator_max_free_set in " +
        perf_aspace_display_name(f.first) +
        ": APR's default APR_ALLOCATOR_MAX_FREE_UNLIMITED keeps every freed "
        "block";
      for(const auto &u : instructions)
      {
        if(!u.is_function_call())
          continue;
        const std::string n =
          perf_aspace_display_name(perf_callee_name(u.call_function()));
        const auto &arguments = u.call_arguments();
        if(
          n == "apr_allocator_max_free_set" && arguments.size() == 2 &&
          same(arguments[0]))
        {
          const exprt v = skip_typecast(simplify_expr(arguments[1], ns));
          const auto rounded = [](const mp_integer &x)
          { return (x + 4095) / 4096 * 4096; };
          if(v.is_constant())
          {
            const auto c = numeric_cast<mp_integer>(to_constant_expr(v));
            if(c.has_value() && *c == 0)
            {
              a.limit_source = "unlimited";
              a.limit_text = "apr_allocator_max_free_set(..., 0): unlimited";
            }
            else if(c.has_value())
            {
              a.limit_source = "constant";
              a.limit = rounded(*c);
              a.limit_text =
                "apr_allocator_max_free_set(..., " + integer2string(*c) + ")";
            }
            continue;
          }
          std::string key;
          std::string vtext = text(f.first, v);
          if(v.id() == ID_symbol)
          {
            const symbolt *g = lookup(to_symbol_expr(v).get_identifier());
            if(g != nullptr && g->is_static_lifetime)
            {
              key = "global:" + id2string(g->name);
              if(g->value.is_constant())
              {
                const auto c =
                  numeric_cast<mp_integer>(to_constant_expr(g->value));
                if(c.has_value() && *c != 0)
                  a.limit = rounded(*c);
              }
            }
          }
          else if(
            v.id() == ID_member &&
            to_member_expr(v).compound().type().id() == ID_struct_tag)
          {
            key =
              tag_name(to_struct_tag_type(to_member_expr(v).compound().type())
                         .get_identifier()) +
              "." + id2string(to_member_expr(v).get_component_name());
          }
          a.limit_source = "unknown";
          a.limit_text = "apr_allocator_max_free_set(..., " + vtext + ")";
          const auto as = assignments.find(key);
          if(!key.empty() && as != assignments.end())
          {
            std::string set_up, configured;
            for(const auto &entry : as->second)
            {
              // the zero of a static initialisation, if others assign it
              if(entry.first == INITIALIZE_FUNCTION && as->second.size() > 1)
              {
                continue;
              }
              const exprt rhs = skip_typecast(simplify_expr(entry.second, ns));
              const auto c = rhs.is_constant()
                               ? numeric_cast<mp_integer>(to_constant_expr(rhs))
                               : std::optional<mp_integer>{};
              if(c.has_value())
              {
                if(*c != 0 && (!a.limit.has_value() || rounded(*c) > *a.limit))
                  a.limit = rounded(*c);
                set_up += (set_up.empty() ? "" : ", ") + integer2string(*c) +
                          " in " + perf_aspace_display_name(entry.first);
              }
              else
              {
                configured += (configured.empty() ? "" : ", ") +
                              perf_aspace_display_name(entry.first);
              }
            }
            a.limit_source = "configured";
            if(!set_up.empty())
              a.limit_text += "; " + vtext + " = " + set_up;
            if(!configured.empty())
              a.limit_text += "; set from the configuration in " + configured;
          }
          else if(!key.empty() && !a.limit.has_value())
          {
            a.limit_source = "configured";
            a.limit_text += "; " + vtext + " is not assigned in this model";
          }
        }
        else if(
          (n == "apr_pool_create_ex" && arguments.size() == 4 &&
           same(arguments[3])) ||
          ((n == "apr_pool_create_unmanaged_ex" ||
            n == "apr_pool_create_core_ex") &&
           arguments.size() == 3 && same(arguments[2])))
        {
          const exprt &p = skip_typecast(arguments[0]);
          if(p.id() == ID_address_of && a.pools.size() < 4)
            a.pools.push_back(text(f.first, to_address_of_expr(p).object()));
        }
      }
      allocators.push_back(std::move(a));
    }
  }
}

void perf_memory_analysist::compute_long_running()
{
  for(const auto &use : address_uses)
  {
    for(const auto &r : use.second.registrars)
    {
      if(is_event_registrar(perf_aspace_display_name(r)))
      {
        long_running = true;
        return;
      }
    }
  }
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!f.second.body_available())
      continue;
    const auto &instructions = f.second.body.instructions;
    for(auto t = instructions.begin(); t != instructions.end(); ++t)
    {
      if(
        t->is_function_call() &&
        perf_aspace_is_event_wait(perf_callee_name(t->call_function())) &&
        !loops_of(f.first, t).empty())
      {
        long_running = true;
        return;
      }
    }
  }
}

// Allocation sites

std::string perf_memory_analysist::root_text(
  const irep_idt &function,
  const locationt &location,
  std::size_t depth,
  bool &global,
  bool &long_lived) const
{
  if(location.global)
  {
    global = true;
    return "global";
  }
  if(location.owner.has_value())
    return "object of a fresh allocation in " +
           perf_aspace_display_name(function);
  if(location.root.has_value())
  {
    if(is_request_root(function))
    {
      long_lived = true;
      return "parameter " + std::to_string(*location.root) +
             " of request root " + perf_aspace_display_name(function);
    }
    // the parameter's object at the callers
    if(depth < 4)
    {
      const auto c = callers.find(function);
      if(c != callers.end())
      {
        std::string best;
        for(const auto &s : c->second)
        {
          if(
            s.through_pointer ||
            *location.root >= s.call->call_arguments().size())
            continue;
          const auto f = facts.find(s.caller);
          if(f == facts.end())
            continue;
          const locationt up = deref_location(
            eval(s.caller, f->second, s.call->call_arguments()[*location.root]),
            {});
          bool g = false, ll = false;
          const std::string t = root_text(s.caller, up, depth + 1, g, ll);
          if(g || ll)
          {
            global |= g;
            long_lived |= ll;
            return t + " (via " + perf_aspace_display_name(s.caller) + ")";
          }
          if(best.empty())
            best = t;
        }
        if(!best.empty() && depth > 0)
          return best;
      }
    }
    return "parameter " + std::to_string(*location.root) + " of " +
           perf_aspace_display_name(function);
  }
  return "local";
}

void perf_memory_analysist::collect_fates(
  const irep_idt &function,
  const std::vector<fatet> &fates,
  std::size_t depth,
  const std::string &via,
  std::set<std::pair<irep_idt, std::size_t>> &seen,
  perf_allocation_sitet &site)
{
  for(const auto &f : fates)
  {
    // returned, or stored through an out-parameter
    std::optional<std::size_t> out;
    if(
      f.kind == perf_memory_fatet::kindt::STORE && f.location.key.empty() &&
      f.location.root.has_value() && !f.location.global)
    {
      out = f.location.root;
    }
    if(f.kind == perf_memory_fatet::kindt::RETURN || out.has_value())
    {
      // returned (recorded), then the callers' use of the result
      if(site.stores.size() < 16)
      {
        perf_storet r;
        r.kind = perf_memory_fatet::kindt::RETURN;
        r.where = where(function, f.at);
        r.via = via;
        if(out.has_value())
          r.root = "out-parameter " + std::to_string(*out);
        const bool known = std::any_of(
          site.stores.begin(),
          site.stores.end(),
          [&r](const perf_storet &x) {
            return x.kind == r.kind && x.where == r.where && x.root == r.root;
          });
        if(!known)
          site.stores.push_back(r);
      }
      const auto c = callers.find(function);
      if(depth < 4 && site.in_wrapper.empty() && c != callers.end())
      {
        for(const auto &s : c->second)
        {
          const auto facts_of = facts.find(s.caller);
          if(facts_of == facts.end())
            continue;
          const local_factst &l = facts_of->second;
          for(std::size_t i = 0; i < l.fresh.size(); ++i)
          {
            if(l.fresh[i].at != s.call || l.fresh[i].out != out)
              continue;
            if(!seen.insert({s.caller, i}).second)
              continue;
            collect_fates(
              s.caller,
              l.fresh_fates[i],
              depth + 1,
              (via.empty() ? std::string{} : via + ", ") + "returned to " +
                perf_aspace_display_name(s.caller),
              seen,
              site);
          }
        }
      }
      continue;
    }
    if(site.stores.size() >= 16)
      return;
    perf_storet s;
    s.kind = f.kind;
    s.where = where(function, f.at);
    s.via = via;
    if(!f.via.empty())
    {
      s.via = (s.via.empty() ? std::string{} : s.via + ", ") + "in " + f.via +
              (f.origin.empty() ? std::string{} : " (" + f.origin + ")");
    }
    if(f.kind == perf_memory_fatet::kindt::ESCAPE)
      s.key = f.callee;
    else if(
      f.kind == perf_memory_fatet::kindt::STORE ||
      f.kind == perf_memory_fatet::kindt::INSERT)
    {
      if(f.location.container().rfind("local:", 0) == 0)
        continue;
      s.key = f.location.container();
      bool global = false, long_lived = false;
      s.root = root_text(function, f.location, 0, global, long_lived);
      if(f.kind == perf_memory_fatet::kindt::INSERT)
        site.per_element = true;
      if(!f.style.empty())
        s.root += "; " + f.style;
      // the lifetime by the strongest root
      perf_lifetimet lt = perf_lifetimet::PARAMETER;
      if(global)
        lt = perf_lifetimet::GLOBAL;
      else if(long_lived)
        lt = perf_lifetimet::LONG_LIVED;
      else if(f.location.owner.has_value())
        lt = perf_lifetimet::OWNED;
      else if(!f.location.root.has_value())
        lt = f.location.key.empty() ? perf_lifetimet::UNKNOWN
                                    : perf_lifetimet::PARAMETER;
      if(static_cast<int>(lt) > static_cast<int>(site.lifetime))
        site.lifetime = lt;
    }
    const bool duplicate = std::any_of(
      site.stores.begin(),
      site.stores.end(),
      [&s](const perf_storet &x)
      {
        return x.kind == s.kind && x.key == s.key && x.root == s.root &&
               x.where == s.where;
      });
    if(!duplicate)
      site.stores.push_back(s);
  }
}

void perf_memory_analysist::retention(
  perf_allocation_sitet &site,
  const fresh_valuet &,
  std::size_t index)
{
  const local_factst &l = facts.at(site.function);
  std::set<std::pair<irep_idt, std::size_t>> seen{{site.function, index}};
  collect_fates(site.function, l.fresh_fates[index], 0, {}, seen, site);
  if(site.lifetime == perf_lifetimet::UNKNOWN)
  {
    bool freed = false, returned = false, escapes = false;
    for(const auto &s : site.stores)
    {
      freed |= s.kind == perf_memory_fatet::kindt::FREE;
      returned |= s.kind == perf_memory_fatet::kindt::RETURN;
      escapes |= s.kind == perf_memory_fatet::kindt::ESCAPE;
    }
    if(freed)
      site.lifetime = perf_lifetimet::TRANSIENT;
    else if(returned)
      site.lifetime = perf_lifetimet::RETURNED;
    else if(escapes)
      site.lifetime = perf_lifetimet::ESCAPES;
  }
}

/// \return the symbols and members that \p expr reads
static void read_variables(const exprt &expr, std::vector<exprt> &variables)
{
  if(expr.id() == ID_symbol || expr.id() == ID_member)
  {
    variables.push_back(expr);
    return;
  }
  for(const auto &op : expr.operands())
    read_variables(op, variables);
}

/// \return true if the identifier \p name counts attempts or retries
///   (freshclam's `maxAttempts`): a bound of repetitions, not of slots
static bool is_retry_name(const std::string &name)
{
  for(const auto &w : perf_aspace_name_words(name))
  {
    if(
      w == "attempt" || w == "attempts" || w == "retry" || w == "retries" ||
      w == "tries" || w == "try")
    {
      return true;
    }
  }
  return false;
}

/// \return true if the identifier \p name says it is a number of bytes
///   (nginx's `sendfile_max_chunk`): a byte limit, not a count of slots
static bool is_byte_name(const std::string &name)
{
  for(const auto &w : perf_aspace_name_words(name))
  {
    if(
      w == "bytes" || w == "byte" || w == "chunk" || w == "octets" ||
      w == "kb" || w == "kib" || w == "mb" || w == "mib")
    {
      return true;
    }
  }
  return false;
}

/// \return true if \p expr, without type casts, is the variable \p key
///   (keys as \p key_of gives them)
static bool is_variable(
  const exprt &expr,
  const std::string &key,
  const std::function<std::string(const exprt &)> &key_of)
{
  return key_of(skip_typecast(expr)) == key;
}

/// \return true if \p rhs, assigned to the variable \p key, is a multiple
///   of its old value: `x * c` or `x << c` with c > 1, `x + x` or `x + x /
///   c`, in either branch of a conditional (`x ? x * 2 : 16`)
static bool multiplies(
  const exprt &rhs,
  const std::string &key,
  const std::function<std::string(const exprt &)> &key_of)
{
  const exprt &e = skip_typecast(rhs);
  if(e.id() == ID_if)
  {
    return multiplies(to_if_expr(e).true_case(), key, key_of) ||
           multiplies(to_if_expr(e).false_case(), key, key_of);
  }
  if((e.id() == ID_mult || e.id() == ID_shl) && e.operands().size() == 2)
  {
    bool self = false, factor = false;
    for(const auto &op : e.operands())
    {
      const exprt &o = skip_typecast(op);
      if(is_variable(o, key, key_of))
        self = true;
      else if(o.is_constant())
      {
        if(o.type().id() == ID_floatbv)
        {
          // compared with 1 in the constant's own format: `n * 1.5f` is
          // single precision, which to_double does not take
          const ieee_float_valuet f{to_constant_expr(o)};
          factor |=
            f > ieee_floatt{f.spec, ieee_floatt::ROUND_TO_EVEN, mp_integer{1}};
        }
        else
        {
          const auto v = numeric_cast<mp_integer>(to_constant_expr(o));
          factor |= v.has_value() && (e.id() == ID_shl ? *v > 0 : *v > 1);
        }
      }
    }
    return self && factor;
  }
  if(e.id() == ID_plus && e.operands().size() == 2)
  {
    std::size_t self = 0;
    for(const auto &op : e.operands())
    {
      const exprt &o = skip_typecast(op);
      if(is_variable(o, key, key_of))
        ++self;
      else if(
        (o.id() == ID_div || o.id() == ID_shr) && o.operands().size() == 2 &&
        is_variable(o.operands()[0], key, key_of))
      {
        ++self;
      }
    }
    return self == 2;
  }
  return false;
}

bool perf_memory_analysist::grows_capacity(const std::string &key) const
{
  const auto a = assignments.find(key);
  if(a == assignments.end())
    return false;
  const auto key_of = [this](const exprt &e) { return variable_key(e); };
  for(const auto &entry : a->second)
  {
    if(!multiplies(entry.second, key, key_of))
      continue;
    // on a path that reallocates: the function calls realloc or a relative
    const goto_functiont *body = body_of(entry.first);
    if(body == nullptr)
      continue;
    for(const auto &t : body->body.instructions)
    {
      if(!t.is_function_call())
        continue;
      const std::string callee =
        perf_aspace_display_name(perf_callee_name(t.call_function()));
      if(callee.find("realloc") != std::string::npos)
        return true;
      const auto allocator = allocator_of(callee);
      if(allocator.has_value() && allocator->resized.has_value())
        return true;
    }
  }
  return false;
}

bool perf_memory_analysist::reads_options(
  const irep_idt &function,
  const exprt &expr,
  std::size_t depth)
{
  bool found = false;
  std::vector<irep_idt> locals;
  expr.visit_pre(
    [&](const exprt &e)
    {
      if(found || e.id() != ID_symbol)
        return;
      const symbolt *s = lookup(to_symbol_expr(e).get_identifier());
      if(s == nullptr)
        return;
      const std::string name = id2string(s->base_name);
      if(name == "optarg" || (name == "argv" && s->is_parameter))
        found = true;
      else if(!s->is_static_lifetime && !s->is_parameter)
        locals.push_back(s->name);
    });
  if(found || depth > 2)
    return found;
  // the definitions of the locals read: values parsed from an option
  // (`n = atoi(optarg)`) or read from the environment (memoised per local,
  // false while it is being computed)
  for(const auto &local : locals)
  {
    const auto known = option_locals.find({function, local});
    if(known != option_locals.end())
    {
      if(known->second)
        return true;
      continue;
    }
    option_locals.emplace(std::make_pair(function, local), false);
    bool from = false;
    for(const auto &d : definitions_of(function, local))
    {
      if(d->is_assign() && reads_options(function, d->assign_rhs(), depth + 1))
        from = true;
      else if(d->is_function_call())
      {
        const std::string callee =
          perf_aspace_display_name(perf_callee_name(d->call_function()));
        from = callee == "getenv" || callee == "secure_getenv";
        for(const auto &arg : d->call_arguments())
          from = from || reads_options(function, arg, depth + 1);
      }
      if(from)
        break;
    }
    if(from)
    {
      option_locals[{function, local}] = true;
      return true;
    }
  }
  return false;
}

/// \return true if the identifier \p name says it counts processors
///   (`cpu_count`, `max_cpus`, `nprocs`)
static bool is_cpu_name(const std::string &name)
{
  for(const auto &w : perf_aspace_name_words(name))
  {
    if(
      w == "cpu" || w == "cpus" || w == "ncpu" || w == "ncpus" ||
      w == "nprocs" || w == "nproc" || w == "processors" || w == "cores" ||
      w == "ncores")
    {
      return true;
    }
  }
  return false;
}

/// \return true if \p name starts a thread or a process, or opens a file
///   or a socket: each slot of a count of them is used
static bool is_start_name(const std::string &name)
{
  static const std::set<std::string> names{
    "pthread_create",
    "thrd_create",
    "g_thread_new",
    "g_thread_try_new",
    "uv_thread_create",
    "fork",
    "vfork",
    "clone",
    "posix_spawn",
    "posix_spawnp",
    "open",
    "open64",
    "openat",
    "fopen",
    "fopen64",
    "socket"};
  return names.count(name) != 0;
}

/// \return true if \p e, when \p positive (else its negation), says that
///   the variable that \p is_lhs recognises is greater than \p value (or
///   equal): `x > v`, `x >= v`, `v < x`, `v <= x`, also as a conjunct
static bool says_greater(
  const exprt &e,
  bool positive,
  const exprt &value,
  const std::function<bool(const exprt &)> &is_lhs)
{
  if(e.id() == ID_not)
    return says_greater(to_not_expr(e).op(), !positive, value, is_lhs);
  if((positive && e.id() == ID_and) || (!positive && e.id() == ID_or))
  {
    for(const auto &op : e.operands())
    {
      if(says_greater(op, positive, value, is_lhs))
        return true;
    }
    return false;
  }
  if(
    (e.id() != ID_lt && e.id() != ID_le && e.id() != ID_gt &&
     e.id() != ID_ge) ||
    e.operands().size() != 2)
  {
    return false;
  }
  const exprt &a = skip_typecast(e.operands()[0]);
  const exprt &b = skip_typecast(e.operands()[1]);
  irep_idt relation = e.id();
  if(is_lhs(b) && a == value)
  {
    // `v < x` is `x > v`
    relation = relation == ID_lt   ? ID_gt
               : relation == ID_le ? ID_ge
               : relation == ID_gt ? ID_lt
                                   : ID_le;
  }
  else if(!is_lhs(a) || b != value)
    return false;
  // `!(x < v)` is `x >= v`
  return positive ? relation == ID_gt || relation == ID_ge
                  : relation == ID_lt || relation == ID_le;
}

bool perf_memory_analysist::is_clamp(
  const irep_idt &function,
  const std::string &key,
  const exprt &rhs)
{
  const exprt &value = skip_typecast(rhs);
  if(value.is_constant())
    return false;
  auto entry = clamps.find(function);
  if(entry == clamps.end())
  {
    // the clamps of the function, computed once: the assignments that run
    // only where the variable is greater than the value
    std::vector<std::pair<std::string, exprt>> list;
    if(const goto_functiont *body = body_of(function))
    {
      const auto key_of = [this](const exprt &e)
      {
        const exprt &x = skip_typecast(e);
        const std::string k = variable_key(x);
        if(!k.empty() || x.id() != ID_symbol)
          return k;
        return "local:" + id2string(to_symbol_expr(x).get_identifier());
      };
      const auto &instructions = body->body.instructions;
      for(auto t = instructions.begin(); t != instructions.end(); ++t)
      {
        if(!t->is_assign() || skip_typecast(t->assign_rhs()).is_constant())
          continue;
        const std::string k = key_of(t->assign_lhs());
        if(k.empty())
          continue;
        const exprt &v = skip_typecast(t->assign_rhs());
        const auto is_lhs = [&](const exprt &e) { return key_of(e) == k; };
        // the condition under which the assignment runs: the nearest
        // conditional jump before it that jumps past it (it runs if that
        // jump is not taken) or to it (it runs if the jump is taken)
        std::size_t n = 0;
        for(auto g = t; g != instructions.begin() && n < 32; ++n)
        {
          --g;
          if(!g->is_goto() || g->condition().is_true() || g->targets.empty())
            continue;
          const unsigned target = g->get_target()->location_number;
          if(target < t->location_number)
            continue;
          if(says_greater(
               g->condition(), target == t->location_number, v, is_lhs))
          {
            list.emplace_back(k, v);
          }
          break;
        }
      }
    }
    entry = clamps.emplace(function, std::move(list)).first;
  }
  for(const auto &c : entry->second)
  {
    if(c.first == key && c.second == value)
      return true;
  }
  return false;
}

bool perf_memory_analysist::reads_cpu_count(
  const irep_idt &function,
  const exprt &expr,
  std::size_t depth)
{
  bool found = false;
  std::vector<irep_idt> locals;
  expr.visit_pre(
    [&](const exprt &e)
    {
      if(found)
        return;
      if(e.id() == ID_member)
      {
        found = is_cpu_name(id2string(to_member_expr(e).get_component_name()));
        return;
      }
      if(e.id() != ID_symbol)
        return;
      const symbolt *s = lookup(to_symbol_expr(e).get_identifier());
      if(s == nullptr || s->type.id() == ID_code)
        return;
      if(is_cpu_name(id2string(s->base_name)))
        found = true;
      else if(!s->is_static_lifetime && !s->is_parameter)
        locals.push_back(s->name);
    });
  if(found || depth > 2)
    return found;
  for(const auto &local : locals)
  {
    // memoised per local (false while it is being computed)
    const auto known = cpu_locals.find({function, local});
    if(known != cpu_locals.end())
    {
      if(known->second)
        return true;
      continue;
    }
    cpu_locals.emplace(std::make_pair(function, local), false);
    if(defined_from_cpu_count(function, local, depth))
    {
      cpu_locals[{function, local}] = true;
      return true;
    }
  }
  return false;
}

bool perf_memory_analysist::defined_from_cpu_count(
  const irep_idt &function,
  const irep_idt &local,
  std::size_t depth)
{
  for(const auto &d : definitions_of(function, local))
  {
    if(d->is_assign() && reads_cpu_count(function, d->assign_rhs(), depth + 1))
      return true;
    if(!d->is_function_call())
      continue;
    const std::string callee =
      perf_aspace_display_name(perf_callee_name(d->call_function()));
    if(callee == "get_nprocs" || callee == "get_nprocs_conf")
      return true;
    if(callee == "sysconf" && !d->call_arguments().empty())
    {
      // _SC_NPROCESSORS_CONF and _SC_NPROCESSORS_ONLN (glibc's
      // bits/confname.h)
      const auto n =
        numeric_cast<mp_integer>(skip_typecast(d->call_arguments()[0]));
      if(n.has_value() && (*n == 83 || *n == 84))
        return true;
    }
  }
  return false;
}

std::string
perf_memory_analysist::starts(const irep_idt &function, std::size_t depth)
{
  auto known = direct_starts.find(function);
  if(known == direct_starts.end())
  {
    std::string found;
    if(const goto_functiont *body = body_of(function))
    {
      for(const auto &t : body->body.instructions)
      {
        if(!t.is_function_call())
          continue;
        const std::string callee =
          perf_aspace_display_name(perf_callee_name(t.call_function()));
        if(is_start_name(callee))
        {
          found = callee;
          break;
        }
      }
    }
    known = direct_starts.emplace(function, found).first;
  }
  if(!known->second.empty() || depth == 0)
    return known->second;
  const auto c = call_sites.find(function);
  if(c == call_sites.end())
    return {};
  for(const auto &site : c->second)
  {
    if(site.through_pointer || site.callee == function)
      continue;
    const std::string found = starts(site.callee, depth - 1);
    if(!found.empty())
      return found + " in " + perf_aspace_display_name(site.callee);
  }
  return {};
}

std::string perf_memory_analysist::loop_start(
  const irep_idt &function,
  const range_loopt &loop)
{
  const goto_functiont *body = body_of(function);
  if(body == nullptr)
    return {};
  for(auto t = loop.header;
      t != body->body.instructions.end() && t->location_number <= loop.last;
      ++t)
  {
    if(!t->is_function_call())
      continue;
    const irep_idt callee = perf_callee_name(t->call_function());
    const std::string name = perf_aspace_display_name(callee);
    if(is_start_name(name))
      return name;
    const std::string inner = starts(callee, 0);
    if(!inner.empty())
      return inner + " in " + name;
  }
  return {};
}

std::string perf_memory_analysist::per_slot_start(
  const irep_idt &function,
  const exprt &expr)
{
  // the variables of the count, by key (locals as `local:<id>`)
  std::set<std::string> keys;
  std::vector<exprt> variables;
  read_variables(expr, variables);
  for(const auto &v : variables)
  {
    const std::string k = variable_key(v);
    if(!k.empty())
      keys.insert(k);
    else if(v.id() == ID_symbol)
      keys.insert("local:" + id2string(to_symbol_expr(v).get_identifier()));
  }
  if(keys.empty())
    return {};
  const goto_functiont *body = body_of(function);
  if(body == nullptr)
    return {};
  for(const auto &loop : loops(function))
  {
    // a loop whose exit condition reads one of the variables
    bool bounded = false;
    for(auto t = loop.header; t != body->body.instructions.end() &&
                              t->location_number <= loop.last && !bounded;
        ++t)
    {
      if(!t->is_goto() || t->condition().is_true())
        continue;
      bool exits = false;
      for(const auto &target : t->targets)
        exits |= !loop.contains(target);
      if(!exits)
        continue;
      std::vector<exprt> read;
      read_variables(t->condition(), read);
      for(const auto &r : read)
      {
        const std::string k = variable_key(r);
        bounded |=
          keys.count(
            !k.empty() || r.id() != ID_symbol
              ? k
              : "local:" + id2string(to_symbol_expr(r).get_identifier())) != 0;
      }
    }
    if(!bounded)
      continue;
    const std::string found = loop_start(function, loop);
    if(!found.empty())
      return found;
  }
  return {};
}

std::vector<perf_pmaxt> perf_memory_analysist::variable_pmax(
  const std::string &key,
  const std::string &name,
  const typet &type,
  std::size_t depth)
{
  const auto cached = pmax_cache.find(key);
  if(cached != pmax_cache.end())
    return cached->second;
  if(depth > 7 || !pmax_in_progress.insert(key).second)
    return {};
  // not maxima: pointers (gas's `buffer_limit`, the end of a buffer) and
  // arrays, retry counts, byte limits, and capacities that grow by a
  // factor on a path that reallocates (subread's `current_max_event_number
  // *= 1.6`): an initial capacity, whatever its default
  // nor numbers of processors (rt-tests' `cpu_count =
  // sysconf(_SC_NPROCESSORS_CONF)`, blktrace's peer's `max_cpus`): every
  // slot is used by a CPU
  const auto a = assignments.find(key);
  bool cpus = is_cpu_name(name);
  if(!cpus && a != assignments.end())
  {
    for(const auto &entry : a->second)
      cpus |= reads_cpu_count(entry.first, entry.second, 0);
  }
  if(
    type.id() == ID_pointer || type.id() == ID_array || is_retry_name(name) ||
    is_byte_name(name) || cpus || input_keys.count(key) != 0 ||
    grows_capacity(key))
  {
    pmax_in_progress.erase(key);
    return pmax_cache[key] = {};
  }
  std::vector<perf_pmaxt> result;
  if(a != assignments.end())
  {
    for(const auto &entry : a->second)
    {
      // a clamp (dnsperf's `if(threads > max_qps) threads = max_qps`) is not
      // where the value comes from
      if(is_clamp(entry.first, key, entry.second))
        continue;
      for(auto &p : provenance(entry.first, entry.second, depth + 1))
      {
        if(result.size() < 4)
          result.push_back(std::move(p));
      }
    }
  }
  // a maximum or limit that is assigned outside set-up code is a capacity
  // or a state, not a configured value
  bool runtime_assigned = false;
  if(a != assignments.end())
  {
    for(const auto &entry : a->second)
    {
      runtime_assigned |= init_only.count(entry.first) == 0 &&
                          id2string(entry.first).rfind(CPROVER_PREFIX, 0) != 0;
    }
  }
  if(result.empty())
  {
    perf_pmaxt p;
    p.via = name;
    p.key = key;
    const auto set = set_by_keys.find(key);
    if(set != set_by_keys.end())
      p.set_by = set->second;
    else if(a != assignments.end())
    {
      for(const auto &entry : a->second)
      {
        if(reads_options(entry.first, entry.second, 0))
        {
          p.set_by = "option";
          break;
        }
      }
    }
    const auto dot = key.find('.');
    const std::string tag =
      key.rfind("global:", 0) == 0 || dot == std::string::npos
        ? std::string{}
        : key.substr(0, dot);
    if(is_max_name(name) && !runtime_assigned)
    {
      p.source = "configured-max";
      result.push_back(p);
    }
    else if(!tag.empty() && is_config_name(tag))
    {
      p.source = "configured";
      result.push_back(p);
    }
    else if(key.rfind("global:", 0) == 0)
    {
      const std::string id = key.substr(7);
      bool configured = address_in_initializers.count(id) != 0;
      if(!configured && a != assignments.end())
      {
        for(const auto &entry : a->second)
          configured |= init_only.count(entry.first) != 0;
      }
      if(configured)
      {
        p.source = "configured";
        result.push_back(p);
      }
    }
  }
  pmax_in_progress.erase(key);
  return pmax_cache[key] = result;
}

const std::vector<targett> &perf_memory_analysist::definitions_of(
  const irep_idt &function,
  const irep_idt &local)
{
  auto entry = definitions.find(function);
  if(entry == definitions.end())
  {
    std::map<irep_idt, std::vector<targett>> d;
    if(const goto_functiont *body = body_of(function))
    {
      const auto &instructions = body->body.instructions;
      for(auto t = instructions.begin(); t != instructions.end(); ++t)
      {
        const exprt *lhs = t->is_assign()          ? &t->assign_lhs()
                           : t->is_function_call() ? &t->call_lhs()
                                                   : nullptr;
        if(lhs != nullptr && lhs->id() == ID_symbol)
          d[to_symbol_expr(*lhs).get_identifier()].push_back(t);
      }
    }
    entry = definitions.emplace(function, std::move(d)).first;
  }
  static const std::vector<targett> none;
  const auto l = entry->second.find(local);
  return l == entry->second.end() ? none : l->second;
}

std::vector<perf_pmaxt> perf_memory_analysist::provenance(
  const irep_idt &function,
  const exprt &expr,
  std::size_t depth)
{
  std::vector<perf_pmaxt> result;
  if(depth > 8)
    return result;
  std::vector<exprt> variables;
  read_variables(expr, variables);
  const goto_functiont *body = body_of(function);
  for(const auto &v : variables)
  {
    if(result.size() >= 4)
      break;
    if(v.id() == ID_member)
    {
      const member_exprt &m = to_member_expr(v);
      const irep_idt &component = m.get_component_name();
      if(m.compound().type().id() != ID_struct_tag)
        continue;
      const std::string tag =
        tag_name(to_struct_tag_type(m.compound().type()).get_identifier());
      if(tag == "rlimit" && body != nullptr)
      {
        // a struct rlimit filled by getrlimit(RLIMIT_NOFILE, &rl)
        for(const auto &t : body->body.instructions)
        {
          if(
            t.is_function_call() &&
            perf_aspace_display_name(perf_callee_name(t.call_function())) ==
              "getrlimit" &&
            !t.call_arguments().empty())
          {
            const auto r =
              numeric_cast<mp_integer>(skip_typecast(t.call_arguments()[0]));
            if(r.has_value() && *r == 7)
            {
              perf_pmaxt p;
              p.source = "RLIMIT_NOFILE";
              p.via = "getrlimit(RLIMIT_NOFILE)." + id2string(component);
              result.push_back(p);
              break;
            }
          }
        }
        continue;
      }
      for(auto &p : variable_pmax(
            tag + "." + id2string(component),
            id2string(component),
            m.type(),
            depth))
      {
        if(p.via.find(id2string(component)) == std::string::npos)
          p.via = id2string(component) + " <- " + p.via;
        result.push_back(std::move(p));
      }
      continue;
    }
    const irep_idt &id = to_symbol_expr(v).get_identifier();
    const symbolt *s = lookup(id);
    if(s == nullptr || s->type.id() == ID_code)
      continue;
    const std::string name = id2string(s->base_name);
    if(s->is_static_lifetime)
    {
      for(auto &p : variable_pmax(
            "global:" + perf_aspace_display_name(s->name),
            name,
            s->type,
            depth))
      {
        if(p.via.find(name) == std::string::npos)
          p.via = name + " <- " + p.via;
        result.push_back(std::move(p));
      }
      continue;
    }
    if(body == nullptr)
      continue;
    if(const auto k = parameter_index(function, id))
    {
      // the arguments at the direct callers (memoised per parameter)
      const std::string key =
        "parameter:" + id2string(function) + "#" + std::to_string(*k);
      const auto known = pmax_cache.find(key);
      if(known != pmax_cache.end())
      {
        for(const auto &p : known->second)
        {
          if(result.size() < 4)
            result.push_back(p);
        }
        continue;
      }
      const auto c = callers.find(function);
      if(
        c == callers.end() || depth >= 6 ||
        !pmax_in_progress.insert(key).second)
      {
        continue;
      }
      std::vector<perf_pmaxt> passed;
      std::size_t n = 0;
      for(const auto &site : c->second)
      {
        if(++n > 8 || *k >= site.call->call_arguments().size())
          continue;
        for(auto &p :
            provenance(site.caller, site.call->call_arguments()[*k], depth + 1))
        {
          p.via +=
            " (argument of " + perf_aspace_display_name(site.caller) + ")";
          if(passed.size() < 4)
            passed.push_back(std::move(p));
        }
      }
      pmax_in_progress.erase(key);
      pmax_cache[key] = passed;
      for(auto &p : passed)
      {
        if(result.size() < 4)
          result.push_back(std::move(p));
      }
      continue;
    }
    // the definitions of the local (memoised per local)
    const std::string key = id2string(function) + "#" + id2string(id);
    const auto known = pmax_cache.find(key);
    if(known != pmax_cache.end())
    {
      for(const auto &p : known->second)
      {
        if(result.size() < 4)
          result.push_back(p);
      }
      continue;
    }
    if(!pmax_in_progress.insert(key).second)
      continue;
    std::vector<perf_pmaxt> local;
    for(const auto &ti : definitions_of(function, id))
    {
      const auto &t = *ti;
      if(local.size() >= 4)
        break;
      if(
        t.is_assign() && t.assign_lhs().id() == ID_symbol &&
        to_symbol_expr(t.assign_lhs()).get_identifier() == id)
      {
        if(is_clamp(function, "local:" + id2string(id), t.assign_rhs()))
          continue;
        // a constant factor on the way (sprai's `colsize = MaxFragSize * (1
        // + MaxIns)`)
        const mp_integer factor = constant_factor(function, t.assign_rhs());
        for(auto &p : provenance(function, t.assign_rhs(), depth + 1))
        {
          p.factor *= factor;
          local.push_back(std::move(p));
        }
      }
      else if(
        t.is_function_call() && t.call_lhs().id() == ID_symbol &&
        to_symbol_expr(t.call_lhs()).get_identifier() == id)
      {
        const irep_idt callee = perf_callee_name(t.call_function());
        const std::string cname = perf_aspace_display_name(callee);
        perf_pmaxt p;
        if(cname == "getdtablesize")
        {
          p.source = "getdtablesize";
          p.via = "getdtablesize()";
        }
        else if(cname == "sysconf" && !t.call_arguments().empty())
        {
          const auto n =
            numeric_cast<mp_integer>(skip_typecast(t.call_arguments()[0]));
          if(n.has_value() && *n == 4)
          {
            p.source = "_SC_OPEN_MAX";
            p.via = "sysconf(_SC_OPEN_MAX)";
          }
        }
        if(!p.source.empty())
        {
          local.push_back(p);
          continue;
        }
        // the callee's return values (memoised per callee)
        const goto_functiont *cb = body_of(callee);
        const std::string rkey = "return:" + id2string(callee);
        auto returned = pmax_cache.find(rkey);
        if(
          cb != nullptr && returned == pmax_cache.end() &&
          pmax_in_progress.insert(rkey).second)
        {
          std::vector<perf_pmaxt> r;
          for(const auto &i : cb->body.instructions)
          {
            if(!i.is_set_return_value())
              continue;
            for(auto &q : provenance(callee, i.return_value(), depth + 1))
            {
              if(r.size() < 4)
                r.push_back(std::move(q));
            }
          }
          pmax_in_progress.erase(rkey);
          returned = pmax_cache.emplace(rkey, std::move(r)).first;
        }
        if(returned != pmax_cache.end())
        {
          for(auto q : returned->second)
          {
            q.via += " (returned by " + cname + ")";
            if(local.size() < 4)
              local.push_back(std::move(q));
          }
        }
      }
    }
    pmax_in_progress.erase(key);
    pmax_cache[key] = local;
    for(auto &p : local)
    {
      if(result.size() < 4)
        result.push_back(std::move(p));
    }
  }
  return result;
}

/// Collect the variables, members and dereferences that \p expr reads.
static void read_atoms(const exprt &expr, std::vector<exprt> &atoms)
{
  const exprt &e = skip_typecast(expr);
  if(e.id() == ID_symbol || e.id() == ID_member || e.id() == ID_dereference)
  {
    atoms.push_back(e);
    return;
  }
  for(const auto &op : e.operands())
    read_atoms(op, atoms);
}

std::string perf_memory_analysist::pmax_growth(const perf_allocation_sitet &s)
{
  const goto_functiont *body = body_of(s.function);
  if(body == nullptr)
    return {};
  const auto &instructions = body->body.instructions;
  const exprt &counted = s.count_expr.has_value() ? *s.count_expr : s.size_expr;
  if(counted.is_nil())
    return {};
  const auto same = [this](const exprt &a, const exprt &b)
  {
    const exprt &x = skip_typecast(a);
    const exprt &y = skip_typecast(b);
    const std::string k = variable_key(x);
    if(!k.empty())
      return k == variable_key(y);
    return x == y;
  };
  std::vector<exprt> counted_atoms;
  read_atoms(counted, counted_atoms);
  const unsigned here = s.at->location_number;
  // a capacity grown from itself before the site, or anywhere in the
  // function for a realloc (inn's `RENEW(PROCtable, PROCESS, PROCtablesize
  // + 20); ...; PROCtablesize += 20;`)
  for(const auto &t : instructions)
  {
    if(t.location_number >= here && !s.resize)
      break;
    if(!t.is_assign())
      continue;
    const exprt &rhs = skip_typecast(t.assign_rhs());
    if(rhs.id() == ID_symbol || rhs.id() == ID_member || rhs.is_constant())
      continue;
    for(const auto &a : counted_atoms)
    {
      if(!same(t.assign_lhs(), a))
        continue;
      std::vector<exprt> read;
      read_atoms(rhs, read);
      for(const auto &r : read)
      {
        if(same(r, a))
        {
          return "the capacity " + text(s.function, a) + " is grown at " +
                 perf_aspace_location_text(t.source_location());
        }
      }
    }
  }
  // the condition of the block: the nearest conditional jump before the
  // site that jumps past it, unless it is the exit of a loop around it
  std::size_t n = 0;
  for(auto g = s.at; g != instructions.begin() && n < 64; ++n)
  {
    --g;
    if(!g->is_goto() || g->condition().is_true() || g->targets.empty())
      continue;
    const unsigned target = g->get_target()->location_number;
    if(target <= here)
      continue;
    bool exit = false;
    for(const auto &loop : loops(s.function))
    {
      exit |= loop.contains(g) && !loop.contains(g->get_target());
    }
    if(exit)
      break;
    // the compared variables (not tests against zero or null)
    std::vector<exprt> compared;
    g->condition().visit_pre(
      [&compared](const exprt &e)
      {
        if(
          (e.id() != ID_equal && e.id() != ID_lt && e.id() != ID_le &&
           e.id() != ID_gt && e.id() != ID_ge) ||
          e.operands().size() != 2)
        {
          return;
        }
        const exprt &a = skip_typecast(e.operands()[0]);
        const exprt &b = skip_typecast(e.operands()[1]);
        if(
          (a.is_constant() && (a.is_zero() || b.is_constant())) ||
          (b.is_constant() && b.is_zero()))
        {
          return;
        }
        read_atoms(a, compared);
        read_atoms(b, compared);
      });
    for(auto t = std::next(g);
        t != instructions.end() && t->location_number < target;
        ++t)
    {
      if(!t->is_assign())
        continue;
      for(const auto &c : compared)
      {
        if(same(t->assign_lhs(), c))
        {
          return "it runs when " + text(s.function, g->condition()) +
                 " (not), which the block changes at " +
                 perf_aspace_location_text(t->source_location());
        }
      }
    }
    break;
  }
  // the first block of a pool that a caller extends by its own size
  std::set<std::string> holders;
  for(const auto &store : s.stores)
  {
    if(store.kind == perf_memory_fatet::kindt::STORE && !store.key.empty())
      holders.insert(store.key.substr(0, store.key.find('.')));
  }
  const auto c = callers.find(s.function);
  if(holders.empty() || c == callers.end())
    return {};
  for(const auto &a : counted_atoms)
  {
    if(a.id() != ID_symbol)
      continue;
    const auto k =
      parameter_index(s.function, to_symbol_expr(a).get_identifier());
    if(!k.has_value())
      continue;
    for(const auto &site : c->second)
    {
      if(*k >= site.call->call_arguments().size())
        continue;
      std::vector<exprt> read;
      read_atoms(site.call->call_arguments()[*k], read);
      for(const auto &r : read)
      {
        const std::string key = variable_key(r);
        if(holders.count(key.substr(0, key.find('.'))) != 0 && key != "")
        {
          return "the pool is extended by " +
                 perf_aspace_display_name(site.caller) + " with " +
                 text(site.caller, site.call->call_arguments()[*k]);
        }
      }
    }
  }
  return {};
}

std::string perf_memory_analysist::once_flag(const perf_allocation_sitet &s)
{
  const goto_functiont *body = body_of(s.function);
  if(body == nullptr)
    return {};
  const auto &instructions = body->body.instructions;
  const unsigned here = s.at->location_number;
  // the static integers tested in conditions before the site that can
  // jump past it
  std::map<irep_idt, unsigned> tested;
  for(const auto &t : instructions)
  {
    if(t.location_number >= here)
      break;
    if(t.is_goto() && !t.condition().is_true())
    {
      if(t.targets.empty() || t.get_target()->location_number <= here)
        continue;
      t.condition().visit_pre(
        [&](const exprt &e)
        {
          if(e.id() != ID_symbol)
            return;
          const symbolt *f = lookup(to_symbol_expr(e).get_identifier());
          if(
            f != nullptr && f->is_static_lifetime &&
            (f->type.id() == ID_signedbv || f->type.id() == ID_unsignedbv ||
             f->type.id() == ID_c_bool || f->type.id() == ID_bool))
          {
            tested.emplace(f->name, t.location_number);
          }
        });
      continue;
    }
    // set to a non-zero constant after the test, before the site
    if(!t.is_assign() || t.assign_lhs().id() != ID_symbol)
      continue;
    const auto flag =
      tested.find(to_symbol_expr(t.assign_lhs()).get_identifier());
    const exprt &rhs = skip_typecast(t.assign_rhs());
    if(flag != tested.end() && rhs.is_constant() && !rhs.is_zero())
      return perf_aspace_display_name(flag->first);
  }
  return {};
}

std::optional<mp_integer> perf_memory_analysist::pmax_constant(
  const irep_idt &function,
  const exprt &expr,
  std::size_t depth)
{
  const exprt e = simplify_expr(skip_typecast(expr), ns);
  if(e.is_constant())
    return numeric_cast<mp_integer>(to_constant_expr(e));
  if(depth > 3)
    return {};
  if(e.id() == ID_symbol)
  {
    const symbolt *s = lookup(to_symbol_expr(e).get_identifier());
    if(s == nullptr || s->is_static_lifetime || s->is_parameter)
      return {};
    const auto &d = definitions_of(function, s->name);
    if(d.size() != 1 || !d.front()->is_assign())
      return {};
    return pmax_constant(function, d.front()->assign_rhs(), depth + 1);
  }
  if(
    (e.id() == ID_plus || e.id() == ID_mult || e.id() == ID_minus) &&
    !e.operands().empty())
  {
    std::optional<mp_integer> result;
    for(const auto &op : e.operands())
    {
      const auto v = pmax_constant(function, op, depth + 1);
      if(!v.has_value())
        return {};
      if(!result.has_value())
        result = *v;
      else if(e.id() == ID_plus)
        *result += *v;
      else if(e.id() == ID_mult)
        *result *= *v;
      else
        *result -= *v;
    }
    return result;
  }
  return {};
}

mp_integer perf_memory_analysist::constant_factor(
  const irep_idt &function,
  const exprt &expr)
{
  const exprt &e = skip_typecast(expr);
  if(e.id() != ID_mult)
    return 1;
  mp_integer product = 1;
  std::size_t variables = 0;
  for(const auto &op : e.operands())
  {
    const auto v = pmax_constant(function, op, 0);
    if(v.has_value())
      product *= *v;
    else
      ++variables;
  }
  return variables == 1 && product > 1 ? product : mp_integer{1};
}

void perf_memory_analysist::compute_pmax(
  perf_allocation_sitet &site,
  const exprt &size,
  const std::optional<exprt> &count,
  const std::vector<evidence_entryt> &entries)
{
  // a site that allocates when the slots are full (a grown capacity, a new
  // chunk, a pool's extension) is not sized for a maximum
  if(!pmax_growth(site).empty())
    return;
  // nor are the arrays of a message in generated NDR pull code (Samba's
  // pidl output): their counts are those of the message
  if(
    perf_aspace_display_name(site.function).rfind("ndr_pull_", 0) == 0 ||
    id2string(site.at->source_location().get_file()).find("gen_ndr/") !=
      std::string::npos)
  {
    return;
  }
  std::set<std::pair<std::string, std::string>> seen;
  const auto add = [&](std::vector<perf_pmaxt> list, const std::string &in)
  {
    for(auto &p : list)
    {
      p.in = in;
      if(seen.insert({p.source, p.via}).second && site.pmax.size() < 6)
        site.pmax.push_back(std::move(p));
    }
  };
  // a count that bounds a loop starting a thread, a process or a file per
  // iteration counts slots that are all used (dnsperf's threads, unhide's
  // vfork per PID, blktrace's trace file per CPU)
  if(count.has_value() && per_slot_start(site.function, *count).empty())
  {
    // a constant factor of the count (`calloc(max * 4, ...)`)
    auto list = provenance(site.function, *count, 0);
    const mp_integer factor = constant_factor(site.function, *count);
    for(auto &p : list)
      p.factor *= factor;
    add(std::move(list), "count");
  }
  if(
    !site.size.has_value() && size.is_not_nil() &&
    per_slot_start(site.function, size).empty())
  {
    add(provenance(site.function, size, 0), "size");
  }
  // the bound of the loop of the first loop evidence (not an event loop),
  // unless the site allocates at most once (under a static flag)
  for(const auto &x : entries)
  {
    if(!once_flag(site).empty())
      break;
    if(!x.header.has_value())
      continue;
    if(x.evidence.kind != perf_instance_kindt::LOOP)
      break;
    const range_loopt *loop = loop_at(x.evidence.function, *x.header);
    const goto_functiont *body = body_of(x.evidence.function);
    if(
      loop == nullptr || body == nullptr ||
      !loop_start(x.evidence.function, *loop).empty())
    {
      break;
    }
    for(auto t = loop->header;
        t != body->body.instructions.end() && t->location_number <= loop->last;
        ++t)
    {
      if(!t->is_goto() || t->condition().is_true())
        continue;
      bool exits = false;
      for(const auto &target : t->targets)
        exits |= !loop->contains(target);
      if(!exits)
        continue;
      add(provenance(x.evidence.function, t->condition(), 0), "loop-bound");
    }
    break;
  }
}

void perf_memory_analysist::make_sites()
{
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!f.second.body_available())
      continue;
    const std::string fname = perf_aspace_display_name(f.first);
    if(fname.rfind("__CPROVER", 0) == 0)
      continue;
    const auto lf = facts.find(f.first);
    if(lf == facts.end())
      continue;
    const local_factst &l = lf->second;
    const bool in_wrapper = wrappers.count(fname) != 0;
    for(std::size_t i = 0; i < l.fresh.size(); ++i)
    {
      const fresh_valuet &v = l.fresh[i];
      if(!v.allocation)
        continue;
      perf_allocation_sitet site;
      site.id = sites.size();
      site.function = f.first;
      site.at = v.at;
      site.location = perf_aspace_location_text(v.at->source_location());
      site.allocator = v.callee;
      if(in_wrapper)
        site.in_wrapper = fname;
      exprt size_expr = nil_exprt{};
      std::optional<exprt> count;
      if(v.at->is_function_call())
      {
        const auto a = allocator_of(v.callee, &v.at->call_arguments());
        CHECK_RETURN(a.has_value());
        site.family = a->family;
        site.pool = a->pool;
        site.wrapper = wrappers.count(v.callee) != 0;
        site.copy = a->copied.has_value();
        site.resize = a->resized.has_value();
        const auto &arguments = v.at->call_arguments();
        bool ok = !a->size_arguments.empty();
        for(const std::size_t s : a->size_arguments)
        {
          if(s >= arguments.size())
          {
            ok = false;
            break;
          }
          bool array = false;
          std::optional<exprt> c;
          if(const auto tag = sizeof_tag(arguments[s], array, c))
          {
            site.tag = tag;
            if(array)
            {
              site.array = true;
              count = c;
            }
          }
          size_expr =
            size_expr.is_nil()
              ? arguments[s]
              : mult_exprt{
                  typecast_exprt::conditional_cast(size_expr, size_type()),
                  typecast_exprt::conditional_cast(arguments[s], size_type())};
        }
        if(ok && size_expr.is_not_nil())
        {
          const exprt simplified = simplify_expr(size_expr, ns);
          if(simplified.is_constant())
            site.size = numeric_cast<mp_integer>(to_constant_expr(simplified));
          site.size_text = text(f.first, size_expr);
          if(
            a->size_arguments.size() == 2 && site.tag.has_value() &&
            !site.size.has_value())
          {
            site.array = true;
            if(!count.has_value())
              count = arguments[a->size_arguments[0]];
          }
        }
        const exprt &lhs = v.at->call_lhs();
        if(!site.tag.has_value() && lhs.is_not_nil())
          site.tag = pointee_tag(lhs.type());
        if(!site.tag.has_value())
        {
          // the cast of the result in an assignment of the function
          for(const auto &src : l.sources)
          {
            const valuet fresh{valuet::kindt::FRESH, i, {}};
            if(src.second.count(fresh) == 0)
              continue;
            const symbolt *s = lookup(src.first);
            if(s != nullptr)
            {
              if(const auto tag = pointee_tag(s->type))
              {
                site.tag = tag;
                break;
              }
            }
          }
        }
      }
      else
      {
        site.family = perf_allocatort::GLIBC;
        const exprt &rhs = v.at->assign_rhs();
        site.tag = pointee_tag(rhs.type());
        site.array = v.callee == id2string(ID_cpp_new_array);
        if(site.tag.has_value() && !site.array)
        {
          const auto s =
            pointer_offset_size(to_pointer_type(rhs.type()).base_type(), ns);
          if(s.has_value())
            site.size = s->get();
        }
      }
      if(site.size.has_value())
        site.bytes = perf_allocated_bytes(site.family, *site.size);
      if(count.has_value())
        site.count_text = text(f.first, *count);
      site.size_expr = size_expr;
      site.count_expr = count;
      // instances
      bool one_off = false;
      auto entries = evidence_of(f.first, v.at, one_off);
      for(auto &e : entries)
      {
        if(
          (e.evidence.kind == perf_instance_kindt::LOOP ||
           e.evidence.kind == perf_instance_kindt::EVENT_LOOP) &&
          site.evidence.empty())
        {
          if(options.loop_bounds)
            trip_count(e.evidence.function, e);
          else
            site_loops.emplace(site.id, e);
        }
        site.evidence.push_back(e.evidence);
      }
      site.one_off = one_off;
      site.scope = thread_reachable.count(f.first) != 0 ? "thread" : "process";
      // the pool or context of a pool allocation
      if(
        v.at->is_function_call() && !v.at->call_arguments().empty() &&
        (site.family == perf_allocatort::APR_POOL ||
         site.family == perf_allocatort::NGX_POOL ||
         site.family == perf_allocatort::TALLOC) &&
        site.in_wrapper.empty())
      {
        site.pool_class =
          pool_class(f.first, v.at->call_arguments()[0], 0, site.pool_text);
      }
      retention(site, v, i);
      for(const auto &fate : l.fresh_fates[i])
      {
        // a store into a member or global, or into an element of an array
        // member (one allocation per index value)
        const bool element =
          fate.kind == perf_memory_fatet::kindt::INSERT &&
          fate.style == "array" && fate.at->is_assign() &&
          skip_typecast(fate.at->assign_lhs()).id() == ID_index;
        if(
          (fate.kind == perf_memory_fatet::kindt::STORE || element) &&
          !fate.location.local &&
          null_tested(
            lf->first,
            l,
            v.at,
            fate.location.key,
            fate.at->is_assign() ? &fate.at->assign_lhs() : nullptr))
        {
          site.lazy = true;
        }
      }
      compute_pmax(site, size_expr, count, entries);
      if(site.family == perf_allocatort::TALLOC && site.in_wrapper.empty())
        individual_frees(site, l, i);
      sites.push_back(std::move(site));
    }
  }
}

void perf_memory_analysist::individual_frees(
  perf_allocation_sitet &site,
  const local_factst &l,
  std::size_t index)
{
  const goto_functiont *body = body_of(site.function);
  if(body == nullptr || index >= l.fresh_fates.size())
    return;
  // the frees of the object in its function (also through callees)
  std::set<unsigned> frees;
  for(const auto &f : l.fresh_fates[index])
  {
    if(f.kind != perf_memory_fatet::kindt::FREE)
      continue;
    frees.insert(f.at->location_number);
    if(site.own_free.empty())
      site.own_free = where(site.function, f.at);
  }
  if(!frees.empty())
  {
    // the locals that hold the object, for its null tests
    std::set<irep_idt> holders;
    const valuet fresh{valuet::kindt::FRESH, index, {}};
    for(const auto &s : l.sources)
    {
      if(s.second.count(fresh) != 0)
        holders.insert(s.first);
    }
    const auto holder = [&holders](const exprt &x)
    {
      const exprt &e = skip_typecast(x);
      return e.id() == ID_symbol &&
             holders.count(to_symbol_expr(e).get_identifier()) != 0;
    };
    // a null test of the object: whether its jump is taken when the object
    // is null
    const auto null_test = [&holder](const exprt &guard, bool &null_on_jump)
    {
      exprt c = guard;
      bool negated = false;
      while(c.id() == ID_not)
      {
        negated = !negated;
        c = to_not_expr(c).op();
      }
      if(
        (c.id() == ID_equal || c.id() == ID_notequal) &&
        c.operands().size() == 2 &&
        ((holder(c.operands()[0]) && is_null_pointer(c.operands()[1])) ||
         (holder(c.operands()[1]) && is_null_pointer(c.operands()[0]))))
      {
        null_on_jump = (c.id() == ID_equal) != negated;
        return true;
      }
      if(c.id() == ID_typecast && holder(c))
      {
        null_on_jump = negated;
        return true;
      }
      return false;
    };
    // a path from the allocation to the end of the function that passes
    // no free, on which the object is not null
    std::vector<targett> work{site.at};
    std::set<unsigned> seen{site.at->location_number};
    bool missed = false;
    while(!work.empty() && !missed)
    {
      const targett t = work.back();
      work.pop_back();
      if(t->is_end_function())
      {
        missed = true;
        break;
      }
      if(t != site.at && frees.count(t->location_number) != 0)
        continue;
      auto successors = body->body.get_successors(t);
      bool null_on_jump = false;
      if(
        t->is_goto() && !t->condition().is_true() &&
        null_test(t->condition(), null_on_jump) &&
        t->get_target() != std::next(t))
      {
        successors.remove(null_on_jump ? t->get_target() : std::next(t));
      }
      for(const auto &s : successors)
      {
        if(seen.insert(s->location_number).second)
          work.push_back(s);
      }
    }
    site.own_free_every_path = !missed;
  }
  // the functions that free objects of a struct type through a parameter
  if(!type_frees_done)
  {
    type_frees_done = true;
    for(const auto &entry : facts)
    {
      const symbolt *symbol = lookup(entry.first);
      if(symbol == nullptr || symbol->type.id() != ID_code)
        continue;
      const auto &parameters = to_code_type(symbol->type).parameters();
      for(const auto &p : entry.second.parameter_fates)
      {
        if(p.first >= parameters.size())
          continue;
        const auto tag = pointee_tag(parameters[p.first].type());
        if(!tag.has_value() || type_frees.count(*tag) != 0)
          continue;
        const auto free = std::find_if(
          p.second.begin(),
          p.second.end(),
          [](const fatet &f)
          { return f.kind == perf_memory_fatet::kindt::FREE; });
        if(free == p.second.end())
          continue;
        // how often it runs: its own evidence, else its callers' (a
        // function named for terminating or destroying is set-up by its
        // name, but its callers may run per request)
        bool one_off = false;
        std::optional<perf_instance_evidencet> repeated;
        for(const auto &x : function_evidence(entry.first, one_off))
        {
          if(!x.evidence.setup)
          {
            repeated = x.evidence;
            break;
          }
        }
        const auto c = callers.find(entry.first);
        for(std::size_t i = 0; !repeated.has_value() && c != callers.end() &&
                               i < c->second.size() && i < 8;
            ++i)
        {
          const call_sitet site = c->second[i];
          for(const auto &x : evidence_of(site.caller, site.call, one_off))
          {
            if(!x.evidence.setup)
            {
              repeated = x.evidence;
              break;
            }
          }
        }
        if(!repeated.has_value())
          continue;
        type_frees[*tag] =
          where(entry.first, free->at) +
          (free->via.empty() ? std::string{} : " via " + free->via) + " (" +
          as_string(repeated->kind) + ": " + repeated->text + ")";
      }
    }
  }
  if(site.tag.has_value())
  {
    const auto t = type_frees.find(*site.tag);
    if(t != type_frees.end())
      site.type_free = t->second;
  }
}

std::map<std::string, std::string> perf_memory_analysist::list_ends() const
{
  // the member's key, if it points to a node type that is not its struct
  const auto end_key = [this](const exprt &lhs, irep_idt &node)
  {
    const exprt &e = skip_typecast(lhs);
    if(
      e.id() != ID_member ||
      to_member_expr(e).compound().type().id() != ID_struct_tag)
    {
      return std::string{};
    }
    const irep_idt &tag =
      to_struct_tag_type(to_member_expr(e).compound().type()).get_identifier();
    const auto n = pointee_tag(e.type());
    if(
      !n.has_value() || *n == tag ||
      !self_member(*n, goto_model.symbol_table).has_value())
    {
      return std::string{};
    }
    node = *n;
    return tag_name(tag) + "." +
           id2string(to_member_expr(e).get_component_name());
  };
  std::map<std::string, std::set<std::string>> together;
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!f.second.body_available())
      continue;
    const auto &instructions = f.second.body.instructions;
    for(auto t = instructions.begin(); t != instructions.end(); ++t)
    {
      if(!t->is_assign())
        continue;
      irep_idt node;
      const std::string first = end_key(t->assign_lhs(), node);
      const exprt &value = skip_typecast(t->assign_rhs());
      if(first.empty() || !is_local_symbol(value))
        continue;
      // the next assignments, up to one that writes the local
      std::size_t steps = 0;
      for(auto u = std::next(t); u != instructions.end() && steps < 8;
          ++u, ++steps)
      {
        if(!u->is_assign())
          continue;
        if(skip_typecast(u->assign_lhs()) == value)
          break;
        irep_idt other_node;
        const std::string second = end_key(u->assign_lhs(), other_node);
        if(
          second.empty() || second == first || other_node != node ||
          skip_typecast(u->assign_rhs()) != value ||
          skip_typecast(
            to_member_expr(skip_typecast(u->assign_lhs())).compound()) !=
            skip_typecast(
              to_member_expr(skip_typecast(t->assign_lhs())).compound()))
        {
          continue;
        }
        together[first].insert(second);
        together[second].insert(first);
      }
    }
  }
  // one key per group of members, `tag.{a,b}` in the order of the names
  std::map<std::string, std::string> result;
  std::set<std::string> done;
  for(const auto &entry : together)
  {
    if(done.count(entry.first) != 0)
      continue;
    std::set<std::string> group{entry.first};
    std::vector<std::string> work{entry.first};
    while(!work.empty())
    {
      const std::string k = work.back();
      work.pop_back();
      const auto o = together.find(k);
      if(o == together.end())
        continue;
      for(const auto &x : o->second)
      {
        if(group.insert(x).second)
          work.push_back(x);
      }
    }
    const std::string tag = entry.first.substr(0, entry.first.rfind('.'));
    std::string key = tag + ".{";
    for(const auto &g : group)
    {
      key += (key.back() == '{' ? "" : ",") + g.substr(g.rfind('.') + 1);
      done.insert(g);
    }
    key += "}";
    for(const auto &g : group)
      result[g] = key;
  }
  return result;
}

void perf_memory_analysist::make_containers()
{
  // the head and tail members of one list (`h->head = h->tail = n`): one
  // container
  const std::map<std::string, std::string> alias = list_ends();
  const auto alias_of = [&alias](const std::string &key)
  {
    const auto a = alias.find(key);
    return a == alias.end() ? key : a->second;
  };
  // removals from the middle of lists of a node type, when the list is not
  // known
  std::map<std::string, std::vector<perf_container_opt>> middle;
  // insertions in callees of the model, by where they happen, as their
  // callers see them: the caller and the cap that guards the call, if any
  std::map<std::string, std::vector<std::pair<std::string, std::string>>>
    lifted;
  // the element members that insertions link into each container of a
  // generic list type (`iv_list_add(&e->list, &c->list)`)
  std::map<std::string, std::set<std::string>> linked_elements;
  for(const auto &entry : facts)
  {
    const irep_idt &function = entry.first;
    const bool paired = is_release_name(perf_aspace_display_name(function)) ||
                        cleanup_functions.count(function) != 0;
    std::string registration;
    perf_instance_kindt registered = perf_instance_kindt::NONE;
    if(cleanup_functions.count(function) != 0)
      registered = registration_frequency(function, registration);
    // kind: 0 insertion, 1 removal, 2 lookup
    const auto add = [&](const container_eventt &e, int kind)
    {
      const std::string key = alias_of(e.location.container());
      if(
        e.from_model_callee && kind == 0 && !e.origin.empty() &&
        lifted[e.origin].size() < 32)
      {
        lifted[e.origin].emplace_back(
          where(function, e.at),
          e.capped ? (e.cap.empty() ? std::string{"capped"} : e.cap)
                   : std::string{});
      }
      if(
        e.from_model_callee || key.empty() || key.rfind("local:", 0) == 0 ||
        key.find(CPROVER_PREFIX) != std::string::npos)
      {
        return;
      }
      perf_containert &c = containers[key];
      c.key = key;
      if(!e.location.instance.empty() && c.generic.empty())
        c.generic = e.location.key;
      if(kind == 0 && !e.element.empty() && e.element != key)
        linked_elements[key].insert(e.element);
      std::string root = e.location.global              ? "global"
                         : e.location.root.has_value()  ? "parameter"
                         : e.location.owner.has_value() ? "owned"
                                                        : "local";
      if(e.location.root.has_value())
      {
        bool g = false, ll = false;
        root_text(function, e.location, 0, g, ll);
        if(g)
          root = "global";
        else if(ll)
          root = "long-lived";
      }
      static const std::vector<std::string> order{
        "", "local", "owned", "parameter", "long-lived", "global"};
      const auto rank = [](const std::string &r)
      { return std::find(order.begin(), order.end(), r) - order.begin(); };
      if(kind != 2 && rank(root) > rank(c.root))
        c.root = root;
      if(e.node.has_value() && c.node.empty())
        c.node = tag_name(*e.node);
      perf_container_opt op;
      op.function = function;
      op.where = where(function, e.at);
      op.location = e.at->source_location();
      op.how = e.how;
      op.via = e.via.empty() || e.origin.empty()
                 ? e.via
                 : e.via + " (" + e.origin + ")";
      op.paired = paired;
      if(e.location.root.has_value())
      {
        const symbolt *f = lookup(function);
        if(f != nullptr && f->type.id() == ID_code)
        {
          const auto &parameters = to_code_type(f->type).parameters();
          if(*e.location.root < parameters.size())
          {
            const auto tag = pointee_tag(parameters[*e.location.root].type());
            if(
              tag.has_value() && pool_class_of_names(tag_name(*tag), {}) ==
                                   perf_pool_classt::REQUEST)
            {
              op.request_parameter = tag_name(*tag);
            }
          }
        }
      }
      bool one_off = false;
      const auto evidence = evidence_of(function, e.at, one_off);
      op.frequency = perf_instance_kindt::NONE;
      if(!evidence.empty() && !evidence.front().evidence.setup)
      {
        op.frequency = evidence.front().evidence.kind;
        op.evidence = evidence.front().evidence.text;
      }
      else if(one_off)
        op.frequency = perf_instance_kindt::ONE_OFF;
      for(const auto &x : evidence)
      {
        if(!x.evidence.setup && op.evidence_list.size() < 4)
          op.evidence_list.push_back(x.evidence);
      }
      op.one_off = one_off;
      {
        bool entry_one_off = false;
        const auto &own = function_evidence(function, entry_one_off);
        for(const auto &x : own)
        {
          if(!x.evidence.setup)
          {
            op.entry = x.evidence.kind;
            op.entry_evidence = x.evidence.text;
            break;
          }
        }
        if(op.entry == perf_instance_kindt::NONE && entry_one_off)
          op.entry = perf_instance_kindt::ONE_OFF;
        // a removal from a container reached from a parameter: not on the
        // calls that free the parameter's object
        if(kind == 1 && e.location.root.has_value())
        {
          std::string t;
          const perf_instance_kindt k = removal_entry(
            function,
            *e.location.root,
            t,
            e.node.has_value() ? tag_name(*e.node) : c.node);
          if(!t.empty())
          {
            op.entry = k;
            op.entry_evidence = t;
          }
        }
      }
      // a cleanup or destructor runs as often as it is registered
      if(
        !registration.empty() && (op.entry == perf_instance_kindt::NONE ||
                                  op.entry == perf_instance_kindt::CALLBACK))
      {
        op.registration = registration;
        op.entry = registered;
        op.entry_evidence = registration;
        if(
          op.frequency == perf_instance_kindt::NONE ||
          op.frequency == perf_instance_kindt::CALLBACK)
        {
          op.frequency = registered;
          op.one_off = registered == perf_instance_kindt::ONE_OFF;
        }
      }
      op.cap = e.cap;
      if(e.capped && op.cap.empty())
        op.cap = "in " + op.via;
      op.evicts = e.evicts;
      op.guard = e.guard;
      if(kind == 0 && e.at->is_function_call())
      {
        const std::string callee =
          perf_aspace_display_name(perf_callee_name(e.at->call_function()));
        const auto k = key_argument(callee);
        if(k.has_value() && *k < e.at->call_arguments().size())
        {
          const exprt &a = e.at->call_arguments()[*k];
          op.key_text = text(function, a);
          op.constant_key = constant_value(function, a, 0);
        }
      }
      auto &list = kind == 0 ? c.inserts : kind == 1 ? c.removals : c.lookups;
      const bool duplicate = std::any_of(
        list.begin(),
        list.end(),
        [&op](const perf_container_opt &x)
        { return x.where == op.where && x.how == op.how && x.via == op.via; });
      if(kind == 0 && c.style.empty())
        c.style = e.how;
      if(!duplicate && list.size() < 32)
        list.push_back(op);
      if(
        kind == 1 && e.how == "unlink-middle" && e.location.base.empty() &&
        e.node.has_value())
      {
        middle[tag_name(*e.node)].push_back(op);
      }
    };
    for(const auto &e : entry.second.inserts)
      add(e, 0);
    for(const auto &e : entry.second.removes)
    {
      add(e, 1);
      // an unlinking from the middle of the list whose head the node was
      // loaded from (`head->next = old->next`)
      if(
        e.how == "unlink-middle" && !e.location.base.empty() &&
        e.location.base != e.location.key)
      {
        container_eventt b = e;
        b.location.key = e.location.base;
        add(b, 1);
      }
    }
  }
  // lookups, only in containers that are filled
  for(const auto &entry : facts)
  {
    const irep_idt &function = entry.first;
    for(const auto &e : entry.second.lookups)
    {
      const auto c = containers.find(alias_of(e.location.container()));
      if(c == containers.end() || c->second.lookups.size() >= 16)
        continue;
      perf_container_opt op;
      op.function = function;
      op.where = where(function, e.at);
      op.location = e.at->source_location();
      op.how = e.how;
      bool one_off = false;
      const auto evidence = evidence_of(function, e.at, one_off);
      if(!evidence.empty() && !evidence.front().evidence.setup)
      {
        op.frequency = evidence.front().evidence.kind;
        op.evidence = evidence.front().evidence.text;
      }
      else if(one_off)
        op.frequency = perf_instance_kindt::ONE_OFF;
      op.one_off = one_off;
      c->second.lookups.push_back(op);
    }
  }
  // caps in the callers of functions that insert: a cap in every caller
  // caps the insertion
  for(auto &c : containers)
  {
    for(auto &op : c.second.inserts)
    {
      const auto l = lifted.find(op.where);
      if(l == lifted.end())
        continue;
      for(const auto &caller : l->second)
      {
        if(caller.second.empty())
          ++op.uncapped_callers;
        else if(op.capped_callers.size() < 8)
          op.capped_callers.push_back(caller.first + ": " + caller.second);
      }
      if(
        op.cap.empty() && !op.capped_callers.empty() &&
        op.uncapped_callers == 0)
      {
        op.cap = "in every caller: " + op.capped_callers.front();
      }
    }
  }
  // a tail pointer to a link (`struct msg **tail = &head`): the
  // removals from the list it is assigned the address of
  for(auto &c : containers)
  {
    if(c.second.inserts.empty())
      continue;
    const auto a = assignments.find(c.first);
    if(a == assignments.end())
      continue;
    for(const auto &rhs : a->second)
    {
      const exprt &e = skip_typecast(rhs.second);
      if(e.id() != ID_address_of)
        continue;
      const exprt &o = skip_typecast(to_address_of_expr(e).object());
      std::string key;
      if(o.id() == ID_symbol)
      {
        const symbolt *g = lookup(to_symbol_expr(o).get_identifier());
        if(g != nullptr && g->is_static_lifetime)
          key = "global:" + perf_aspace_display_name(g->name);
      }
      else if(
        o.id() == ID_member &&
        to_member_expr(o).compound().type().id() == ID_struct_tag)
      {
        key = tag_name(to_struct_tag_type(to_member_expr(o).compound().type())
                         .get_identifier()) +
              "." + id2string(to_member_expr(o).get_component_name());
      }
      const auto h = containers.find(key);
      if(key.empty() || key == c.first || h == containers.end())
        continue;
      for(auto r : h->second.removals)
      {
        r.via = "the list of " + key + (r.via.empty() ? "" : ", " + r.via);
        auto &list = c.second.removals;
        const bool known = std::any_of(
          list.begin(),
          list.end(),
          [&r](const perf_container_opt &x)
          { return x.where == r.where && x.how == r.how && x.via == r.via; });
        if(!known && list.size() < 32)
          list.push_back(r);
      }
    }
  }
  for(auto &c : containers)
  {
    if(c.second.node.empty() || c.second.inserts.empty())
      continue;
    const auto m = middle.find(c.second.node);
    if(m == middle.end())
      continue;
    for(const auto &r : m->second)
    {
      if(c.second.removals.size() < 32)
        c.second.removals.push_back(r);
    }
  }
  // embedded list heads: a removal of an element through its member alone
  // (`iv_list_del(&e->list)`, keyed by the member) removes the element
  // from whichever container it was linked into; a removal that also gets
  // the container (`rb_erase(&e->node, &m->events)`) is that container's
  std::map<std::pair<std::string, std::string>, std::set<std::string>>
    removal_containers;
  for(const auto &c : containers)
  {
    for(const auto &r : c.second.removals)
      removal_containers[{r.where, r.via}].insert(c.first);
  }
  for(const auto &entry : linked_elements)
  {
    auto &list = containers[entry.first].removals;
    for(const auto &element : entry.second)
    {
      const auto h = containers.find(element);
      if(h == containers.end())
        continue;
      for(auto r : h->second.removals)
      {
        if(removal_containers[{r.where, r.via}].size() > 1)
          continue;
        r.via = "the element member " + element +
                (r.via.empty() ? std::string{} : ", " + r.via);
        const bool known = std::any_of(
          list.begin(),
          list.end(),
          [&r](const perf_container_opt &x)
          { return x.where == r.where && x.how == r.how && x.via == r.via; });
        if(!known && list.size() < 32)
          list.push_back(r);
      }
    }
  }
}

void perf_memory_analysist::make_layouts()
{
  perf_installed_headerst installed;
  if(
    !options.installed_headers.empty() &&
    !installed.load(options.installed_headers))
  {
    log.warning() << "perf-findings: cannot read installed headers from '"
                  << options.installed_headers << "'" << messaget::eom;
  }
  std::map<irep_idt, mp_integer> statics;
  for(const auto &entry : goto_model.symbol_table.symbols)
  {
    const symbolt &s = entry.second;
    if(s.is_static_lifetime && !s.is_type && s.type.id() == ID_array)
    {
      const array_typet &a = to_array_type(s.type);
      if(a.element_type().id() == ID_struct_tag)
      {
        const auto n = numeric_cast<mp_integer>(a.size());
        if(n.has_value())
          statics[to_struct_tag_type(a.element_type()).get_identifier()] += *n;
      }
    }
  }
  for(const auto &entry : goto_model.symbol_table.symbols)
  {
    const symbolt &s = entry.second;
    if(!s.is_type || s.is_macro || s.type.id() != ID_struct)
      continue;
    auto layout = perf_type_layout(s, ns, installed, tag_name(s.name));
    if(!layout.has_value())
      continue;
    const auto st = statics.find(s.name);
    if(st != statics.end())
      layout->static_instances = st->second;
    layouts.emplace(s.name, std::move(*layout));
  }
}

void perf_memory_analysist::compute_forks()
{
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!f.second.body_available() || forks)
      continue;
    for(auto t = f.second.body.instructions.begin();
        t != f.second.body.instructions.end();
        ++t)
    {
      if(!t->is_function_call())
        continue;
      const std::string name =
        perf_aspace_display_name(perf_callee_name(t->call_function()));
      if(name != "fork" && name != "vfork" && name != "__fork")
        continue;
      bool unused = false;
      const auto &e = evidence_of(f.first, t, unused);
      for(const auto &x : e)
      {
        if(
          x.evidence.kind == perf_instance_kindt::LOOP ||
          x.evidence.kind == perf_instance_kindt::EVENT_LOOP ||
          x.evidence.kind == perf_instance_kindt::PER_REQUEST)
        {
          forks = true;
          break;
        }
      }
      if(forks)
        break;
    }
  }
}

void perf_memory_analysist::prepare()
{
  collect();
  compute_generation_contexts();
  compute_wrappers();
  compute_summaries();
}

void perf_memory_analysist::run()
{
  prepare();
  read_client_loops();
  make_layouts();
  make_containers();
  make_sites();
  compute_forks();
  make_allocators();
  compute_long_running();
  log.status() << "perf-findings: memory facts: " << sites.size()
               << " allocation sites, " << wrappers.size() << " wrappers, "
               << layouts.size() << " struct types, " << containers.size()
               << " containers, " << trip_counts << " trip counts in "
               << trip_seconds << " s" << messaget::eom;
}

// Output

void perf_memory_analysist::output(std::ostream &out) const
{
  // sites
  std::map<irep_idt, std::map<std::string, std::size_t>> kinds_of;
  for(const auto &site : sites)
  {
    json_objectt j;
    j["fact"] = json_stringt{"site"};
    j["id"] = json_numbert{std::to_string(site.id)};
    j["function"] = json_stringt{perf_aspace_display_name(site.function)};
    j["at"] = json_stringt{site.location};
    j["allocator"] = json_stringt{site.allocator};
    j["family"] = json_stringt{as_string(site.family)};
    if(site.pool)
      j["pool"] = jsont::json_boolean(true);
    if(site.wrapper)
      j["wrapper"] = jsont::json_boolean(true);
    if(!site.in_wrapper.empty())
      j["inWrapper"] = json_stringt{site.in_wrapper};
    if(site.copy)
      j["copy"] = jsont::json_boolean(true);
    if(site.resize)
      j["resize"] = jsont::json_boolean(true);
    if(site.size.has_value())
      j["size"] = json_number(*site.size);
    if(!site.size_text.empty() && !site.size.has_value())
      j["sizeText"] = json_stringt{site.size_text};
    if(site.bytes.has_value())
      j["bytes"] = json_number(*site.bytes);
    if(site.tag.has_value())
    {
      j["tag"] = json_stringt{tag_name(*site.tag)};
      kinds_of[*site.tag][as_string(site.instance_kind())]++;
    }
    if(site.array)
      j["array"] = jsont::json_boolean(true);
    if(!site.count_text.empty())
      j["count"] = json_stringt{site.count_text};
    j["instances"] = json_stringt{as_string(site.instance_kind())};
    json_arrayt evidence;
    for(const auto &e : site.evidence)
    {
      json_objectt x;
      x["kind"] = json_stringt{as_string(e.kind)};
      x["text"] = json_stringt{e.text};
      if(e.depth != 0)
        x["depth"] = json_numbert{std::to_string(e.depth)};
      if(e.trip.has_value())
        x["trip"] = json_stringt{as_string(*e.trip)};
      if(!e.trip_text.empty())
        x["tripText"] = json_stringt{e.trip_text};
      if(e.clients != 0)
        x["clients"] = json_numbert{std::to_string(e.clients)};
      evidence.push_back(std::move(x));
    }
    if(!evidence.empty())
      j["evidence"] = std::move(evidence);
    if(site.one_off)
      j["oneOff"] = jsont::json_boolean(true);
    if(site.lazy)
      j["lazy"] = jsont::json_boolean(true);
    if(site.per_element)
      j["perElement"] = jsont::json_boolean(true);
    if(!site.pmax.empty())
    {
      json_arrayt p;
      for(const auto &x : site.pmax)
      {
        json_objectt o;
        o["source"] = json_stringt{x.source};
        o["in"] = json_stringt{x.in};
        o["via"] = json_stringt{x.via};
        p.push_back(std::move(o));
      }
      j["pmax"] = std::move(p);
      j["scope"] = json_stringt{site.scope};
    }
    j["lifetime"] = json_stringt{as_string(site.lifetime)};
    if(!site.pool_text.empty())
    {
      j["pool"] = json_stringt{as_string(site.pool_class)};
      j["poolText"] = json_stringt{site.pool_text};
    }
    json_arrayt stores;
    for(const auto &s : site.stores)
    {
      json_objectt x;
      x["kind"] = json_stringt{as_string(s.kind)};
      if(!s.key.empty())
        x["key"] = json_stringt{s.key};
      if(!s.root.empty())
        x["root"] = json_stringt{s.root};
      x["where"] = json_stringt{s.where};
      if(!s.via.empty())
        x["via"] = json_stringt{s.via};
      if(
        (s.kind == perf_memory_fatet::kindt::STORE ||
         s.kind == perf_memory_fatet::kindt::INSERT) &&
        !s.key.empty())
      {
        const auto c = containers.find(s.key);
        std::size_t removals = 0, paired = 0;
        if(c != containers.end())
        {
          for(const auto &r : c->second.removals)
          {
            ++removals;
            if(r.paired)
              ++paired;
          }
        }
        x["removals"] = json_numbert{std::to_string(removals)};
        if(paired != 0)
          x["pairedRemovals"] = json_numbert{std::to_string(paired)};
      }
      stores.push_back(std::move(x));
    }
    if(!stores.empty())
      j["stores"] = std::move(stores);
    out << one_line(j) << '\n';
  }
  // types
  std::map<irep_idt, std::size_t> site_counts;
  for(const auto &site : sites)
  {
    if(site.tag.has_value())
      ++site_counts[*site.tag];
  }
  for(const auto &entry : layouts)
  {
    const perf_type_layoutt &t = entry.second;
    const auto n = site_counts.find(entry.first);
    const std::size_t count = n == site_counts.end() ? 0 : n->second;
    if(t.padding == 0 && t.buffers.empty() && count == 0)
      continue;
    if(t.abi == perf_abi_statust::SYSTEM && count == 0)
      continue;
    json_objectt j;
    j["fact"] = json_stringt{"type"};
    j["tag"] = json_stringt{t.name};
    j["file"] = json_stringt{t.file};
    j["line"] = json_stringt{t.line};
    if(!t.tag_file.empty())
      j["tagFile"] = json_stringt{t.tag_file};
    j["size"] = json_number(t.size);
    j["align"] = json_number(t.align);
    j["padding"] = json_number(t.padding);
    if(t.tail_padding != 0)
      j["tailPadding"] = json_number(t.tail_padding);
    json_arrayt holes;
    for(const auto &h : t.holes)
    {
      json_objectt x;
      x["offset"] = json_number(h.offset);
      x["bytes"] = json_number(h.bytes);
      if(!h.after.empty())
        x["after"] = json_stringt{id2string(h.after)};
      holes.push_back(std::move(x));
    }
    if(!holes.empty())
      j["holes"] = std::move(holes);
    j["best"] = json_number(t.best);
    j["chunk"] =
      json_number(perf_allocated_bytes(perf_allocatort::GLIBC, t.size));
    j["chunkBest"] =
      json_number(perf_allocated_bytes(perf_allocatort::GLIBC, t.best));
    json_arrayt buffers;
    for(const auto &b : t.buffers)
    {
      json_objectt x;
      x["member"] = json_stringt{id2string(b.member)};
      x["offset"] = json_number(b.offset);
      x["bytes"] = json_number(b.bytes);
      buffers.push_back(std::move(x));
    }
    if(!buffers.empty())
    {
      j["buffers"] = std::move(buffers);
      j["bufferBytes"] = json_number(t.buffer_bytes);
    }
    if(t.bitfields)
      j["bitfields"] = jsont::json_boolean(true);
    if(t.packed)
      j["packed"] = jsont::json_boolean(true);
    if(t.flexible)
      j["flexible"] = jsont::json_boolean(true);
    if(t.cache_aligned)
      j["cacheAligned"] = jsont::json_boolean(true);
    j["abi"] = json_stringt{as_string(t.abi)};
    if(t.static_instances != 0)
      j["staticInstances"] = json_number(t.static_instances);
    j["sites"] = json_numbert{std::to_string(count)};
    const auto k = kinds_of.find(entry.first);
    if(k != kinds_of.end())
    {
      json_objectt x;
      for(const auto &kind : k->second)
        x[kind.first] = json_numbert{std::to_string(kind.second)};
      j["siteInstances"] = std::move(x);
    }
    out << one_line(j) << '\n';
  }
  // containers
  for(const auto &entry : containers)
  {
    const perf_containert &c = entry.second;
    json_objectt j;
    j["fact"] = json_stringt{"container"};
    j["key"] = json_stringt{c.key};
    j["root"] = json_stringt{c.root};
    if(!c.node.empty())
      j["node"] = json_stringt{c.node};
    if(!c.style.empty())
      j["style"] = json_stringt{c.style};
    const auto ops = [](const std::vector<perf_container_opt> &list)
    {
      json_arrayt a;
      for(const auto &op : list)
      {
        if(a.size() >= 8)
          break;
        json_objectt x;
        x["where"] = json_stringt{op.where};
        x["how"] = json_stringt{op.how};
        if(!op.via.empty())
          x["via"] = json_stringt{op.via};
        x["frequency"] = json_stringt{as_string(op.frequency)};
        if(op.one_off)
          x["oneOff"] = jsont::json_boolean(true);
        if(op.paired)
          x["paired"] = jsont::json_boolean(true);
        if(!op.cap.empty())
          x["cap"] = json_stringt{op.cap};
        if(op.evicts)
          x["evicts"] = jsont::json_boolean(true);
        if(op.guard != perf_removal_guardt::NONE)
          x["guard"] = json_stringt{as_string(op.guard)};
        if(!op.registration.empty())
          x["registration"] = json_stringt{op.registration};
        if(!op.key_text.empty())
          x["key"] = json_stringt{op.key_text};
        if(op.constant_key)
          x["constantKey"] = jsont::json_boolean(true);
        if(!op.capped_callers.empty())
        {
          json_arrayt callers;
          for(const auto &c : op.capped_callers)
            callers.push_back(json_stringt{c});
          x["cappedCallers"] = std::move(callers);
          x["uncappedCallers"] =
            json_numbert{std::to_string(op.uncapped_callers)};
        }
        a.push_back(std::move(x));
      }
      return a;
    };
    j["insertCount"] = json_numbert{std::to_string(c.inserts.size())};
    j["removalCount"] = json_numbert{std::to_string(c.removals.size())};
    if(!c.inserts.empty())
      j["inserts"] = ops(c.inserts);
    if(!c.removals.empty())
      j["removals"] = ops(c.removals);
    if(!c.lookups.empty())
      j["lookups"] = ops(c.lookups);
    if(!c.generic.empty())
      j["generic"] = json_stringt{c.generic};
    out << one_line(j) << '\n';
  }
  // allocators
  for(const auto &a : allocators)
  {
    json_objectt j;
    j["fact"] = json_stringt{"allocator"};
    j["function"] = json_stringt{perf_aspace_display_name(a.function)};
    j["at"] = json_stringt{a.location};
    j["instances"] = json_stringt{as_string(a.instance_kind())};
    json_arrayt evidence;
    for(const auto &e : a.evidence)
    {
      json_objectt x;
      x["kind"] = json_stringt{as_string(e.kind)};
      x["text"] = json_stringt{e.text};
      evidence.push_back(std::move(x));
    }
    if(!evidence.empty())
      j["evidence"] = std::move(evidence);
    j["limitSource"] = json_stringt{a.limit_source};
    if(a.limit.has_value())
      j["limit"] = json_number(*a.limit);
    j["limitText"] = json_stringt{a.limit_text};
    json_arrayt pools;
    for(const auto &p : a.pools)
      pools.push_back(json_stringt{p});
    if(!pools.empty())
      j["pools"] = std::move(pools);
    out << one_line(j) << '\n';
  }
  json_objectt m;
  m["fact"] = json_stringt{"model"};
  m["library"] = jsont::json_boolean(library);
  m["forksPerConnection"] = jsont::json_boolean(forks);
  m["longRunning"] = jsont::json_boolean(long_running);
  if(!allocators.empty())
    m["allocators"] = json_numbert{std::to_string(allocators.size())};
  m["sites"] = json_numbert{std::to_string(sites.size())};
  m["types"] = json_numbert{std::to_string(layouts.size())};
  m["containers"] = json_numbert{std::to_string(containers.size())};
  m["wrappers"] = json_numbert{std::to_string(wrappers.size())};
  m["summaries"] = json_numbert{std::to_string(summaries.size())};
  out << one_line(m) << '\n';
}

// The public interface

perf_memory_factst::perf_memory_factst(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const perf_function_pointerst &function_pointers,
  const perf_summary_databaset &database,
  const std::optional<std::set<irep_idt>> &exported,
  const perf_memory_facts_optionst &options,
  messaget &log)
  : analysis{std::make_unique<perf_memory_analysist>(
      goto_model,
      ns,
      function_pointers,
      database,
      exported,
      options,
      log)}
{
  analysis->run();
}

perf_memory_factst::~perf_memory_factst() = default;

const std::vector<perf_allocation_sitet> &perf_memory_factst::sites() const
{
  return analysis->sites;
}

std::vector<const perf_allocation_sitet *>
perf_memory_factst::sites_of(const irep_idt &tag) const
{
  std::vector<const perf_allocation_sitet *> result;
  for(const auto &s : analysis->sites)
  {
    if(s.tag.has_value() && *s.tag == tag)
      result.push_back(&s);
  }
  return result;
}

const std::map<irep_idt, perf_type_layoutt> &perf_memory_factst::layouts() const
{
  return analysis->layouts;
}

const perf_type_layoutt *perf_memory_factst::layout(const irep_idt &tag) const
{
  const auto entry = analysis->layouts.find(tag);
  return entry == analysis->layouts.end() ? nullptr : &entry->second;
}

const std::map<std::string, perf_containert> &
perf_memory_factst::containers() const
{
  return analysis->containers;
}

const perf_containert *
perf_memory_factst::container(const std::string &key) const
{
  const auto entry = analysis->containers.find(key);
  return entry == analysis->containers.end() ? nullptr : &entry->second;
}

bool perf_memory_factst::program() const
{
  return !analysis->library;
}

bool perf_memory_factst::forks_per_connection() const
{
  return analysis->forks;
}

bool perf_memory_factst::long_running() const
{
  return analysis->long_running;
}

const std::vector<perf_allocator_objectt> &
perf_memory_factst::allocators() const
{
  return analysis->allocators;
}

std::optional<source_locationt>
perf_memory_factst::function_location(const irep_idt &function) const
{
  return analysis->function_location(function);
}

void perf_memory_factst::output(std::ostream &out) const
{
  analysis->output(out);
}

void perf_memory_factst::compute_trip_count(std::size_t site)
{
  analysis->compute_trip_count(site);
}

void perf_memory_summaries(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const perf_function_pointerst &function_pointers,
  const perf_summary_databaset &database,
  std::map<irep_idt, function_summaryt> &summaries)
{
  null_message_handlert null;
  messaget log{null};
  const std::optional<std::set<irep_idt>> exported;
  const perf_memory_facts_optionst options;
  perf_memory_analysist analysis{
    goto_model, ns, function_pointers, database, exported, options, log};
  analysis.prepare();
  for(auto &entry : analysis.summaries)
  {
    const auto s = summaries.find(entry.first);
    if(s != summaries.end())
      s->second.memory_ops = std::move(entry.second);
  }
}
