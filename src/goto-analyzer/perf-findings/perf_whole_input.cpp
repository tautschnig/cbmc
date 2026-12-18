/*******************************************************************\

Module: Performance findings: whole input held for one forward pass

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings, class M1r: the whole input is read into memory and
/// processed in one forward pass (see perf_whole_input.h).

#include "perf_whole_input.h"

#include <util/arith_tools.h>
#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/json.h>
#include <util/message.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/simplify_expr.h>
#include <util/std_expr.h>
#include <util/std_types.h>
#include <util/string_constant.h>
#include <util/symbol.h>

#include <goto-programs/goto_model.h>

#include <analyses/natural_loops.h>
#include <langapi/language_util.h>

#include "perf_address_space.h"
#include "perf_detector.h"
#include "perf_findings.h"
#include "perf_function_context.h"
#include "perf_gating.h"
#include "perf_input.h"
#include "perf_rust.h"
#include "perf_summary.h"
#include "perf_util.h"

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <sstream>
#include <tuple>

namespace
{
using targett = goto_programt::const_targett;

/// How a read-all operation is recognised.
enum class read_kindt
{
  /// A library function that returns the whole input (table).
  PRIMITIVE,
  /// A heap allocation and a read of the size of the file.
  FILE_SIZE,
  /// A loop that appends what it reads to a buffer it grows, until the end
  /// of the input.
  READ_LOOP,
  /// A mapping of the whole file (`mmap`, `g_mapped_file_new`).
  MAP,
  /// A function of the model that returns such a buffer.
  HELPER
};

std::string as_string(read_kindt kind)
{
  switch(kind)
  {
  case read_kindt::PRIMITIVE:
    return "read-all";
  case read_kindt::FILE_SIZE:
    return "file-size";
  case read_kindt::READ_LOOP:
    return "read-loop";
  case read_kindt::MAP:
    return "map";
  case read_kindt::HELPER:
    return "helper";
  }
  return "read-all";
}

/// A read-all primitive of the table.
struct primitivet
{
  /// The argument the buffer is written to, or nothing for the result.
  std::optional<std::size_t> buffer;
  /// The argument that names or holds the input.
  std::size_t source = 0;
  /// A file mapping rather than a heap buffer.
  bool map = false;
};

/// The read-all primitives, by the names of name_oft (C and GLib names,
/// Rust std paths without the crate, JVM classes and methods).
const std::map<std::string, primitivet> &read_all_primitives()
{
  // clang-format off
  static const std::map<std::string, primitivet> table{
    // gnulib read-file.h
    {"read_file", {{}, 0}}, {"fread_file", {{}, 0}},
    // git's strbuf
    {"strbuf_read", {0, 1}}, {"strbuf_read_file", {0, 1}},
    // GLib and GIO
    {"g_file_get_contents", {1, 0}}, {"g_file_load_contents", {2, 0}},
    {"g_file_load_contents_finish", {2, 0}}, {"g_file_load_bytes", {{}, 0}},
    {"g_mapped_file_new", {{}, 0, true}},
    {"g_mapped_file_new_from_fd", {{}, 0, true}},
    // Rust std
    {"fs::read_to_string", {{}, 0}}, {"fs::read", {{}, 0}},
    {"io::read_to_string", {{}, 0}},
    {"io::Read::read_to_end", {1, 0}}, {"io::Read::read_to_string", {1, 0}},
    // JDK
    {"java.nio.file.Files.readAllBytes", {{}, 0}},
    {"java.nio.file.Files.readAllLines", {{}, 0}},
    {"java.nio.file.Files.readString", {{}, 0}},
    {"java.io.InputStream.readAllBytes", {{}, 0}},
    // Apache Commons IO
    {"org.apache.commons.io.IOUtils.toByteArray", {{}, 0}},
    {"org.apache.commons.io.IOUtils.toString", {{}, 0}},
    {"org.apache.commons.io.IOUtils.readLines", {{}, 0}},
    {"org.apache.commons.io.IOUtils.toCharArray", {{}, 0}},
    {"org.apache.commons.io.FileUtils.readFileToString", {{}, 0}},
    {"org.apache.commons.io.FileUtils.readFileToByteArray", {{}, 0}},
    {"org.apache.commons.io.FileUtils.readLines", {{}, 0}},
    // Guava
    {"com.google.common.io.Files.toByteArray", {{}, 0}},
    {"com.google.common.io.Files.toString", {{}, 0}},
    {"com.google.common.io.Files.readLines", {{}, 0}},
    {"com.google.common.io.ByteStreams.toByteArray", {{}, 0}},
    {"com.google.common.io.CharStreams.toString", {{}, 0}},
    {"com.google.common.io.CharStreams.readLines", {{}, 0}},
    // Kotlin
    {"kotlin.io.FilesKt.readText", {{}, 0}},
    {"kotlin.io.FilesKt.readBytes", {{}, 0}},
    {"kotlin.io.FilesKt.readLines", {{}, 0}},
    {"kotlin.io.FilesKt__FileReadWriteKt.readText", {{}, 0}},
    {"kotlin.io.FilesKt__FileReadWriteKt.readBytes", {{}, 0}},
    {"kotlin.io.FilesKt__FileReadWriteKt.readLines", {{}, 0}},
    {"kotlin.io.TextStreamsKt.readText", {{}, 0}},
    {"kotlin.io.TextStreamsKt.readLines", {{}, 0}},
    {"kotlin.io.ByteStreamsKt.readBytes", {{}, 0}},
  };
  // clang-format on
  return table;
}

/// \return the read-all primitive named \p name: the table, Rust's
///   `Read::read_to_end` and `read_to_string` of any reader, and the JDK's
///   `readAllBytes` of any input stream
std::optional<primitivet> read_all_primitive(const std::string &name)
{
  const auto entry = read_all_primitives().find(name);
  if(entry != read_all_primitives().end())
    return entry->second;
  auto ends_with = [&name](const std::string &suffix)
  {
    return name.size() >= suffix.size() &&
           name.compare(name.size() - suffix.size(), suffix.size(), suffix) ==
             0;
  };
  if(
    name.find("io::Read>") != std::string::npos &&
    (ends_with("::read_to_end") || ends_with("::read_to_string")))
  {
    return primitivet{1, 0};
  }
  if(name.find("Stream.readAllBytes") != std::string::npos)
    return primitivet{{}, 0};
  return {};
}

/// Heap allocation functions (the result is a new block).
bool is_allocation(const std::string &name)
{
  // clang-format off
  static const std::set<std::string> names{
    "malloc", "calloc", "xmalloc", "xcalloc", "xzalloc", "xnmalloc",
    "ximalloc", "xicalloc", "g_malloc", "g_malloc0", "g_malloc_n",
    "g_malloc0_n", "g_try_malloc", "g_try_malloc0", "xmlMalloc",
    "xmlMallocAtomic", "emalloc", "safe_malloc", "OPENSSL_malloc",
    "CRYPTO_malloc", "zalloc", "xmallocz", "talloc_size", "apr_palloc",
    "apr_pcalloc", "mem_alloc", "sqlite3_malloc", "sqlite3_malloc64"};
  // clang-format on
  return names.count(name) != 0;
}

/// Reallocation functions (argument 0 is the block that grows).
bool is_reallocation(const std::string &name)
{
  // clang-format off
  static const std::set<std::string> names{
    "realloc", "reallocarray", "xrealloc", "xnrealloc", "x2realloc",
    "x2nrealloc", "xpalloc", "xreallocarray", "g_realloc", "g_realloc_n",
    "g_try_realloc", "g_try_realloc_n", "xmlRealloc", "erealloc",
    "rpl_realloc", "safe_realloc", "OPENSSL_realloc", "CRYPTO_realloc",
    "ireallocarray", "xirealloc", "sqlite3_realloc", "sqlite3_realloc64",
    "talloc_realloc_size", "_talloc_realloc"};
  // clang-format on
  return names.count(name) != 0;
}

/// A read function: the argument it writes to, the arguments of its size
/// (their product), and the argument of its stream or descriptor; the data
/// is the result if \p dest is not set (getc).
struct read_functiont
{
  std::optional<std::size_t> dest;
  std::vector<std::size_t> size;
  std::optional<std::size_t> stream;
  /// The data is a line or chunk in a buffer that the function owns or
  /// reuses (getline, fgets): appended elsewhere to be kept.
  bool line = false;
};

const std::map<std::string, read_functiont> &read_functions()
{
  // clang-format off
  static const std::map<std::string, read_functiont> table{
    {"read", {1, {2}, 0}}, {"__read_chk", {1, {2}, 0}},
    {"pread", {1, {2}, 0}}, {"pread64", {1, {2}, 0}},
    {"__pread_chk", {1, {2}, 0}}, {"__pread64_chk", {1, {2}, 0}},
    {"safe_read", {1, {2}, 0}}, {"full_read", {1, {2}, 0}},
    {"fread", {0, {1, 2}, 3}}, {"fread_unlocked", {0, {1, 2}, 3}},
    {"__fread_chk", {0, {2, 3}, 4}}, {"__fread_unlocked_chk", {0, {2, 3}, 4}},
    {"recv", {1, {2}, 0}}, {"__recv_chk", {1, {2}, 0}},
    {"recvfrom", {1, {2}, 0}}, {"__recvfrom_chk", {1, {2}, 0}},
    {"gzread", {1, {2}, 0}}, {"gzfread", {0, {1, 2}, 3}},
    {"BZ2_bzread", {1, {2}, 0}}, {"BZ2_bzRead", {2, {3}, 1}},
    {"BIO_read", {1, {2}, 0}}, {"SSL_read", {1, {2}, 0}},
    {"gnutls_record_recv", {1, {2}, 0}},
    {"g_input_stream_read", {1, {2}, 0}},
    {"g_input_stream_read_all", {1, {2}, 0}},
    {"g_io_channel_read_chars", {1, {2}, 0}},
    {"apr_file_read", {1, {}, 0}}, {"apr_socket_recv", {1, {}, 0}},
    {"fgetc", {{}, {}, 0}}, {"getc", {{}, {}, 0}}, {"_IO_getc", {{}, {}, 0}},
    {"getc_unlocked", {{}, {}, 0}}, {"fgetc_unlocked", {{}, {}, 0}},
    {"getchar", {{}, {}, {}}}, {"getchar_unlocked", {{}, {}, {}}},
    {"fgetwc", {{}, {}, 0}}, {"getwc", {{}, {}, 0}}, {"gzgetc", {{}, {}, 0}},
    {"fgets", {0, {1}, 2, true}}, {"fgets_unlocked", {0, {1}, 2, true}},
    {"__fgets_chk", {0, {2}, 3, true}},
    {"__fgets_unlocked_chk", {0, {2}, 3, true}},
    {"gzgets", {1, {2}, 0, true}},
    {"getline", {0, {}, 2, true}}, {"getdelim", {0, {}, 3, true}},
    {"__getdelim", {0, {}, 3, true}},
  };
  // clang-format on
  return table;
}

/// Calls that append data to a container that grows: the container
/// argument and the data argument.
const std::map<std::string, std::pair<std::size_t, std::size_t>> &appends()
{
  // clang-format off
  static const std::map<std::string, std::pair<std::size_t, std::size_t>>
    table{
      {"g_string_append", {0, 1}}, {"g_string_append_len", {0, 1}},
      {"g_string_append_c", {0, 1}}, {"g_string_append_unichar", {0, 1}},
      {"g_byte_array_append", {0, 1}}, {"g_array_append_vals", {0, 1}},
      {"obstack_grow", {0, 1}}, {"obstack_grow0", {0, 1}},
      {"_obstack_grow", {0, 1}}, {"obstack_1grow", {0, 1}},
      {"strbuf_add", {0, 1}}, {"strbuf_addstr", {0, 1}},
      {"strbuf_addch", {0, 1}}, {"strbuf_addbuf", {0, 1}},
      {"ds_put_buffer", {0, 1}}, {"ds_put_cstr", {0, 1}},
      {"ds_put_char", {0, 1}}, {"buf_append", {0, 1}},
      {"apr_brigade_write", {0, 3}}};
  // clang-format on
  return table;
}

/// What a library function does with a pointer into the buffer.
enum class usaget
{
  /// Returns a position in the buffer at or after its argument (searches,
  /// tokenisers).
  SEARCH,
  /// Returns the length of what its argument points to: not a pass.
  LENGTH,
  /// Reads a few bytes and returns a value (conversions, comparisons).
  READ,
  /// Copies from its argument (a piece of the buffer).
  COPY,
  /// Reads the whole of what it is given (output, digests): one pass if it
  /// is not in a loop.
  CONSUME,
  /// Sorts or searches the buffer with random access.
  RANDOM,
  /// Stores the pointer in a container (arguments after the first).
  RETAIN,
  /// Releases the buffer.
  FREE,
  /// Keeps the buffer it is given for later reads at any position (a
  /// FreeType memory face, a poppler document from bytes, a memory
  /// stream): the input is needed as a whole.
  KEEP,
  /// Returns a pointer to the data of its argument (a view of the same
  /// buffer, not a read).
  VIEW,
  /// Starts a pass over its argument (an iterator or a stream of a JVM
  /// collection, Rust's lines and chars): one pass, the iterations follow.
  ITERATE
};

/// \return the usage of library function \p name (as name_oft gives it)
std::optional<usaget> library_usage(const std::string &name)
{
  // clang-format off
  static const std::map<std::string, usaget> table{
    {"memchr", usaget::SEARCH}, {"memrchr", usaget::SEARCH},
    {"rawmemchr", usaget::SEARCH}, {"strchr", usaget::SEARCH},
    {"strrchr", usaget::SEARCH}, {"strchrnul", usaget::SEARCH},
    {"strstr", usaget::SEARCH}, {"strcasestr", usaget::SEARCH},
    {"memmem", usaget::SEARCH}, {"strpbrk", usaget::SEARCH},
    {"strtok", usaget::SEARCH}, {"strtok_r", usaget::SEARCH},
    {"__strtok_r", usaget::SEARCH}, {"strsep", usaget::SEARCH},
    {"index", usaget::SEARCH}, {"rindex", usaget::SEARCH},
    {"g_strstr_len", usaget::SEARCH}, {"g_strrstr", usaget::SEARCH},
    {"g_utf8_strchr", usaget::SEARCH}, {"g_utf8_find_next_char",
                                         usaget::SEARCH},
    {"g_utf8_offset_to_pointer", usaget::SEARCH},
    {"g_strchug", usaget::SEARCH}, {"g_strstrip", usaget::SEARCH},
    {"strlen", usaget::LENGTH}, {"strnlen", usaget::LENGTH},
    {"strspn", usaget::LENGTH}, {"strcspn", usaget::LENGTH},
    {"wcslen", usaget::LENGTH}, {"g_utf8_strlen", usaget::LENGTH},
    {"g_bytes_get_size", usaget::LENGTH},
    {"g_mapped_file_get_length", usaget::LENGTH},
    {"strtol", usaget::READ}, {"strtoul", usaget::READ},
    {"strtoll", usaget::READ}, {"strtoull", usaget::READ},
    {"strtod", usaget::READ}, {"strtof", usaget::READ},
    {"strtold", usaget::READ}, {"strtoimax", usaget::READ},
    {"strtoumax", usaget::READ}, {"__isoc23_strtol", usaget::READ},
    {"__isoc23_strtoul", usaget::READ}, {"__isoc23_strtoll", usaget::READ},
    {"__isoc23_strtoull", usaget::READ}, {"atoi", usaget::READ},
    {"atol", usaget::READ}, {"atoll", usaget::READ}, {"atof", usaget::READ},
    {"g_ascii_strtoll", usaget::READ}, {"g_ascii_strtoull", usaget::READ},
    {"g_ascii_strtod", usaget::READ}, {"sscanf", usaget::READ},
    {"__isoc99_sscanf", usaget::READ}, {"__isoc23_sscanf", usaget::READ},
    {"strcmp", usaget::READ}, {"strncmp", usaget::READ},
    {"strcasecmp", usaget::READ}, {"strncasecmp", usaget::READ},
    {"memcmp", usaget::READ}, {"bcmp", usaget::READ},
    {"g_str_has_prefix", usaget::READ}, {"g_str_has_suffix", usaget::READ},
    {"g_ascii_strncasecmp", usaget::READ}, {"g_str_equal", usaget::READ},
    {"g_strcmp0", usaget::READ}, {"isspace", usaget::READ},
    {"memcpy", usaget::COPY}, {"memmove", usaget::COPY},
    {"__memcpy_chk", usaget::COPY}, {"__memmove_chk", usaget::COPY},
    {"strcpy", usaget::COPY}, {"strncpy", usaget::COPY},
    {"__strcpy_chk", usaget::COPY}, {"__strncpy_chk", usaget::COPY},
    {"strcat", usaget::COPY}, {"strncat", usaget::COPY},
    {"__strcat_chk", usaget::COPY}, {"__strncat_chk", usaget::COPY},
    {"stpcpy", usaget::COPY}, {"__stpcpy_chk", usaget::COPY},
    {"memset", usaget::COPY}, {"__memset_chk", usaget::COPY},
    {"__builtin___memset_chk", usaget::COPY},
    {"__builtin___memcpy_chk", usaget::COPY},
    {"__builtin___memmove_chk", usaget::COPY},
    {"__builtin___strcpy_chk", usaget::COPY},
    {"__builtin___strncpy_chk", usaget::COPY},
    {"__builtin___strcat_chk", usaget::COPY},
    {"__builtin___strncat_chk", usaget::COPY},
    {"__builtin___stpcpy_chk", usaget::COPY}, {"bzero", usaget::COPY},
    {"explicit_bzero", usaget::COPY},
    {"strdup", usaget::COPY}, {"strndup", usaget::COPY},
    {"xstrdup", usaget::COPY}, {"xstrndup", usaget::COPY},
    {"xmemdup", usaget::COPY}, {"g_strdup", usaget::COPY},
    {"g_strndup", usaget::COPY}, {"g_memdup", usaget::COPY},
    {"g_memdup2", usaget::COPY}, {"g_string_new", usaget::COPY},
    {"g_string_new_len", usaget::COPY}, {"g_string_append", usaget::COPY},
    {"g_string_append_len", usaget::COPY}, {"strlcpy", usaget::COPY},
    {"strlcat", usaget::COPY}, {"g_strlcpy", usaget::COPY},
    {"fwrite", usaget::CONSUME}, {"fwrite_unlocked", usaget::CONSUME},
    {"write", usaget::CONSUME}, {"send", usaget::CONSUME},
    {"full_write", usaget::CONSUME}, {"safe_write", usaget::CONSUME},
    {"fputs", usaget::CONSUME}, {"fputs_unlocked", usaget::CONSUME},
    {"puts", usaget::CONSUME}, {"gzwrite", usaget::CONSUME},
    {"BIO_write", usaget::CONSUME}, {"SSL_write", usaget::CONSUME},
    {"g_output_stream_write", usaget::CONSUME},
    {"g_output_stream_write_all", usaget::CONSUME},
    {"MD5_Update", usaget::CONSUME}, {"SHA1_Update", usaget::CONSUME},
    {"SHA256_Update", usaget::CONSUME}, {"SHA512_Update", usaget::CONSUME},
    {"EVP_DigestUpdate", usaget::CONSUME},
    {"g_checksum_update", usaget::CONSUME}, {"crc32", usaget::CONSUME},
    {"adler32", usaget::CONSUME}, {"printf", usaget::CONSUME},
    {"fprintf", usaget::CONSUME}, {"dprintf", usaget::CONSUME},
    {"__printf_chk", usaget::CONSUME}, {"__fprintf_chk", usaget::CONSUME},
    {"g_print", usaget::CONSUME}, {"g_printerr", usaget::CONSUME},
    {"g_printf", usaget::CONSUME}, {"g_fprintf", usaget::CONSUME},
    {"g_file_set_contents", usaget::CONSUME},
    {"g_markup_parse_context_parse", usaget::CONSUME},
    {"qsort", usaget::RANDOM}, {"qsort_r", usaget::RANDOM},
    {"bsearch", usaget::RANDOM}, {"lfind", usaget::RANDOM},
    {"lsearch", usaget::RANDOM}, {"g_qsort_with_data", usaget::RANDOM},
    {"FT_New_Memory_Face", usaget::KEEP}, {"FT_Open_Face", usaget::KEEP},
    {"poppler_document_new_from_bytes", usaget::KEEP},
    {"poppler_document_new_from_data", usaget::KEEP},
    {"g_memory_input_stream_new_from_data", usaget::KEEP},
    {"g_memory_input_stream_new_from_bytes", usaget::KEEP},
    {"camel_stream_mem_new_with_buffer", usaget::KEEP},
    {"fmemopen", usaget::KEEP}, {"xmlReadMemory", usaget::KEEP},
    {"g_utf8_validate", usaget::CONSUME},
    {"g_utf8_validate_len", usaget::CONSUME},
    {"g_hash_table_insert", usaget::RETAIN},
    {"g_hash_table_replace", usaget::RETAIN},
    {"g_hash_table_add", usaget::RETAIN}, {"g_ptr_array_add", usaget::RETAIN},
    {"g_ptr_array_insert", usaget::RETAIN},
    {"g_list_append", usaget::RETAIN}, {"g_list_prepend", usaget::RETAIN},
    {"g_list_insert", usaget::RETAIN},
    {"g_list_insert_sorted", usaget::RETAIN},
    {"g_slist_append", usaget::RETAIN}, {"g_slist_prepend", usaget::RETAIN},
    {"g_slist_insert", usaget::RETAIN},
    {"g_queue_push_head", usaget::RETAIN},
    {"g_queue_push_tail", usaget::RETAIN}, {"g_tree_insert", usaget::RETAIN},
    {"g_tree_replace", usaget::RETAIN}, {"tsearch", usaget::RETAIN},
    {"hsearch", usaget::RETAIN}, {"g_sequence_append", usaget::RETAIN},
    {"free", usaget::FREE}, {"g_free", usaget::FREE},
    {"g_free_sized", usaget::FREE}, {"g_clear_pointer", usaget::FREE},
    {"xfree", usaget::FREE}, {"cfree", usaget::FREE},
    {"munmap", usaget::FREE}, {"g_mapped_file_unref", usaget::FREE},
    {"g_mapped_file_free", usaget::FREE}, {"g_bytes_unref", usaget::FREE},
    {"g_byte_array_unref", usaget::FREE}, {"strbuf_release", usaget::FREE},
    {"g_mapped_file_get_contents", usaget::VIEW},
    {"g_bytes_get_data", usaget::VIEW}, {"g_string_free", usaget::VIEW},
    {"g_byte_array_free", usaget::VIEW}, {"strbuf_detach", usaget::VIEW},
    {"g_bytes_new_take", usaget::VIEW}, {"g_bytes_new_static", usaget::VIEW},
    {"g_bytes_new_with_free_func", usaget::VIEW},
    {"g_strsplit", usaget::VIEW}, {"g_strsplit_set", usaget::VIEW},
    // JVM (perf_jvm's lowering and JDK methods, by method name)
    {"iterator", usaget::ITERATE}, {"listIterator", usaget::ITERATE},
    {"forEach", usaget::ITERATE}, {"stream", usaget::ITERATE},
    {"spliterator", usaget::ITERATE}, {"lines", usaget::ITERATE},
    {"chars", usaget::ITERATE}, {"codePoints", usaget::ITERATE},
    {"size", usaget::LENGTH}, {"length", usaget::LENGTH},
    {"isEmpty", usaget::LENGTH}, {"sort", usaget::RANDOM},
    {"binarySearch", usaget::RANDOM}, {"subList", usaget::RANDOM},
    {"split", usaget::VIEW}, {"toCharArray", usaget::VIEW},
    {"getBytes", usaget::VIEW}, {"trim", usaget::VIEW},
    {"strip", usaget::VIEW},
    // Rust std (perf_rust_std_name, last component)
    {"read_line", usaget::READ}, {"split_whitespace", usaget::ITERATE},
    {"split_terminator", usaget::ITERATE}, {"char_indices", usaget::ITERATE},
    {"bytes", usaget::ITERATE}, {"split_ascii_whitespace", usaget::ITERATE},
    {"deref", usaget::VIEW}, {"as_str", usaget::VIEW},
    {"as_bytes", usaget::VIEW}, {"as_slice", usaget::VIEW},
    {"unwrap", usaget::VIEW}, {"expect", usaget::VIEW},
    {"into_iter", usaget::VIEW}, {"iter", usaget::VIEW},
    {"next", usaget::READ}, {"as_ref", usaget::VIEW},
    {"from_utf8", usaget::VIEW}, {"from_utf8_lossy", usaget::VIEW},
    {"len", usaget::LENGTH}, {"is_empty", usaget::LENGTH},
    {"sort_unstable", usaget::RANDOM}, {"binary_search", usaget::RANDOM},
    {"collect", usaget::RETAIN}, {"drop_in_place", usaget::FREE},
    {"drop_glue", usaget::FREE}, {"drop", usaget::FREE},
  };
  // clang-format on
  const auto entry = table.find(name);
  if(entry != table.end())
    return entry->second;
  return {};
}

/// The origins of an input.
enum class origint
{
  /// A socket (`socket`, `accept`).
  NETWORK = 0,
  /// Standard input.
  STANDARD_INPUT,
  /// A name from the command line.
  COMMAND_LINE,
  /// A name read from the input.
  INPUT,
  /// A directory entry (`readdir`).
  DIRECTORY,
  /// A parameter of an exported function or of a function with unknown
  /// callers.
  PARAMETER,
  /// The output of a process (`popen`).
  PROCESS,
  /// Not known.
  UNKNOWN,
  /// The environment (`getenv`).
  ENVIRONMENT,
  /// A string literal.
  CONSTANT
};

std::string as_string(origint origin)
{
  switch(origin)
  {
  case origint::NETWORK:
    return "network";
  case origint::STANDARD_INPUT:
    return "standard-input";
  case origint::COMMAND_LINE:
    return "command-line";
  case origint::INPUT:
    return "input";
  case origint::DIRECTORY:
    return "directory";
  case origint::PARAMETER:
    return "parameter";
  case origint::PROCESS:
    return "process";
  case origint::UNKNOWN:
    return "unknown";
  case origint::ENVIRONMENT:
    return "environment";
  case origint::CONSTANT:
    return "constant";
  }
  return "unknown";
}

/// Where an input comes from, as far as known.
struct sourcet
{
  std::set<origint> origins;
  /// Parameters of the function (unresolved).
  std::set<std::size_t> parameters;
  /// String literals (paths or parts of paths).
  std::set<std::string> literals;
  /// A few texts that say why.
  std::vector<std::string> evidence;

  /// Add origin \p o, with the text \p why (if not empty).
  void add(origint o, const std::string &why)
  {
    origins.insert(o);
    if(evidence.size() < 4 && !why.empty())
    {
      if(std::find(evidence.begin(), evidence.end(), why) == evidence.end())
        evidence.push_back(why);
    }
  }

  /// Add the origins, parameters, literals and texts of \p other.
  void join(const sourcet &other)
  {
    origins.insert(other.origins.begin(), other.origins.end());
    parameters.insert(other.parameters.begin(), other.parameters.end());
    for(const auto &l : other.literals)
    {
      if(literals.size() < 6)
        literals.insert(l);
    }
    for(const auto &e : other.evidence)
    {
      if(
        evidence.size() < 4 &&
        std::find(evidence.begin(), evidence.end(), e) == evidence.end())
      {
        evidence.push_back(e);
      }
    }
  }

  /// \return true if nothing is known
  bool empty() const
  {
    return origins.empty() && parameters.empty();
  }

  /// \return the origin that ranks highest (the largest plausible input)
  origint best() const
  {
    return origins.empty() ? origint::UNKNOWN : *origins.begin();
  }
};

/// \return the identifiers of the symbols in \p expr, sorted
std::set<irep_idt> symbols_of(const exprt &expr)
{
  const find_symbols_sett found = find_symbol_identifiers(expr);
  return std::set<irep_idt>{found.begin(), found.end()};
}

/// \return the words of \p text (perf_aspace_name_words)
std::vector<std::string> words(const std::string &text)
{
  return perf_aspace_name_words(text);
}

/// Words that say that a file holds configuration or system state.
bool is_config_word(const std::string &word)
{
  // clang-format off
  static const std::set<std::string> table{
    "conf", "config", "configuration", "cfg", "ini", "rc", "settings",
    "setting", "prefs", "preferences", "profile", "desktop", "theme",
    "keymap", "rules", "passwd", "shadow", "group", "hosts", "resolv",
    "services", "nsswitch", "locale", "mime", "defaults", "version",
    "status", "stat", "meminfo", "cpuinfo", "cmdline", "uevent", "pid",
    "lock", "proc", "sys", "etc", "dev", "options", "manifest",
    "credentials", "netrc", "cert", "pem", "key", "keys", "license",
    "template", "motd", "issue", "fstab", "mtab", "mounts", "release"};
  // clang-format on
  return table.count(word) != 0;
}

/// Words that say that a file holds data that can be large.
bool is_data_word(const std::string &word)
{
  // clang-format off
  static const std::set<std::string> table{
    "log", "logs", "journal", "archive", "tar", "zip", "gz", "gzip", "bz2",
    "bzip", "bzip2", "xz", "lzma", "zst", "zstd", "lz4", "cpio", "deb",
    "rpm", "iso", "img", "image", "pdf", "ps", "eps", "doc", "docx", "odt",
    "rtf", "tex", "csv", "tsv", "json", "xml", "html", "htm", "svg", "png",
    "jpg", "jpeg", "gif", "tif", "tiff", "bmp", "webp", "mbox", "mail",
    "maildir", "msg", "message", "patch", "diff", "dump", "core", "trace",
    "pcap", "packet", "capture", "db", "sql", "dat", "data", "input",
    "body", "upload", "video", "audio", "wav", "mp3", "mp4", "ogg", "flac",
    "font", "ttf", "otf", "pack", "bundle", "blob", "firmware", "rom",
    "elf", "object", "document", "book", "epub", "dataset", "corpus",
    "fasta", "fastq", "bam", "sam", "vcf", "genome", "sequence", "seq",
    "decompress", "compress", "uncompress", "inflate", "deflate", "encode",
    "decode", "convert", "filter", "sort", "hash", "digest", "checksum"};
  // clang-format on
  return table.count(word) != 0;
}

/// The uses of a buffer after it is read, in one function and the
/// functions it passes positions to.
struct usest
{
  /// One text per pass: the loops that read the buffer (the outermost loop
  /// that contains the reads and not the read-all), and the calls outside
  /// such loops that consume the whole buffer.
  std::vector<std::string> passes;
  /// The pass loops of the function itself (their headers).
  std::vector<targett> pass_loops;
  /// The buffer is read at all.
  bool reads = false;
  /// Why the uses are not one forward pass, if they are not.
  std::string random;
  std::string retained;
  std::string escapes;
  std::string repeated;
  /// Calls with unknown effects that are given a position.
  std::vector<std::string> assumed;
  /// Where the buffer is released.
  std::vector<std::string> frees;
  /// The buffer (or a position in it) is returned.
  bool returned = false;
  /// The buffer is stored through this pointer parameter.
  std::optional<std::size_t> out_parameter;

  /// Add the facts of a callee's uses; \p prefix names the callee.
  void join_flags(const usest &other, const std::string &prefix, bool start)
  {
    if(random.empty() && start && !other.random.empty())
      random = prefix + other.random;
    if(retained.empty() && !other.retained.empty())
      retained = prefix + other.retained;
    if(escapes.empty() && !other.escapes.empty())
      escapes = prefix + other.escapes;
    if(repeated.empty() && !other.repeated.empty())
      repeated = prefix + other.repeated;
    for(const auto &a : other.assumed)
    {
      if(assumed.size() < 4)
        assumed.push_back(a);
    }
    for(const auto &f : other.frees)
    {
      if(frees.size() < 3)
        frees.push_back(prefix + f);
    }
    reads |= other.reads;
  }
};

/// A read-all operation as seen in one function.
struct readt
{
  read_kindt kind = read_kindt::PRIMITIVE;
  /// The call: the primitive, the read, or the helper.
  targett site;
  /// READ_LOOP: the header of the loop that reads.
  std::optional<targett> producer;
  /// The variable that holds the buffer after the read.
  irep_idt buffer;
  /// The primitive, read function or helper.
  std::string primitive;
  /// What it reads from.
  sourcet source;
  /// The calls from this function to the read-all, for helpers.
  std::vector<std::string> chain;
  /// How the input is read, as text.
  std::string how;
  bool map = false;
  /// A comparison of the size with a constant.
  std::string cap;
  /// For helpers: the uses of the buffer inside the helper.
  usest inner;
};

/// A function of the model that returns a buffer with the whole input.
struct helpert
{
  /// The buffer is the result, or is stored through this parameter.
  std::optional<std::size_t> out;
  readt read;
};

/// The M1r detector: read-all operations, the input's origins and the uses
/// of the buffer (see perf_whole_input.h).
class m1r_analysist
{
public:
  /// \param goto_model: the model
  /// \param ns: its namespace
  /// \param exported: the functions the ELF file exports, if known
  /// \param jvm: the model was converted from JVM bytecode
  /// \param rust: the model was compiled from Rust by Kani
  m1r_analysist(
    const goto_modelt &goto_model,
    const namespacet &ns,
    const std::optional<std::set<irep_idt>> &exported,
    bool jvm,
    bool rust)
    : goto_model{goto_model}, ns{ns}, exported{exported}, jvm{jvm}, rust{rust}
  {
    collect();
  }

  /// Add the M1r findings of the model to \p findings and the read-all
  /// operations whose uses are not one forward pass to \p dropped.
  void findings(
    std::vector<perf_findingt> &findings,
    std::vector<perf_findingt> &dropped,
    messaget &log);

private:
  const goto_modelt &goto_model;
  const namespacet &ns;
  const std::optional<std::set<irep_idt>> &exported;
  const bool jvm;
  const bool rust;
  bool has_main = false;

  using sitest = std::vector<std::pair<irep_idt, targett>>;
  /// Direct call sites of each function.
  std::map<irep_idt, sitest> callers;
  /// Assignments to global variables (the whole variable or a part).
  std::map<irep_idt, sitest> global_writes;
  /// Assignments to struct members, by `tag.component`.
  std::map<std::string, sitest> member_writes;
  /// The natural loops of each function analysed.
  std::map<irep_idt, std::unique_ptr<natural_loopst>> loops_cache;
  /// The functions that return a whole-input buffer (helper).
  std::map<irep_idt, std::optional<helpert>> helpers;
  std::set<irep_idt> helpers_in_progress;
  /// The uses of each parameter that receives a position
  /// (uses_of_parameter).
  std::map<std::pair<irep_idt, std::size_t>, usest> parameter_uses;
  std::set<std::pair<irep_idt, std::size_t>> parameters_in_progress;
  /// name_of, cached.
  std::map<irep_idt, std::string> names;

  // the size gating of the pass loops (their trip counts)
  std::unique_ptr<perf_gatingt> gating;
  summariest no_summaries;
  perf_type_factst no_type_facts;
  std::map<irep_idt, std::unique_ptr<function_contextt>> contexts;

  /// Collect the call sites, the writes of globals and of members.
  void collect();
  /// \return the body of \p function, or null
  const goto_functiont *body_of(const irep_idt &function) const;
  /// \return the natural loops of \p function (which has a body)
  const natural_loopst &loops(const irep_idt &function);
  /// The name of \p function for the tables: C names without goto-cc's
  /// `$link` suffix, Rust std paths without generic arguments and crate,
  /// JVM `package.Class.method`.
  const std::string &name_of(const irep_idt &function);
  /// The last component of name_of.
  std::string method_of(const irep_idt &function);
  /// A function whose body is not analysed: no body, a primitive of the
  /// tables, or Rust's std.
  bool is_library(const irep_idt &function);
  /// \return \p expr of \p function as source text
  std::string text(const irep_idt &function, const exprt &expr) const
  {
    return from_expr(ns, function, expr);
  }
  /// \return the call \p call of \p function as source text
  std::string call_text(const irep_idt &function, targett call) const;
  /// \return the name of variable \p id in the source
  std::string variable(const irep_idt &id) const
  {
    const symbolt *symbol = nullptr;
    if(!ns.lookup(id, symbol) && !symbol->base_name.empty())
      return id2string(symbol->base_name);
    return perf_aspace_display_name(id);
  }
  /// \return `file:line` of \p t
  std::string where(targett t) const
  {
    return perf_aspace_location_text(t->source_location());
  }
  /// \return true if \p id is not a variable of static lifetime
  bool is_local(const irep_idt &id) const;
  /// \return the index of \p id among the parameters of \p function
  std::optional<std::size_t>
  parameter_index(const irep_idt &function, const irep_idt &id) const;
  /// The loops of \p function that contain \p t and iterate, outermost
  /// first.
  std::vector<targett> loops_of(const irep_idt &function, targett t);
  /// The outermost loop of \p function that contains \p t but not \p site
  /// (any loop if there is no site).
  std::optional<targett> pass_loop_of(
    const irep_idt &function,
    targett t,
    const std::optional<targett> &site);
  /// \return the location of the loop at \p header (its first instruction
  ///   with a line if the header has none)
  source_locationt loop_location(const irep_idt &function, targett header);

  /// \param function: the function in which \p expr is evaluated
  /// \param expr: a path, stream or descriptor
  /// \param depth: the depth of the resolution so far
  /// \param resolve_parameters: resolve parameters through the callers;
  ///   otherwise they are left as parameters (for helpers)
  /// \return where \p expr comes from
  sourcet origin(
    const irep_idt &function,
    const exprt &expr,
    std::size_t depth,
    bool resolve_parameters);
  /// origin of the variable \p id: its definitions, a global's writes, a
  /// parameter's callers
  sourcet origin_of_symbol(
    const irep_idt &function,
    const irep_idt &id,
    std::size_t depth,
    bool resolve_parameters);
  /// origin_of_symbol without the cache
  sourcet origin_of_symbol_uncached(
    const irep_idt &function,
    const irep_idt &id,
    std::size_t depth,
    bool resolve_parameters);
  /// origin of the result of \p call (or of the object it constructs)
  sourcet origin_of_call(
    const irep_idt &function,
    targett call,
    std::size_t depth,
    bool resolve_parameters);
  /// origin of parameter \p index of \p function
  sourcet origin_of_parameter(
    const irep_idt &function,
    std::size_t index,
    std::size_t depth,
    bool resolve_parameters);
  /// \p source with the parameters of the called function replaced by the
  /// origins of the call's arguments in \p function.
  sourcet map_source(
    const irep_idt &function,
    targett call,
    const sourcet &source,
    bool resolve_parameters);
  /// The variables whose origin is being computed (against cycles).
  std::set<std::pair<irep_idt, irep_idt>> origin_visited;
  /// origin_of_symbol, cached by function, variable and whether parameters
  /// are resolved.
  std::map<std::tuple<irep_idt, irep_idt, bool>, sourcet> origin_cache;
  /// The variables resolved for the current read-all, and the limit (the
  /// origin is unknown beyond it).
  std::size_t origin_steps = 0;
  static constexpr std::size_t origin_budget = 4000;

  /// \return true if \p expr of \p function is computed from the size of a
  ///   file (`st_size`, `ftell`, `lseek`)
  bool file_size(const irep_idt &function, const exprt &expr, std::size_t);
  /// \return true if \p function assigns a heap allocation to \p id
  bool allocated(const irep_idt &function, const irep_idt &id);
  /// \return a comparison of \p size with a constant cap, as text, or empty
  std::string cap_of(const irep_idt &function, const exprt &size);

  /// \param function: a function with a body
  /// \param summary: the read-alls are for a helper summary (parameters
  ///   are not resolved)
  /// \return the read-all operations in \p function
  std::vector<readt> own_reads(const irep_idt &function, bool summary);
  /// \return the read loop at \p header of \p function, if it is one
  std::optional<readt>
  read_loop(const irep_idt &function, targett header, bool summary);
  /// \return the read-all that \p function returns or stores through a
  ///   parameter, if any
  const std::optional<helpert> &helper(const irep_idt &function);

  /// \param function: a function with a body
  /// \param buffers: the variables that hold the buffer
  /// \param from: the instructions where its uses start
  /// \param excluded: instructions that are not uses (the read loop)
  /// \param site: the read-all; loops that contain it are not passes
  /// \param depth: the depth of callees analysed so far
  /// \return the uses of the buffer
  usest uses(
    const irep_idt &function,
    const std::set<irep_idt> &buffers,
    const std::vector<targett> &from,
    const std::set<unsigned> &excluded,
    const std::optional<targett> &site,
    std::size_t depth);
  /// \return the uses of the buffer of \p read in \p function
  usest uses_of(const irep_idt &function, const readt &read);
  /// \return the uses of the buffer that parameter \p index of \p function
  ///   points into
  const usest &
  uses_of_parameter(const irep_idt &function, std::size_t index, std::size_t);
  /// \return true if \p expr of \p function is computed from data read
  ///   through \p positions (an offset taken from the buffer)
  bool data_derived(
    const irep_idt &function,
    const exprt &expr,
    const std::set<irep_idt> &positions,
    std::set<irep_idt> &visited);

  /// \return the event loop around \p site (in \p function or its callers
  ///   up to 5 calls up) as text, or empty
  std::string per_request(const irep_idt &function, targett site);
  /// \return the size gating of the loop at \p header, if it was computed
  std::optional<perf_size_gatet>
  trip_count(const irep_idt &function, targett header);
};

/// \return the symbol that \p expr reaches memory through: the base of
///   pointer arithmetic, casts, address-of, members, indices and
///   dereferences
std::optional<irep_idt> root_of(const exprt &expr)
{
  const exprt *e = &expr;
  while(true)
  {
    if(e->id() == ID_typecast)
      e = &to_typecast_expr(*e).op();
    else if(e->id() == ID_symbol)
      return to_symbol_expr(*e).identifier();
    else if(e->id() == ID_plus || e->id() == ID_minus)
    {
      const exprt *next = nullptr;
      for(const auto &op : e->operands())
      {
        if(op.type().id() == ID_pointer)
        {
          next = &op;
          break;
        }
      }
      if(next == nullptr)
        return {};
      e = next;
    }
    else if(e->id() == ID_address_of)
      e = &to_address_of_expr(*e).object();
    else if(e->id() == ID_member)
      e = &to_member_expr(*e).compound();
    else if(e->id() == ID_index)
      e = &to_index_expr(*e).array();
    else if(e->id() == ID_dereference)
      e = &to_dereference_expr(*e).pointer();
    else
      return {};
  }
}

/// \return true if \p expr reaches memory through a symbol in \p set (also
///   through either branch of a conditional)
bool based_on(const exprt &expr, const std::set<irep_idt> &set)
{
  const exprt &e = skip_typecast(expr);
  if(e.id() == ID_if)
  {
    return based_on(to_if_expr(e).true_case(), set) ||
           based_on(to_if_expr(e).false_case(), set);
  }
  const auto root = root_of(e);
  return root.has_value() && set.count(*root) != 0;
}

/// \return true if values of \p type can hold a position in a buffer: a
///   pointer, or a struct or array (Rust's fat pointers and results, a
///   holder of positions)
bool carries_pointer(const typet &type)
{
  return type.id() == ID_pointer || type.id() == ID_struct_tag ||
         type.id() == ID_struct || type.id() == ID_array ||
         type.id() == ID_union_tag;
}

/// Split the pointer \p expr into its base and its integer offsets.
/// \param [out] offsets: the offsets added or subtracted
/// \param [out] subtracted: an offset is subtracted
void offsets_of(
  const exprt &expr,
  std::vector<exprt> &offsets,
  bool &subtracted)
{
  const exprt &e = skip_typecast(expr);
  if(e.id() == ID_plus || e.id() == ID_minus)
  {
    bool first = true;
    for(const auto &op : e.operands())
    {
      if(op.type().id() == ID_pointer)
        offsets_of(op, offsets, subtracted);
      else
      {
        offsets.push_back(op);
        if(e.id() == ID_minus && !first)
          subtracted = true;
      }
      first = false;
    }
  }
  else if(e.id() == ID_address_of)
  {
    const exprt &object = to_address_of_expr(e).object();
    if(object.id() == ID_index)
    {
      offsets.push_back(to_index_expr(object).index());
      offsets_of(to_index_expr(object).array(), offsets, subtracted);
    }
  }
}

/// A dereference that an instruction reads, with the member read from it
/// (`length` of a JVM array), if any.
struct dereft
{
  exprt pointer;
  irep_idt member;
};

/// Collect the dereferences that \p expr reads (not those inside an
/// address-of, which only compute an address).
void collect_reads(
  const exprt &expr,
  std::vector<dereft> &result,
  const irep_idt &member = irep_idt{})
{
  if(expr.id() == ID_address_of)
  {
    // the indices of an address are read
    const exprt &object = to_address_of_expr(expr).object();
    if(object.id() == ID_index)
      collect_reads(to_index_expr(object).index(), result);
    return;
  }
  if(expr.id() == ID_dereference)
  {
    result.push_back({to_dereference_expr(expr).pointer(), member});
    collect_reads(to_dereference_expr(expr).pointer(), result);
    return;
  }
  if(expr.id() == ID_member)
  {
    collect_reads(
      to_member_expr(expr).compound(),
      result,
      to_member_expr(expr).get_component_name());
    return;
  }
  for(const auto &op : expr.operands())
    collect_reads(op, result);
}

/// \return true if \p id is the name of the size of a `struct stat` or
///   `struct statx`
bool is_size_member(const irep_idt &component)
{
  return component == "st_size" || component == "stx_size";
}

/// \return true if \p expr reads the size member of a stat structure
bool reads_size_member(const exprt &expr)
{
  if(
    expr.id() == ID_member &&
    is_size_member(to_member_expr(expr).get_component_name()))
  {
    return true;
  }
  for(const auto &op : expr.operands())
  {
    if(reads_size_member(op))
      return true;
  }
  return false;
}

/// Functions whose result is the size of a file or a position at its end.
bool is_size_function(const std::string &name)
{
  static const std::set<std::string> names{
    "ftell",
    "ftello",
    "ftello64",
    "lseek",
    "lseek64",
    "g_file_info_get_size",
    "g_seekable_tell",
    "apr_file_info_get",
    "filelength",
    "_filelength"};
  return names.count(name) != 0;
}

/// \return the member key `tag.component` of the member expression \p expr,
///   or empty
std::string member_key(const exprt &expr)
{
  if(expr.id() != ID_member)
    return {};
  const exprt &compound = to_member_expr(expr).compound();
  const typet &type = compound.type();
  std::string tag;
  if(type.id() == ID_struct_tag || type.id() == ID_union_tag)
    tag = id2string(to_tag_type(type).get_identifier());
  return tag + "." + id2string(to_member_expr(expr).get_component_name());
}

void m1r_analysist::collect()
{
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!f.second.body_available())
      continue;
    if(f.first == goto_functionst::entry_point())
      continue;
    if(
      name_of(f.first) == "main" ||
      id2string(f.first).find(".main:([Ljava/lang/String;)V") !=
        std::string::npos)
      has_main = true;
    forall_goto_program_instructions(t, f.second.body)
    {
      if(t->is_function_call() && t->call_function().id() == ID_symbol)
      {
        callers[to_symbol_expr(t->call_function()).get_identifier()]
          .emplace_back(f.first, t);
      }
      const exprt *lhs = t->is_assign()          ? &t->assign_lhs()
                         : t->is_function_call() ? &t->call_lhs()
                                                 : nullptr;
      if(lhs == nullptr || lhs->is_nil())
        continue;
      const exprt &root = perf_lhs_root(*lhs);
      if(root.id() == ID_symbol)
      {
        const symbolt *s = nullptr;
        if(
          !ns.lookup(to_symbol_expr(root).get_identifier(), s) &&
          s->is_static_lifetime)
        {
          global_writes[s->name].emplace_back(f.first, t);
        }
      }
      for(const exprt *e = lhs; e->id() == ID_member || e->id() == ID_index ||
                                e->id() == ID_typecast;)
      {
        if(e->id() == ID_member)
        {
          member_writes[member_key(*e)].emplace_back(f.first, t);
          break;
        }
        e = &e->operands().front();
      }
    }
  }
}

const goto_functiont *m1r_analysist::body_of(const irep_idt &function) const
{
  const auto entry = goto_model.goto_functions.function_map.find(function);
  if(
    entry == goto_model.goto_functions.function_map.end() ||
    !entry->second.body_available())
  {
    return nullptr;
  }
  return &entry->second;
}

const natural_loopst &m1r_analysist::loops(const irep_idt &function)
{
  auto entry = loops_cache.find(function);
  if(entry == loops_cache.end())
  {
    auto l = std::make_unique<natural_loopst>();
    (*l)(body_of(function)->body);
    entry = loops_cache.emplace(function, std::move(l)).first;
  }
  return *entry->second;
}

const std::string &m1r_analysist::name_of(const irep_idt &function)
{
  const auto known = names.find(function);
  if(known != names.end())
    return known->second;
  std::string result = id2string(function);
  if(result.compare(0, 6, "java::") == 0)
  {
    result = result.substr(6);
    result = result.substr(0, result.find(':'));
  }
  else if(result.compare(0, 10, "perf_jvm::") == 0)
    result = result.substr(0, result.find(':', 10));
  else if(rust)
  {
    const symbolt *symbol = nullptr;
    if(
      !ns.lookup(function, symbol) && !symbol->pretty_name.empty() &&
      id2string(function).compare(0, 2, "_R") == 0)
    {
      result = perf_rust_std_name(id2string(symbol->pretty_name));
    }
    else
      result = perf_aspace_display_name(function);
  }
  else
    result = perf_aspace_display_name(function);
  return names.emplace(function, result).first->second;
}

std::string m1r_analysist::method_of(const irep_idt &function)
{
  const std::string &name = name_of(function);
  std::size_t cut = name.rfind("::");
  cut = cut == std::string::npos ? 0 : cut + 2;
  if(jvm || name.compare(0, 10, "perf_jvm::") == 0)
  {
    const std::size_t dot = name.rfind('.');
    if(dot != std::string::npos && dot + 1 > cut)
      cut = dot + 1;
  }
  return name.substr(cut);
}

bool m1r_analysist::is_library(const irep_idt &function)
{
  const goto_functiont *body = body_of(function);
  if(body == nullptr)
    return true;
  const std::string &name = name_of(function);
  if(
    read_all_primitive(name).has_value() || library_usage(name).has_value() ||
    read_functions().count(name) != 0 || is_allocation(name) ||
    is_reallocation(name))
  {
    return true;
  }
  if(rust)
  {
    const std::string &file =
      id2string(body->body.instructions.front().source_location().get_file());
    return file.find("/rustlib/src/rust/library/") != std::string::npos ||
           file.find("/kani/library/") != std::string::npos;
  }
  return false;
}

std::string
m1r_analysist::call_text(const irep_idt &function, targett call) const
{
  std::string result;
  const exprt &f = call->call_function();
  if(f.id() == ID_symbol)
    result = perf_aspace_display_name(to_symbol_expr(f).get_identifier());
  else
    result = text(function, f);
  if(jvm || rust)
  {
    // the method's name, not its signature
    const symbolt *symbol = nullptr;
    if(
      f.id() == ID_symbol &&
      !ns.lookup(to_symbol_expr(f).get_identifier(), symbol) &&
      !symbol->pretty_name.empty())
    {
      result = id2string(symbol->pretty_name);
      result = result.substr(0, result.find('('));
    }
  }
  result += '(';
  bool first = true;
  for(const auto &argument : call->call_arguments())
  {
    if(!first)
      result += ", ";
    first = false;
    result += text(function, argument);
  }
  return result + ')';
}

bool m1r_analysist::is_local(const irep_idt &id) const
{
  const symbolt *symbol = nullptr;
  if(ns.lookup(id, symbol))
    return true;
  return !symbol->is_static_lifetime;
}

std::optional<std::size_t> m1r_analysist::parameter_index(
  const irep_idt &function,
  const irep_idt &id) const
{
  const goto_functiont *body = body_of(function);
  if(body == nullptr)
    return {};
  const auto &parameters = body->parameter_identifiers;
  for(std::size_t i = 0; i < parameters.size(); ++i)
  {
    if(parameters[i] == id)
      return i;
  }
  return {};
}

std::vector<targett>
m1r_analysist::loops_of(const irep_idt &function, targett t)
{
  const natural_loopst &l = loops(function);
  std::vector<std::pair<std::size_t, targett>> found;
  for(const auto &loop : l.loop_map)
  {
    if(!loop.second.contains(t))
      continue;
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
    if(iterates)
      found.emplace_back(loop.second.size(), loop.first);
  }
  std::sort(
    found.begin(),
    found.end(),
    [](
      const std::pair<std::size_t, targett> &a,
      const std::pair<std::size_t, targett> &b)
    {
      return a.first > b.first ||
             (a.first == b.first &&
              a.second->location_number < b.second->location_number);
    });
  std::vector<targett> result;
  for(const auto &f : found)
    result.push_back(f.second);
  return result;
}

std::optional<targett> m1r_analysist::pass_loop_of(
  const irep_idt &function,
  targett t,
  const std::optional<targett> &site)
{
  const natural_loopst &l = loops(function);
  for(const auto &header : loops_of(function, t))
  {
    if(site.has_value() && l.loop_map.at(header).contains(*site))
      continue;
    return header;
  }
  return {};
}

source_locationt
m1r_analysist::loop_location(const irep_idt &function, targett header)
{
  if(!header->source_location().get_line().empty())
    return header->source_location();
  const natural_loopst &l = loops(function);
  const auto loop = l.loop_map.find(header);
  if(loop == l.loop_map.end())
    return header->source_location();
  std::optional<targett> first;
  for(const auto &t : loop->second)
  {
    if(
      !t->source_location().get_line().empty() &&
      (!first.has_value() || t->location_number < (*first)->location_number))
    {
      first = t;
    }
  }
  return first.has_value() ? (*first)->source_location()
                           : header->source_location();
}

/// Functions that open a file by name: the argument with the name.
std::optional<std::size_t> opened_path(const std::string &name)
{
  // clang-format off
  static const std::map<std::string, std::size_t> table{
    {"fopen", 0}, {"fopen64", 0}, {"freopen", 0}, {"freopen64", 0},
    {"open", 0}, {"open64", 0}, {"__open_2", 0}, {"__open64_2", 0},
    {"open$link1", 0}, {"openat", 1}, {"openat64", 1}, {"__openat_2", 1},
    {"creat", 0}, {"g_fopen", 0}, {"g_open", 0}, {"gzopen", 0},
    {"gzopen64", 0}, {"BZ2_bzopen", 0}, {"xfopen", 0}, {"xopen", 0},
    {"fopen_safer", 0}, {"open_safer", 0}, {"xfreopen", 0},
    {"g_file_new_for_path", 0}, {"g_file_new_for_commandline_arg", 0},
    {"g_file_new_for_uri", 0}, {"g_io_channel_new_file", 0},
    {"g_mapped_file_new", 0}, {"read_file", 0}, {"g_file_get_contents", 0},
    {"java.io.File.<init>", 1}, {"java.io.FileInputStream.<init>", 1},
    {"java.io.FileReader.<init>", 1}, {"java.nio.file.Paths.get", 0},
    {"java.nio.file.Path.of", 0}, {"fs::File::open", 0},
    {"fs::read_to_string", 0}, {"fs::read", 0}};
  // clang-format on
  const auto entry = table.find(name);
  if(entry != table.end())
    return entry->second;
  return {};
}

/// Functions whose result is a stream or descriptor of their argument.
std::optional<std::size_t> derived_stream(const std::string &name)
{
  // clang-format off
  static const std::map<std::string, std::size_t> table{
    {"fdopen", 0}, {"gzdopen", 0}, {"BZ2_bzdopen", 0}, {"fileno", 0},
    {"fileno_unlocked", 0}, {"dup", 0}, {"g_unix_input_stream_new", 0},
    {"g_file_read", 0}, {"g_io_channel_unix_new", 0}, {"BIO_new_fd", 0},
    {"BIO_new_fp", 0}, {"g_data_input_stream_new", 0},
    {"g_buffered_input_stream_new", 0}, {"g_file_get_path", 0},
    {"java.io.InputStreamReader.<init>", 1},
    {"java.io.BufferedReader.<init>", 1},
    {"java.io.BufferedInputStream.<init>", 1},
    {"java.nio.file.Files.newInputStream", 0},
    {"java.nio.file.Files.newBufferedReader", 0},
    {"java.io.File.toPath", 0}, {"java.nio.file.Path.toFile", 0}};
  // clang-format on
  const auto entry = table.find(name);
  if(entry != table.end())
    return entry->second;
  return {};
}

/// Functions whose result is a socket.
bool is_network(const std::string &name)
{
  static const std::set<std::string> names{
    "socket",
    "accept",
    "accept4",
    "g_socket_accept",
    "g_socket_listener_accept",
    "g_socket_client_connect_to_host",
    "g_socket_connection_get_socket",
    "SSL_new",
    "BIO_new_socket",
    "BIO_new_accept",
    "java.net.Socket.getInputStream",
    "java.net.ServerSocket.accept",
    "net::TcpListener::accept",
    "net::TcpStream::connect",
    "net::TcpListener::incoming"};
  return names.count(name) != 0;
}

/// Functions that read the environment or name per-user directories.
bool is_environment(const std::string &name)
{
  static const std::set<std::string> names{
    "getenv",
    "secure_getenv",
    "g_getenv",
    "g_get_home_dir",
    "g_get_user_config_dir",
    "g_get_user_data_dir",
    "g_get_user_cache_dir",
    "g_get_system_config_dirs",
    "java.lang.System.getenv",
    "java.lang.System.getProperty",
    "env::var",
    "env::var_os"};
  return names.count(name) != 0;
}

/// Functions that return the next entry of a directory.
bool is_directory(const std::string &name)
{
  static const std::set<std::string> names{
    "readdir",
    "readdir64",
    "readdir_r",
    "g_dir_read_name",
    "fts_read",
    "java.io.File.listFiles",
    "java.io.File.list",
    "fs::read_dir"};
  return names.count(name) != 0;
}

/// Functions that fill their first argument from the others (string
/// formatting and copies): the index of the first source argument.
std::optional<std::size_t> filled_from(const std::string &name)
{
  // clang-format off
  static const std::map<std::string, std::size_t> table{
    {"sprintf", 1}, {"snprintf", 2}, {"__sprintf_chk", 3},
    {"__snprintf_chk", 4}, {"g_snprintf", 2}, {"strcpy", 1},
    {"strncpy", 1}, {"__strcpy_chk", 1}, {"__strncpy_chk", 1},
    {"strcat", 1}, {"strncat", 1}, {"__strcat_chk", 1},
    {"__strncat_chk", 1}, {"stpcpy", 1}, {"__stpcpy_chk", 1},
    {"memcpy", 1}, {"__memcpy_chk", 1}, {"strlcpy", 1}, {"g_strlcpy", 1},
    {"strlcat", 1}, {"g_strlcat", 1}, {"asprintf", 1}, {"vasprintf", 1},
    {"__asprintf_chk", 2}, {"strbuf_addf", 1}, {"strbuf_addstr", 1},
    {"strbuf_add", 1}, {"strbuf_addbuf", 1}, {"strbuf_vaddf", 1},
    {"g_string_append", 1}, {"g_string_append_printf", 1},
    {"g_string_printf", 1}};
  // clang-format on
  const auto entry = table.find(name);
  if(entry != table.end())
    return entry->second;
  return {};
}

sourcet m1r_analysist::origin(
  const irep_idt &function,
  const exprt &expr,
  std::size_t depth,
  bool resolve_parameters)
{
  sourcet result;
  const exprt &e = skip_typecast(expr);
  if(const auto literal = perf_string_literal(e))
  {
    result.add(origint::CONSTANT, "the constant path \"" + *literal + "\"");
    result.literals.insert(*literal);
    return result;
  }
  if(e.id() == ID_string_constant)
  {
    const std::string literal = id2string(to_string_constant(e).value());
    result.add(origint::CONSTANT, "the constant path \"" + literal + "\"");
    result.literals.insert(literal);
    return result;
  }
  if(e.is_constant())
  {
    // descriptor 0 is standard input when it is the argument itself (not
    // an initial value of a variable or member, nor a null pointer); other
    // numbers say nothing about the input
    const auto value = numeric_cast<mp_integer>(e);
    if(
      depth == 0 && value.has_value() && *value == 0 &&
      e.type().id() != ID_pointer && expr.type().id() != ID_pointer)
    {
      result.add(origint::STANDARD_INPUT, "descriptor 0");
    }
    return result;
  }
  if(
    e.id() == ID_array && std::all_of(
                            e.operands().begin(),
                            e.operands().end(),
                            [](const exprt &op) { return op.is_constant(); }))
  {
    // the bytes of a constant string (Rust's literals are arrays)
    std::string literal;
    for(const auto &op : e.operands())
    {
      const auto c = numeric_cast<mp_integer>(op);
      if(!c.has_value() || *c <= 0 || *c > 127)
        break;
      literal += static_cast<char>(c->to_long());
    }
    result.add(
      origint::CONSTANT,
      literal.empty() ? std::string{}
                      : "the constant path \"" + literal + "\"");
    if(!literal.empty())
      result.literals.insert(literal);
    return result;
  }
  if(depth > 6)
  {
    result.add(origint::UNKNOWN, "");
    return result;
  }
  if(e.id() == ID_if)
  {
    result =
      origin(function, to_if_expr(e).true_case(), depth, resolve_parameters);
    result.join(
      origin(function, to_if_expr(e).false_case(), depth, resolve_parameters));
    return result;
  }
  if(
    e.id() == ID_member &&
    skip_typecast(to_member_expr(e).compound()).id() == ID_dereference)
  {
    // a member reached through a pointer: by the member's name over the
    // model (a member of a variable is resolved through the variable)
    const std::string key = member_key(e);
    const auto writes = member_writes.find(key);
    if(writes != member_writes.end() && !key.empty())
    {
      std::size_t n = 0;
      for(const auto &w : writes->second)
      {
        if(++n > 16)
          break;
        if(w.second->is_assign())
        {
          if(skip_typecast(w.second->assign_rhs()).is_constant())
            continue;
          result.join(origin(
            w.first, w.second->assign_rhs(), depth + 1, resolve_parameters));
        }
        else if(w.second->is_function_call())
          result.join(origin_of_call(w.first, w.second, depth + 1, true));
      }
      if(!result.empty())
        return result;
    }
  }
  if(e.id() == ID_member)
  {
    const std::string component =
      id2string(to_member_expr(e).get_component_name());
    if(component == "d_name")
    {
      result.add(origint::DIRECTORY, "a directory entry (`d_name`)");
      return result;
    }
  }
  // JVM: static fields System.in
  if(e.id() == ID_symbol)
  {
    const irep_idt &id = to_symbol_expr(e).get_identifier();
    const std::string name = id2string(id);
    if(
      name == "stdin" || name == "java::java.lang.System.in" ||
      name == "_IO_2_1_stdin_")
    {
      result.add(origint::STANDARD_INPUT, "standard input (`stdin`)");
      return result;
    }
    if(name == "optarg")
    {
      result.add(origint::COMMAND_LINE, "the command line (`optarg`)");
      return result;
    }
    return origin_of_symbol(function, id, depth, resolve_parameters);
  }
  // pointer arithmetic, members and elements: the base
  const auto root = root_of(e);
  if(root.has_value())
  {
    const symbolt *symbol = nullptr;
    if(!ns.lookup(*root, symbol) && id2string(*root) == "stdin")
    {
      result.add(origint::STANDARD_INPUT, "standard input (`stdin`)");
      return result;
    }
    return origin_of_symbol(function, *root, depth, resolve_parameters);
  }
  // other expressions: what their operands come from
  for(const auto &op : e.operands())
    result.join(origin(function, op, depth + 1, resolve_parameters));
  return result;
}

sourcet m1r_analysist::origin_of_symbol(
  const irep_idt &function,
  const irep_idt &id,
  std::size_t depth,
  bool resolve_parameters)
{
  sourcet result;
  const auto key = std::make_tuple(function, id, resolve_parameters);
  const auto cached = origin_cache.find(key);
  if(cached != origin_cache.end())
    return cached->second;
  const auto visit = std::make_pair(function, id);
  if(!origin_visited.insert(visit).second)
    return result;
  if(++origin_steps > origin_budget)
  {
    origin_visited.erase(visit);
    result.add(origint::UNKNOWN, "");
    return result;
  }
  result = origin_of_symbol_uncached(function, id, depth, resolve_parameters);
  origin_visited.erase(visit);
  origin_cache[key] = result;
  return result;
}

sourcet m1r_analysist::origin_of_symbol_uncached(
  const irep_idt &function,
  const irep_idt &id,
  std::size_t depth,
  bool resolve_parameters)
{
  sourcet result;
  const symbolt *symbol = nullptr;
  if(ns.lookup(id, symbol))
  {
    result.add(origint::UNKNOWN, "");
    return result;
  }
  if(symbol->is_static_lifetime)
  {
    const std::string name = id2string(id);
    if(name == "optarg")
    {
      result.add(origint::COMMAND_LINE, "the command line (`optarg`)");
      return result;
    }
    if(name == "stdin" || name == "java::java.lang.System.in")
    {
      result.add(origint::STANDARD_INPUT, "standard input (`stdin`)");
      return result;
    }
    if(name.compare(0, 30, "java::java.lang.String.Literal") == 0)
    {
      // a JVM string literal: its text is the pretty name
      const std::string literal = id2string(symbol->pretty_name);
      result.add(origint::CONSTANT, "the constant path \"" + literal + "\"");
      result.literals.insert(literal);
      return result;
    }
    if(symbol->value.is_not_nil())
      result.join(origin(function, symbol->value, depth + 1, true));
    const auto writes = global_writes.find(id);
    if(writes != global_writes.end())
    {
      std::size_t n = 0;
      for(const auto &w : writes->second)
      {
        if(++n > 16)
          break;
        if(w.second->is_assign())
          result.join(origin(w.first, w.second->assign_rhs(), depth + 1, true));
        else if(w.second->is_function_call())
          result.join(origin_of_call(w.first, w.second, depth + 1, true));
      }
    }
    if(result.empty())
      result.add(origint::UNKNOWN, "the global `" + name + "`");
    return result;
  }
  const auto index = parameter_index(function, id);
  if(index.has_value())
    return origin_of_parameter(function, *index, depth, resolve_parameters);
  const goto_functiont *body = body_of(function);
  if(body == nullptr)
  {
    result.add(origint::UNKNOWN, "");
    return result;
  }
  // the definitions of the local: assignments, call results, buffers that
  // calls fill, constructors (JVM)
  forall_goto_program_instructions(t, body->body)
  {
    if(t->is_assign())
    {
      const auto root = root_of(perf_lhs_root(t->assign_lhs()));
      if(root == id && t->assign_lhs().id() == ID_symbol)
        result.join(
          origin(function, t->assign_rhs(), depth + 1, resolve_parameters));
      else if(root == id && t->assign_rhs().type().id() == ID_pointer)
        result.join(
          origin(function, t->assign_rhs(), depth + 1, resolve_parameters));
    }
    else if(t->is_function_call())
    {
      const exprt &lhs = t->call_lhs();
      if(lhs.id() == ID_symbol && to_symbol_expr(lhs).get_identifier() == id)
      {
        result.join(origin_of_call(function, t, depth, resolve_parameters));
        continue;
      }
      if(t->call_function().id() != ID_symbol || t->call_arguments().empty())
        continue;
      const irep_idt &callee =
        to_symbol_expr(t->call_function()).get_identifier();
      const std::string &name = name_of(callee);
      const auto &arguments = t->call_arguments();
      // only calls that write through their first argument
      if(arguments.front().type().id() != ID_pointer)
        continue;
      const auto first_root = root_of(arguments.front());
      if(first_root != id)
        continue;
      if(const auto from = filled_from(name))
      {
        for(std::size_t i = *from; i < arguments.size(); ++i)
          result.join(
            origin(function, arguments[i], depth + 1, resolve_parameters));
      }
      else if(name.find(".<init>") != std::string::npos)
      {
        // a constructor of the object: what it is made from
        if(const auto path = opened_path(name))
        {
          if(*path < arguments.size())
            result.join(origin(
              function, arguments[*path], depth + 1, resolve_parameters));
        }
        else if(const auto stream = derived_stream(name))
        {
          if(*stream < arguments.size())
            result.join(origin(
              function, arguments[*stream], depth + 1, resolve_parameters));
        }
        else
        {
          for(std::size_t i = 1; i < arguments.size(); ++i)
            result.join(
              origin(function, arguments[i], depth + 1, resolve_parameters));
        }
      }
      else
      {
        // a read into the buffer (fgets, getline, fread)
        const auto read = read_functions().find(name);
        if(
          read != read_functions().end() && read->second.dest.has_value() &&
          *read->second.dest == 0)
        {
          result.add(origint::INPUT, "read from the input by `" + name + "`");
        }
      }
    }
  }
  if(result.empty())
    result.add(origint::UNKNOWN, "");
  return result;
}

sourcet m1r_analysist::origin_of_call(
  const irep_idt &function,
  targett call,
  std::size_t depth,
  bool resolve_parameters)
{
  sourcet result;
  const auto &arguments = call->call_arguments();
  if(call->call_function().id() != ID_symbol)
  {
    result.add(origint::UNKNOWN, "a call through a pointer");
    return result;
  }
  const irep_idt &callee =
    to_symbol_expr(call->call_function()).get_identifier();
  const std::string &name = name_of(callee);
  auto argument = [&](std::size_t i)
  {
    return i < arguments.size()
             ? origin(function, arguments[i], depth + 1, resolve_parameters)
             : sourcet{};
  };
  if(is_network(name))
  {
    result.add(origint::NETWORK, "a socket (`" + name + "`)");
    return result;
  }
  if(name == "popen" || name == "g_spawn_async_with_pipes")
  {
    result.add(origint::PROCESS, "the output of a process (`" + name + "`)");
    return result;
  }
  if(is_environment(name))
  {
    std::string what = name;
    if(!arguments.empty())
    {
      if(const auto literal = perf_string_literal(arguments.front()))
        what += "(\"" + *literal + "\")";
    }
    result.add(origint::ENVIRONMENT, "the environment (`" + what + "`)");
    return result;
  }
  if(is_directory(name))
  {
    result.add(origint::DIRECTORY, "a directory entry (`" + name + "`)");
    return result;
  }
  if(name == "env::args" || name == "env::args_os" || name == "g_strv_get_type")
  {
    result.add(origint::COMMAND_LINE, "the command line (`" + name + "`)");
    return result;
  }
  if(name == "io::stdin" || name == "io::stdin_locked")
  {
    result.add(origint::STANDARD_INPUT, "standard input (`" + name + "`)");
    return result;
  }
  if(const auto path = opened_path(name))
    return argument(*path);
  if(const auto stream = derived_stream(name))
    return argument(*stream);
  if(
    perf_input_analysist::is_input_function(callee) ||
    read_functions().count(name) != 0)
  {
    result.add(origint::INPUT, "read from the input by `" + name + "`");
    return result;
  }
  if(!is_library(callee) && depth <= 6)
  {
    // what the callee returns, in terms of the call's arguments
    const goto_functiont *body = body_of(callee);
    sourcet returned;
    forall_goto_program_instructions(t, body->body)
    {
      if(t->is_set_return_value())
        returned.join(origin(callee, t->return_value(), depth + 1, false));
    }
    return map_source(function, call, returned, resolve_parameters);
  }
  // a library function: what its arguments come from
  for(std::size_t i = 0; i < arguments.size(); ++i)
  {
    if(carries_pointer(arguments[i].type()))
      result.join(argument(i));
  }
  result.origins.erase(origint::UNKNOWN);
  if(result.empty())
    result.add(origint::UNKNOWN, "the result of `" + name + "`");
  return result;
}

sourcet m1r_analysist::origin_of_parameter(
  const irep_idt &function,
  std::size_t index,
  std::size_t depth,
  bool resolve_parameters)
{
  sourcet result;
  const std::string &name = name_of(function);
  if(name == "main" && index == 1)
  {
    result.add(origint::COMMAND_LINE, "the command line (`argv` of main)");
    return result;
  }
  if(
    jvm && index == 0 &&
    id2string(function).find(".main:([Ljava/lang/String;)V") !=
      std::string::npos)
  {
    result.add(origint::COMMAND_LINE, "the command line (`args` of main)");
    return result;
  }
  if(!resolve_parameters)
  {
    result.parameters.insert(index);
    return result;
  }
  const bool api =
    !has_main && (!exported.has_value() || exported->count(function) != 0);
  const auto sites = callers.find(function);
  if(api || sites == callers.end() || sites->second.empty() || depth > 5)
  {
    const goto_functiont *body = body_of(function);
    std::string parameter = std::to_string(index);
    if(body != nullptr && index < body->parameter_identifiers.size())
    {
      const symbolt *s = nullptr;
      if(!ns.lookup(body->parameter_identifiers[index], s))
        parameter = id2string(s->base_name);
    }
    result.add(
      origint::PARAMETER,
      "the parameter `" + parameter + "` of " +
        perf_aspace_display_name(function));
    return result;
  }
  std::size_t n = 0;
  for(const auto &site : sites->second)
  {
    if(++n > 8)
      break;
    const auto &arguments = site.second->call_arguments();
    if(index < arguments.size())
      result.join(origin(site.first, arguments[index], depth + 1, true));
  }
  if(result.empty())
    result.add(origint::UNKNOWN, "");
  return result;
}

sourcet m1r_analysist::map_source(
  const irep_idt &function,
  targett call,
  const sourcet &source,
  bool resolve_parameters)
{
  sourcet result = source;
  result.parameters.clear();
  const auto &arguments = call->call_arguments();
  for(const auto index : source.parameters)
  {
    if(index < arguments.size())
      result.join(origin(function, arguments[index], 1, resolve_parameters));
  }
  if(result.empty())
    result.add(origint::UNKNOWN, "");
  return result;
}

bool m1r_analysist::file_size(
  const irep_idt &function,
  const exprt &expr,
  std::size_t depth)
{
  if(reads_size_member(expr))
    return true;
  if(depth > 4)
    return false;
  const exprt &e = skip_typecast(expr);
  // a variable, or what a pointer variable points to (`*size` of a
  // helper's out parameter): its assignments in the function
  const bool lvalue =
    (e.id() == ID_symbol && is_local(to_symbol_expr(e).get_identifier())) ||
    (e.id() == ID_dereference &&
     skip_typecast(to_dereference_expr(e).pointer()).id() == ID_symbol);
  if(!lvalue)
  {
    if(e.id() == ID_symbol)
      return false;
    for(const auto &op : e.operands())
    {
      if(file_size(function, op, depth + 1))
        return true;
    }
    return false;
  }
  const goto_functiont *body = body_of(function);
  if(body == nullptr)
    return false;
  auto same = [&e](const exprt &lhs)
  {
    const exprt &l = skip_typecast(lhs);
    if(e.id() == ID_symbol)
      return l == e;
    return l.id() == ID_dereference &&
           skip_typecast(to_dereference_expr(l).pointer()) ==
             skip_typecast(to_dereference_expr(e).pointer());
  };
  forall_goto_program_instructions(t, body->body)
  {
    if(
      t->is_assign() && same(t->assign_lhs()) &&
      file_size(function, t->assign_rhs(), depth + 1))
    {
      return true;
    }
    if(
      t->is_function_call() && same(t->call_lhs()) &&
      t->call_function().id() == ID_symbol &&
      is_size_function(
        name_of(to_symbol_expr(t->call_function()).get_identifier())))
    {
      return true;
    }
  }
  return false;
}

bool m1r_analysist::allocated(const irep_idt &function, const irep_idt &id)
{
  const goto_functiont *body = body_of(function);
  if(body == nullptr)
    return false;
  std::set<irep_idt> names{id};
  // the temporaries assigned to the variable
  forall_goto_program_instructions(t, body->body)
  {
    if(
      t->is_assign() && t->assign_lhs().id() == ID_symbol &&
      to_symbol_expr(t->assign_lhs()).get_identifier() == id)
    {
      const exprt &rhs = skip_typecast(t->assign_rhs());
      if(rhs.id() == ID_symbol)
        names.insert(to_symbol_expr(rhs).get_identifier());
    }
  }
  forall_goto_program_instructions(t, body->body)
  {
    if(
      t->is_function_call() && t->call_lhs().id() == ID_symbol &&
      names.count(to_symbol_expr(t->call_lhs()).get_identifier()) != 0 &&
      t->call_function().id() == ID_symbol)
    {
      const std::string &name =
        name_of(to_symbol_expr(t->call_function()).get_identifier());
      if(is_allocation(name) || is_reallocation(name))
        return true;
    }
  }
  return false;
}

std::string m1r_analysist::cap_of(const irep_idt &function, const exprt &size)
{
  // a comparison of a variable that the size is computed from with a
  // constant between 1 KiB and 64 MiB
  const std::set<irep_idt> variables = symbols_of(size);
  const bool member = reads_size_member(size);
  const goto_functiont *body = body_of(function);
  if(body == nullptr)
    return {};
  forall_goto_program_instructions(t, body->body)
  {
    if(!t->is_goto())
      continue;
    std::vector<exprt> todo{t->condition()};
    while(!todo.empty())
    {
      const exprt e = todo.back();
      todo.pop_back();
      if(
        e.id() == ID_gt || e.id() == ID_ge || e.id() == ID_lt ||
        e.id() == ID_le)
      {
        const exprt &a = skip_typecast(to_binary_expr(e).lhs());
        const exprt &b = skip_typecast(to_binary_expr(e).rhs());
        const exprt *constant = a.is_constant()   ? &a
                                : b.is_constant() ? &b
                                                  : nullptr;
        const exprt *other = constant == &a ? &b : &a;
        if(constant != nullptr)
        {
          const std::set<irep_idt> used = symbols_of(*other);
          bool related = member && reads_size_member(*other);
          for(const auto &u : used)
            related |= variables.count(u) != 0;
          const auto value = numeric_cast<mp_integer>(*constant);
          if(
            related && value.has_value() && *value >= 1024 &&
            *value <= 64 * 1024 * 1024)
          {
            return "the size is compared with the constant " +
                   integer2string(*value) + " at " + where(t);
          }
        }
      }
      for(const auto &op : e.operands())
        todo.push_back(op);
    }
  }
  return {};
}

std::optional<readt>
m1r_analysist::read_loop(const irep_idt &function, targett header, bool summary)
{
  const natural_loopst::loopt &loop = loops(function).loop_map.at(header);
  // the buffers grown in the loop
  std::set<irep_idt> grown;
  bool end_test = false;
  for(const auto &t : loop)
  {
    if(!t->is_function_call() || t->call_function().id() != ID_symbol)
      continue;
    const std::string &name =
      name_of(to_symbol_expr(t->call_function()).get_identifier());
    if(is_reallocation(name) && !t->call_arguments().empty())
    {
      if(const auto root = root_of(t->call_arguments().front()))
        grown.insert(*root);
    }
    if(
      name == "feof" || name == "feof_unlocked" || name == "gzeof" ||
      name == "ferror")
    {
      end_test = true;
    }
  }
  for(const auto &t : loop)
  {
    if(!t->is_function_call() || t->call_function().id() != ID_symbol)
      continue;
    const std::string &name =
      name_of(to_symbol_expr(t->call_function()).get_identifier());
    const auto read = read_functions().find(name);
    if(read == read_functions().end())
      continue;
    const auto &arguments = t->call_arguments();
    // the data that the call reads
    std::set<irep_idt> data;
    if(read->second.dest.has_value() && *read->second.dest < arguments.size())
    {
      if(const auto root = root_of(arguments[*read->second.dest]))
        data.insert(*root);
    }
    std::optional<irep_idt> result;
    if(t->call_lhs().id() == ID_symbol)
    {
      result = to_symbol_expr(t->call_lhs()).get_identifier();
      if(!read->second.dest.has_value())
        data.insert(*result);
    }
    // copies of the result (`c = return_value_getc`)
    std::set<irep_idt> results;
    if(result.has_value())
      results.insert(*result);
    for(const auto &u : loop)
    {
      if(
        u->is_assign() && u->assign_lhs().id() == ID_symbol &&
        has_subexpr(
          u->assign_rhs(),
          [&results](const exprt &e)
          {
            return e.id() == ID_symbol &&
                   results.count(to_symbol_expr(e).get_identifier()) != 0;
          }))
      {
        results.insert(to_symbol_expr(u->assign_lhs()).get_identifier());
        if(!read->second.dest.has_value())
          data.insert(to_symbol_expr(u->assign_lhs()).get_identifier());
      }
    }
    // the loop ends at the end of the input
    bool ends = end_test;
    for(const auto &u : loop)
    {
      if(!u->is_goto() || ends)
        continue;
      const std::set<irep_idt> used = symbols_of(u->condition());
      for(const auto &s : used)
        ends |= results.count(s) != 0 || data.count(s) != 0;
    }
    if(!ends)
      continue;
    auto mentions_data = [&data](const exprt &e)
    {
      return has_subexpr(
        e,
        [&data](const exprt &x)
        {
          return x.id() == ID_symbol &&
                 data.count(to_symbol_expr(x).get_identifier()) != 0;
        });
    };
    // the buffer that keeps what is read
    std::optional<irep_idt> buffer;
    std::string how;
    for(const auto &d : data)
    {
      if(grown.count(d) != 0 && !read->second.line)
      {
        buffer = d;
        how = "a loop that reads into `" + variable(d) + "` with " + name +
              " and grows it until the end of the input";
      }
    }
    for(const auto &u : loop)
    {
      if(buffer.has_value())
        break;
      if(u->is_function_call() && u->call_function().id() == ID_symbol)
      {
        const std::string &callee =
          name_of(to_symbol_expr(u->call_function()).get_identifier());
        const auto &a = u->call_arguments();
        const auto append = appends().find(callee);
        if(
          append != appends().end() && append->second.second < a.size() &&
          append->second.first < a.size() &&
          mentions_data(a[append->second.second]))
        {
          if(const auto root = root_of(a[append->second.first]))
          {
            buffer = *root;
            how = "a loop that reads with " + name + " and appends to `" +
                  variable(*root) + "` with " + callee +
                  " until the end of the input";
          }
        }
        else if(
          library_usage(callee) == usaget::COPY && a.size() >= 2 &&
          mentions_data(a[1]))
        {
          const auto root = root_of(a[0]);
          if(root.has_value() && grown.count(*root) != 0)
          {
            buffer = *root;
            how = "a loop that reads with " + name + ", copies into `" +
                  variable(*root) + "` with " + callee +
                  " and grows it until the end of the input";
          }
        }
      }
      else if(
        u->is_assign() && u->assign_lhs().id() == ID_dereference &&
        mentions_data(u->assign_rhs()))
      {
        const auto root = root_of(u->assign_lhs());
        if(root.has_value() && grown.count(*root) != 0)
        {
          buffer = *root;
          how = "a loop that reads with " + name + ", stores into `" +
                variable(*root) + "` and grows it until the end of the input";
        }
      }
    }
    if(!buffer.has_value())
      continue;
    readt r;
    r.kind = read_kindt::READ_LOOP;
    r.site = t;
    r.producer = header;
    r.buffer = *buffer;
    r.primitive = name;
    r.how = how + " (" + where(t) + ")";
    if(read->second.stream.has_value())
    {
      if(*read->second.stream < arguments.size())
      {
        r.source =
          origin(function, arguments[*read->second.stream], 0, !summary);
      }
    }
    else
      r.source.add(origint::STANDARD_INPUT, "standard input (`" + name + "`)");
    return r;
  }
  return {};
}

std::vector<readt>
m1r_analysist::own_reads(const irep_idt &function, bool summary)
{
  std::vector<readt> result;
  const goto_functiont *body = body_of(function);
  if(body == nullptr)
    return result;
  std::set<unsigned> sites;
  // read loops first: their reads are not file-size reads
  for(const auto &loop : loops(function).loop_map)
  {
    origin_steps = 0;
    if(auto r = read_loop(function, loop.first, summary))
    {
      if(sites.insert(r->site->location_number).second)
        result.push_back(std::move(*r));
    }
  }
  forall_goto_program_instructions(t, body->body)
  {
    if(!t->is_function_call() || t->call_function().id() != ID_symbol)
      continue;
    if(sites.count(t->location_number) != 0)
      continue;
    origin_steps = 0;
    const irep_idt &callee =
      to_symbol_expr(t->call_function()).get_identifier();
    const std::string &name = name_of(callee);
    const auto &arguments = t->call_arguments();
    auto buffer_of =
      [&](const std::optional<std::size_t> &out) -> std::optional<irep_idt>
    {
      if(!out.has_value())
      {
        if(t->call_lhs().id() == ID_symbol)
          return to_symbol_expr(t->call_lhs()).get_identifier();
        return {};
      }
      if(*out < arguments.size())
        return root_of(arguments[*out]);
      return {};
    };
    if(const auto primitive = read_all_primitive(name))
    {
      const auto buffer = buffer_of(primitive->buffer);
      if(!buffer.has_value())
        continue;
      readt r;
      r.kind = primitive->map ? read_kindt::MAP : read_kindt::PRIMITIVE;
      r.map = primitive->map;
      r.site = t;
      r.buffer = *buffer;
      r.primitive = name;
      r.how = (primitive->map ? "a mapping of the whole file by "
                              : "the read-all function ") +
              name + " (" + where(t) + ")";
      if(primitive->source < arguments.size())
      {
        r.source = origin(function, arguments[primitive->source], 0, !summary);
      }
      result.push_back(std::move(r));
      continue;
    }
    if((name == "mmap" || name == "mmap64") && arguments.size() >= 5)
    {
      const auto buffer = buffer_of({});
      if(!buffer.has_value() || !file_size(function, arguments[1], 0))
        continue;
      readt r;
      r.kind = read_kindt::MAP;
      r.map = true;
      r.site = t;
      r.buffer = *buffer;
      r.primitive = name;
      r.how = "a mapping of the whole file by " + name + " (" + where(t) + ")";
      r.source = origin(function, arguments[4], 0, !summary);
      result.push_back(std::move(r));
      continue;
    }
    const auto read = read_functions().find(name);
    if(
      read != read_functions().end() && read->second.dest.has_value() &&
      !read->second.size.empty() && *read->second.dest < arguments.size())
    {
      const auto buffer = root_of(arguments[*read->second.dest]);
      if(!buffer.has_value() || !is_local(*buffer))
        continue;
      bool sized = false;
      std::optional<exprt> size;
      for(const auto i : read->second.size)
      {
        if(i < arguments.size() && file_size(function, arguments[i], 0))
        {
          sized = true;
          size = arguments[i];
        }
      }
      if(!sized || !allocated(function, *buffer))
        continue;
      readt r;
      r.kind = read_kindt::FILE_SIZE;
      r.site = t;
      r.buffer = *buffer;
      r.primitive = name;
      r.how = "a read of the file's size into `" + variable(*buffer) +
              "` with " + name + " (" + where(t) + ")";
      if(
        read->second.stream.has_value() &&
        *read->second.stream < arguments.size())
      {
        r.source =
          origin(function, arguments[*read->second.stream], 0, !summary);
      }
      if(size.has_value())
        r.cap = cap_of(function, *size);
      result.push_back(std::move(r));
      continue;
    }
    if(is_library(callee))
      continue;
    const auto &h = helper(callee);
    if(!h.has_value())
      continue;
    const auto buffer = buffer_of(h->out);
    if(!buffer.has_value())
      continue;
    readt r = h->read;
    r.kind =
      h->read.kind == read_kindt::MAP ? read_kindt::MAP : read_kindt::HELPER;
    r.site = t;
    r.producer.reset();
    r.buffer = *buffer;
    r.chain.insert(
      r.chain.begin(),
      perf_aspace_display_name(callee) + " (" + where(t) + ")");
    r.source = map_source(function, t, h->read.source, !summary);
    result.push_back(std::move(r));
  }
  return result;
}

const std::optional<helpert> &m1r_analysist::helper(const irep_idt &function)
{
  const auto known = helpers.find(function);
  if(known != helpers.end())
    return known->second;
  static const std::optional<helpert> none;
  if(
    !helpers_in_progress.insert(function).second ||
    helpers_in_progress.size() > 6)
    return none;
  std::optional<helpert> result;
  for(const auto &r : own_reads(function, true))
  {
    usest u = uses_of(function, r);
    if(!u.returned && !u.out_parameter.has_value())
      continue;
    helpert h;
    h.out = u.out_parameter;
    h.read = r;
    h.read.inner.join_flags(u, perf_aspace_display_name(function) + ": ", true);
    h.read.inner.passes = r.inner.passes;
    for(const auto &p : u.passes)
      h.read.inner.passes.push_back(
        perf_aspace_display_name(function) + ": " + p);
    result = h;
    break;
  }
  helpers_in_progress.erase(function);
  return helpers[function] = result;
}

/// \return true if \p name says that a function makes a new object from
///   what it is given (a parser, a decoder, a loader), so that its result is
///   no position in the buffer and the call reads the whole buffer
bool is_parser_name(const std::string &name)
{
  static const std::set<std::string> table{
    "parse",
    "parser",
    "load",
    "loads",
    "decode",
    "deserialize",
    "deserialise",
    "unpack",
    "tokener",
    "tokenize",
    "tokenise",
    "compile",
    "import",
    "scan",
    "new",
    "create",
    "from"};
  for(const auto &w : words(name))
  {
    if(table.count(w) != 0)
      return true;
  }
  return false;
}

/// \return true if the lvalue \p lhs writes through a pointer
bool through_pointer(const exprt &lhs)
{
  if(lhs.id() == ID_dereference)
    return true;
  if(lhs.id() == ID_member)
    return through_pointer(to_member_expr(lhs).compound());
  if(lhs.id() == ID_index)
    return through_pointer(to_index_expr(lhs).array());
  if(lhs.id() == ID_typecast)
    return through_pointer(to_typecast_expr(lhs).op());
  return false;
}

/// \return true if the lvalue \p lhs is an element of an array
bool array_element(const exprt &lhs)
{
  if(lhs.id() == ID_index)
    return true;
  if(lhs.id() == ID_member)
    return array_element(to_member_expr(lhs).compound());
  if(lhs.id() == ID_typecast)
    return array_element(to_typecast_expr(lhs).op());
  return false;
}

/// \return true if the member \p member of a dereference is a length (JVM
///   arrays and perf_jvm's collections)
bool is_length_member(const irep_idt &member)
{
  return member == "length" || member == "size" || member == "len";
}

bool m1r_analysist::data_derived(
  const irep_idt &function,
  const exprt &expr,
  const std::set<irep_idt> &positions,
  std::set<irep_idt> &visited)
{
  std::vector<dereft> reads;
  collect_reads(expr, reads);
  for(const auto &d : reads)
  {
    // the buffer's bytes (or a record cast from them), not a member of a
    // structure that holds positions
    const auto root = root_of(d.pointer);
    if(!root.has_value() || !based_on(d.pointer, positions))
      continue;
    const symbolt *symbol = nullptr;
    if(ns.lookup(*root, symbol))
      continue;
    const typet &type = symbol->type;
    const typet *element =
      type.id() == ID_pointer ? &to_pointer_type(type).base_type()
      : type.id() == ID_array ? &to_array_type(type).element_type()
                              : nullptr;
    if(
      element != nullptr && element->id() != ID_struct_tag &&
      element->id() != ID_struct && element->id() != ID_union_tag)
    {
      return true;
    }
  }
  if(visited.size() > 32)
    return false;
  const std::set<irep_idt> symbols = symbols_of(expr);
  const goto_functiont *body = body_of(function);
  if(body == nullptr)
    return false;
  for(const auto &s : symbols)
  {
    if(!is_local(s) || !visited.insert(s).second)
      continue;
    // an offset that only grows from a constant (`offset += size` of each
    // record) walks forward, whatever it adds
    bool monotone = true, assigned = false;
    forall_goto_program_instructions(t, body->body)
    {
      if(
        !t->is_assign() || t->assign_lhs().id() != ID_symbol ||
        to_symbol_expr(t->assign_lhs()).get_identifier() != s)
      {
        continue;
      }
      assigned = true;
      const exprt &rhs = skip_typecast(t->assign_rhs());
      const bool self =
        rhs.id() == ID_plus && std::any_of(
                                 rhs.operands().begin(),
                                 rhs.operands().end(),
                                 [&s](const exprt &op)
                                 {
                                   const exprt &o = skip_typecast(op);
                                   return o.id() == ID_symbol &&
                                          to_symbol_expr(o).identifier() == s;
                                 });
      monotone &= self || rhs.is_constant();
    }
    if(assigned && monotone)
      continue;
    forall_goto_program_instructions(t, body->body)
    {
      if(
        t->is_assign() && t->assign_lhs().id() == ID_symbol &&
        to_symbol_expr(t->assign_lhs()).get_identifier() == s &&
        data_derived(function, t->assign_rhs(), positions, visited))
      {
        return true;
      }
      if(!t->is_function_call() || t->call_function().id() != ID_symbol)
        continue;
      const std::string &name =
        name_of(to_symbol_expr(t->call_function()).get_identifier());
      const auto &arguments = t->call_arguments();
      const bool defines = t->call_lhs().id() == ID_symbol &&
                           to_symbol_expr(t->call_lhs()).get_identifier() == s;
      bool written = false;
      if(name.find("sscanf") != std::string::npos)
      {
        for(std::size_t i = 2; i < arguments.size(); ++i)
          written |= root_of(arguments[i]) == s;
      }
      if(!defines && !written)
        continue;
      if(
        library_usage(name) == usaget::LENGTH ||
        read_functions().count(name) != 0)
      {
        continue;
      }
      for(const auto &a : arguments)
      {
        if(based_on(a, positions) && carries_pointer(a.type()))
          return true;
        if(data_derived(function, a, positions, visited))
          return true;
      }
    }
  }
  return false;
}

usest m1r_analysist::uses(
  const irep_idt &function,
  const std::set<irep_idt> &buffers,
  const std::vector<targett> &from,
  const std::set<unsigned> &excluded,
  const std::optional<targett> &site,
  std::size_t depth)
{
  usest result;
  const goto_functiont *body = body_of(function);
  if(body == nullptr)
    return result;
  // the region: the instructions reachable from `from`, outside `excluded`
  std::set<unsigned> region;
  std::vector<targett> todo = from;
  while(!todo.empty())
  {
    const targett t = todo.back();
    todo.pop_back();
    if(
      excluded.count(t->location_number) != 0 ||
      !region.insert(t->location_number).second)
    {
      continue;
    }
    for(const auto &s : body->body.get_successors(t))
      todo.push_back(s);
  }
  std::vector<targett> instructions;
  forall_goto_program_instructions(t, body->body)
  {
    if(region.count(t->location_number) != 0)
      instructions.push_back(t);
  }

  auto callee_of = [](targett t) -> irep_idt
  {
    if(t->call_function().id() == ID_symbol)
      return to_symbol_expr(t->call_function()).get_identifier();
    return {};
  };
  auto usage_of = [this](const irep_idt &callee) -> std::optional<usaget>
  {
    if(callee.empty())
      return {};
    const std::string &name = name_of(callee);
    if(auto u = library_usage(name))
      return u;
    if(jvm || rust || name.compare(0, 10, "perf_jvm::") == 0)
      return library_usage(method_of(callee));
    return {};
  };

  // a buffer that the function was given: its caller holds it
  for(const auto &b : buffers)
  {
    const auto index = parameter_index(function, b);
    if(index.has_value() && site.has_value() && !result.out_parameter)
      result.out_parameter = index;
  }
  // the positions in the buffer: a fixpoint over the region
  std::set<irep_idt> positions = buffers;
  bool tokeniser = false;
  for(std::size_t round = 0; round < 8; ++round)
  {
    const std::size_t before = positions.size();
    for(const auto &t : instructions)
    {
      if(t->is_assign())
      {
        const exprt &lhs = t->assign_lhs();
        const exprt &rhs = t->assign_rhs();
        if(!carries_pointer(rhs.type()) || !based_on(rhs, positions))
          continue;
        if(lhs.id() == ID_symbol)
        {
          if(is_local(to_symbol_expr(lhs).get_identifier()))
            positions.insert(to_symbol_expr(lhs).get_identifier());
        }
        else if(!through_pointer(lhs) && !array_element(lhs))
        {
          const auto root = root_of(lhs);
          if(root.has_value() && is_local(*root))
            positions.insert(*root);
        }
        continue;
      }
      if(!t->is_function_call())
        continue;
      const irep_idt callee = callee_of(t);
      const std::string name = callee.empty() ? std::string{} : name_of(callee);
      const auto &arguments = t->call_arguments();
      std::optional<std::size_t> position;
      for(std::size_t i = 0; i < arguments.size() && !position.has_value(); ++i)
      {
        if(
          carries_pointer(arguments[i].type()) &&
          based_on(arguments[i], positions))
        {
          position = i;
        }
      }
      const bool null_token =
        tokeniser &&
        (name == "strtok" || name == "strtok_r" || name == "__strtok_r");
      if(!position.has_value() && !null_token)
        continue;
      const exprt &lhs = t->call_lhs();
      const bool lhs_local =
        lhs.id() == ID_symbol && is_local(to_symbol_expr(lhs).get_identifier());
      auto add_lhs = [&]()
      {
        if(lhs_local)
          positions.insert(to_symbol_expr(lhs).get_identifier());
      };
      const auto usage = usage_of(callee);
      if(usage == usaget::SEARCH)
      {
        add_lhs();
        if(name == "strtok" || name == "strtok_r" || name == "__strtok_r")
          tokeniser = true;
        if((name == "strtok_r" || name == "__strtok_r") && arguments.size() > 2)
        {
          if(const auto root = root_of(arguments[2]))
            positions.insert(*root);
        }
      }
      else if(usage == usaget::READ)
      {
        if(name.find("strto") != std::string::npos && arguments.size() > 1)
        {
          if(const auto root = root_of(arguments[1]))
          {
            if(is_local(*root))
              positions.insert(*root);
          }
        }
      }
      else if(
        usage == usaget::VIEW || usage == usaget::ITERATE ||
        is_reallocation(name))
      {
        add_lhs();
      }
      else if(name.find(".<init>") != std::string::npos && *position >= 1)
      {
        // a JVM object made from the buffer (`new String(bytes)`)
        if(const auto root = root_of(arguments.front()))
          positions.insert(*root);
      }
      else if(!callee.empty() && !is_library(callee))
      {
        for(std::size_t i = 0; i < arguments.size(); ++i)
        {
          if(
            based_on(arguments[i], positions) &&
            uses_of_parameter(callee, i, depth + 1).returned)
          {
            add_lhs();
          }
        }
      }
      else if(
        !usage.has_value() && lhs_local && lhs.type().id() == ID_pointer &&
        is_library(callee) && !jvm && !is_parser_name(name))
      {
        // a function with unknown effects that returns a pointer: assumed
        // to be a position (unless it is named for parsing or decoding: it
        // returns what it makes)
        add_lhs();
      }
    }
    if(positions.size() == before)
      break;
  }

  // the positions that are the start of the buffer: copies of it
  std::set<irep_idt> starts;
  {
    std::set<irep_idt> advanced;
    for(const auto &t : instructions)
    {
      const exprt *lhs = t->is_assign()          ? &t->assign_lhs()
                         : t->is_function_call() ? &t->call_lhs()
                                                 : nullptr;
      if(lhs == nullptr || lhs->id() != ID_symbol)
        continue;
      const irep_idt &id = to_symbol_expr(*lhs).get_identifier();
      if(positions.count(id) == 0)
        continue;
      bool copy = false;
      if(t->is_assign())
      {
        const exprt &rhs = skip_typecast(t->assign_rhs());
        copy = rhs.id() == ID_symbol && based_on(rhs, buffers);
      }
      else
      {
        const irep_idt callee = callee_of(t);
        const auto usage = usage_of(callee);
        copy = !callee.empty() &&
               (usage == usaget::VIEW || is_reallocation(name_of(callee))) &&
               !t->call_arguments().empty() &&
               based_on(t->call_arguments().front(), buffers);
      }
      if(!copy)
        advanced.insert(id);
    }
    for(const auto &p : positions)
    {
      if(advanced.count(p) == 0)
        starts.insert(p);
    }
  }
  auto is_start = [&](const exprt &pointer)
  {
    if(!based_on(pointer, starts))
      return false;
    std::vector<exprt> offsets;
    bool subtracted = false;
    offsets_of(pointer, offsets, subtracted);
    for(const auto &o : offsets)
    {
      if(!skip_typecast(o).is_constant())
        return false;
    }
    return true;
  };
  auto jumps = [&](const exprt &pointer)
  {
    // a start-relative pointer with an offset taken from the buffer's data
    if(!based_on(pointer, starts))
      return false;
    std::vector<exprt> offsets;
    bool subtracted = false;
    offsets_of(pointer, offsets, subtracted);
    for(const auto &o : offsets)
    {
      std::set<irep_idt> visited;
      if(data_derived(function, o, positions, visited))
        return true;
    }
    return false;
  };

  std::map<unsigned, targett> pass_loops;
  auto pass_loop = [&](targett t) { return pass_loop_of(function, t, site); };
  auto note_read = [&](targett t)
  {
    result.reads = true;
    if(const auto loop = pass_loop(t))
      pass_loops.emplace((*loop)->location_number, *loop);
  };
  std::vector<targett> resets;
  // iterators made outside the pass loops (JVM and Rust collections)
  std::vector<std::pair<targett, std::string>> iterations;
  for(const auto &t : instructions)
  {
    // reads through dereferences
    std::vector<dereft> reads;
    for(const auto &e : perf_read_expressions(*t))
      collect_reads(e, reads);
    for(const auto &d : reads)
    {
      if(!based_on(d.pointer, positions) || is_length_member(d.member))
        continue;
      note_read(t);
      if(result.random.empty() && jumps(d.pointer))
      {
        result.random = "the buffer is read at `" + text(function, d.pointer) +
                        "`, an offset taken from its data (" + where(t) + ")";
      }
    }
    if(t->is_assign())
    {
      const exprt &lhs = t->assign_lhs();
      const exprt &rhs = t->assign_rhs();
      if(!carries_pointer(rhs.type()) || !based_on(rhs, positions))
        continue;
      if(
        lhs.id() == ID_symbol && id2string(to_symbol_expr(lhs).get_identifier())
                                     .compare(0, 10, "__CPROVER_") == 0)
      {
        // instrumentation (`__CPROVER_dead_object`)
        continue;
      }
      if(lhs.id() == ID_symbol)
      {
        const irep_idt &id = to_symbol_expr(lhs).get_identifier();
        if(!is_local(id))
        {
          std::string &reason =
            is_start(rhs) ? result.escapes : result.retained;
          if(reason.empty())
          {
            reason = (is_start(rhs) ? "the buffer is stored in the global `"
                                    : "a pointer into the buffer is stored in "
                                      "the global `") +
                     text(function, lhs) + "` (" + where(t) + ")";
          }
        }
        else if(starts.count(id) == 0 && is_start(rhs))
          resets.push_back(t);
        else if(starts.count(id) == 0 && jumps(rhs) && result.random.empty())
        {
          result.random =
            "`" + text(function, lhs) + " = " + text(function, rhs) +
            "` jumps to an offset taken from the buffer's data (" + where(t) +
            ")";
        }
        continue;
      }
      const auto root = root_of(lhs);
      if(root.has_value() && positions.count(*root) != 0)
        continue;
      if(
        !through_pointer(lhs) && !array_element(lhs) && root.has_value() &&
        is_local(*root))
      {
        continue;
      }
      std::optional<std::size_t> parameter;
      if(
        lhs.id() == ID_dereference && root.has_value() &&
        skip_typecast(to_dereference_expr(lhs).pointer()).id() == ID_symbol)
      {
        parameter = parameter_index(function, *root);
      }
      if(parameter.has_value() && is_start(rhs))
      {
        if(!result.out_parameter.has_value())
          result.out_parameter = parameter;
      }
      else if(is_start(rhs))
      {
        if(result.escapes.empty())
        {
          result.escapes = "the buffer is stored in `" + text(function, lhs) +
                           "` (" + where(t) + ")";
        }
      }
      else if(result.retained.empty())
      {
        result.retained = "a pointer into the buffer is stored in `" +
                          text(function, lhs) + "` (" + where(t) + ")";
      }
      continue;
    }
    if(t->is_set_return_value())
    {
      if(
        carries_pointer(t->return_value().type()) &&
        based_on(t->return_value(), positions))
      {
        result.returned = true;
      }
      continue;
    }
    if(!t->is_function_call())
      continue;
    const irep_idt callee = callee_of(t);
    const std::string name =
      callee.empty() ? std::string{"a function pointer"} : name_of(callee);
    const auto usage = usage_of(callee);
    const auto &arguments = t->call_arguments();
    const bool in_loop = pass_loop(t).has_value();
    bool counted = false;
    const bool null_token =
      tokeniser &&
      (name == "strtok" || name == "strtok_r" || name == "__strtok_r");
    if(null_token)
      note_read(t);
    // a function of the model or with unknown effects given the buffer's
    // start, or a pointer into it, with an offset taken from its data
    // (`get_u32(buffer, offset)`, `parse(buffer + offset)`): random access
    if(!usage.has_value() && result.random.empty())
    {
      bool given_start = false;
      for(const auto &a : arguments)
      {
        if(!carries_pointer(a.type()))
          continue;
        if(based_on(a, positions) && jumps(a) && result.random.empty())
        {
          result.random = "`" + text(function, a) + "` is passed to " + name +
                          ", an offset taken from the buffer's data (" +
                          where(t) + ")";
        }
        given_start |= is_start(a);
      }
      // (the offset only matters to a function whose reads are known)
      given_start &= !callee.empty() && !is_library(callee);
      for(const auto &a : arguments)
      {
        if(!given_start || !result.random.empty())
          break;
        std::set<irep_idt> visited;
        if(
          !carries_pointer(a.type()) &&
          data_derived(function, a, positions, visited))
        {
          result.random = name + " is given the buffer and `" +
                          text(function, a) +
                          "`, an offset taken from its data (" + where(t) + ")";
        }
      }
    }
    for(std::size_t i = 0; i < arguments.size(); ++i)
    {
      if(
        !carries_pointer(arguments[i].type()) ||
        !based_on(arguments[i], positions))
      {
        continue;
      }
      const bool start = is_start(arguments[i]);
      const std::string call = name + " (" + where(t) + ")";
      if(usage == usaget::FREE)
      {
        if(result.frees.size() < 3)
          result.frees.push_back(where(t));
        continue;
      }
      if(
        !callee.empty() && (read_all_primitive(name).has_value() ||
                            read_functions().count(name) != 0))
      {
        // the next read into the buffer (in a loop around the read-all):
        // it writes the buffer
        continue;
      }
      if(usage == usaget::KEEP)
      {
        if(result.retained.empty())
        {
          result.retained = name +
                            " keeps the buffer for reads at any "
                            "position (" +
                            where(t) + ")";
        }
        continue;
      }
      if(
        usage == usaget::LENGTH || usage == usaget::VIEW ||
        is_reallocation(name))
        continue;
      if(usage == usaget::SEARCH || usage == usaget::READ)
      {
        note_read(t);
        continue;
      }
      if(usage == usaget::COPY)
      {
        if(i >= 1)
          note_read(t);
        continue;
      }
      if(usage == usaget::RANDOM)
      {
        if(result.random.empty())
          result.random =
            name + " sorts or searches the buffer (" + where(t) + ")";
        continue;
      }
      if(usage == usaget::RETAIN)
      {
        // (the container is the first argument; Rust's collect consumes
        // an iterator of positions into a new collection)
        if(
          (i >= 1 || method_of(callee) == "collect") && result.retained.empty())
        {
          result.retained =
            name + " stores a pointer into the buffer in a container (" +
            where(t) + ")";
        }
        continue;
      }
      if(usage == usaget::CONSUME || usage == usaget::ITERATE)
      {
        note_read(t);
        if(!in_loop && !counted && usage == usaget::ITERATE)
        {
          // the loop after it may be the iteration
          iterations.emplace_back(t, "an iteration by " + call);
          counted = true;
        }
        else if(!in_loop && !counted)
        {
          result.passes.push_back("a call of " + call);
          counted = true;
        }
        else if(in_loop && start && result.repeated.empty())
        {
          result.repeated =
            call +
            " reads the buffer from its start in each "
            "iteration of the loop at " +
            perf_aspace_location_text(loop_location(function, *pass_loop(t)));
        }
        continue;
      }
      if(!callee.empty() && !is_library(callee))
      {
        const usest &s = uses_of_parameter(callee, i, depth + 1);
        result.join_flags(s, perf_aspace_display_name(callee) + ": ", start);
        if(s.reads)
          note_read(t);
        if(!in_loop && !counted)
        {
          for(const auto &p : s.passes)
          {
            result.passes.push_back(
              "in " + perf_aspace_display_name(callee) + " (" + where(t) +
              "): " + p);
          }
          counted = !s.passes.empty();
        }
        else if(
          in_loop && start && !s.passes.empty() && result.repeated.empty())
        {
          result.repeated =
            perf_aspace_display_name(callee) + " (" + where(t) +
            ") reads the buffer from its start in each "
            "iteration of the loop at " +
            perf_aspace_location_text(loop_location(function, *pass_loop(t)));
        }
        continue;
      }
      // a function with unknown effects: assumed to read the buffer once
      note_read(t);
      if(result.assumed.size() < 4)
        result.assumed.push_back(
          call_text(function, t) + " (" + where(t) + ")");
      if(!in_loop && (start || is_parser_name(name)) && !counted)
      {
        result.passes.push_back("a call of " + call + " (assumed)");
        counted = true;
      }
    }
  }
  for(const auto &t : resets)
  {
    const auto loop = pass_loop(t);
    if(
      loop.has_value() && pass_loops.count((*loop)->location_number) != 0 &&
      result.repeated.empty())
    {
      result.repeated =
        "`" + text(function, t->assign_lhs()) +
        "` is set back to the start of the buffer in the loop "
        "at " +
        perf_aspace_location_text(loop_location(function, *loop)) + " (" +
        where(t) + ")";
    }
  }
  // an iterator made before a pass loop is that loop's iteration: the
  // latest one before each loop's header
  std::set<std::size_t> absorbed;
  for(const auto &l : pass_loops)
  {
    std::optional<std::size_t> latest;
    for(std::size_t i = 0; i < iterations.size(); ++i)
    {
      if(
        absorbed.count(i) == 0 &&
        iterations[i].first->location_number < l.first &&
        (!latest.has_value() || iterations[i].first->location_number >
                                  iterations[*latest].first->location_number))
      {
        latest = i;
      }
    }
    if(latest.has_value())
      absorbed.insert(*latest);
  }
  for(std::size_t i = 0; i < iterations.size(); ++i)
  {
    if(absorbed.count(i) == 0)
      result.passes.push_back(iterations[i].second);
  }
  std::vector<std::string> own;
  for(const auto &l : pass_loops)
  {
    result.pass_loops.push_back(l.second);
    own.push_back(
      "the loop at " +
      perf_aspace_location_text(loop_location(function, l.second)));
  }
  result.passes.insert(result.passes.begin(), own.begin(), own.end());
  return result;
}

usest m1r_analysist::uses_of(const irep_idt &function, const readt &read)
{
  const goto_functiont *body = body_of(function);
  std::vector<targett> from;
  std::set<unsigned> excluded;
  if(read.producer.has_value())
  {
    const auto &loop = loops(function).loop_map.at(*read.producer);
    for(const auto &t : loop)
      excluded.insert(t->location_number);
    for(const auto &t : loop)
    {
      for(const auto &s : body->body.get_successors(t))
      {
        if(excluded.count(s->location_number) == 0)
          from.push_back(s);
      }
    }
  }
  else
  {
    for(const auto &s : body->body.get_successors(read.site))
      from.push_back(s);
  }
  return uses(function, {read.buffer}, from, excluded, read.site, 0);
}

const usest &m1r_analysist::uses_of_parameter(
  const irep_idt &function,
  std::size_t index,
  std::size_t depth)
{
  const auto key = std::make_pair(function, index);
  const auto known = parameter_uses.find(key);
  if(known != parameter_uses.end())
    return known->second;
  static usest unknown;
  const goto_functiont *body = body_of(function);
  if(
    body == nullptr || index >= body->parameter_identifiers.size() ||
    body->parameter_identifiers[index].empty() || depth > 4 ||
    !parameters_in_progress.insert(key).second)
  {
    unknown = usest{};
    unknown.reads = true;
    unknown.assumed.push_back(
      perf_aspace_display_name(function) + " (not followed further)");
    return unknown;
  }
  usest result = uses(
    function,
    {body->parameter_identifiers[index]},
    {body->body.instructions.begin()},
    {},
    {},
    depth);
  parameters_in_progress.erase(key);
  return parameter_uses[key] = result;
}

std::string m1r_analysist::per_request(const irep_idt &function, targett site)
{
  // the callers up to 5 calls up: a loop around the call that waits for
  // events
  std::vector<std::pair<irep_idt, targett>> level{{function, site}};
  std::set<irep_idt> seen{function};
  for(std::size_t depth = 0; depth < 6 && !level.empty(); ++depth)
  {
    std::vector<std::pair<irep_idt, targett>> next;
    for(const auto &l : level)
    {
      for(const auto &header : loops_of(l.first, l.second))
      {
        const auto &loop = loops(l.first).loop_map.at(header);
        for(const auto &t : loop)
        {
          if(
            t->is_function_call() && t->call_function().id() == ID_symbol &&
            perf_aspace_is_event_wait(
              to_symbol_expr(t->call_function()).get_identifier()))
          {
            return "per request: in the event loop of " +
                   perf_aspace_display_name(l.first) + " at " +
                   perf_aspace_location_text(loop_location(l.first, header));
          }
        }
      }
      const auto sites = callers.find(l.first);
      if(sites == callers.end())
        continue;
      for(const auto &s : sites->second)
      {
        if(seen.insert(s.first).second && next.size() < 64)
          next.push_back(s);
      }
    }
    level = std::move(next);
  }
  return {};
}

std::optional<perf_size_gatet>
m1r_analysist::trip_count(const irep_idt &function, targett header)
{
  const goto_functiont *body = body_of(function);
  if(gating == nullptr || body == nullptr || !perf_analysed(*body))
    return {};
  auto &context = contexts[function];
  if(context == nullptr)
  {
    context = std::make_unique<function_contextt>(
      function, *body, ns, no_summaries, no_type_facts);
  }
  const natural_loopst::loopt &loop = loops(function).loop_map.at(header);
  loop_contextt l;
  l.header = header;
  l.loop = &loop;
  for(const auto &t : loop)
  {
    const exprt *lhs = t->is_assign()          ? &t->assign_lhs()
                       : t->is_function_call() ? &t->call_lhs()
                                               : nullptr;
    if(t->is_function_call())
      l.calls.push_back(t);
    if(t->is_decl())
      l.declared.insert(t->decl_symbol().identifier());
    if(lhs != nullptr && lhs->is_not_nil())
    {
      if(lhs->id() == ID_symbol)
        l.assigned.insert(to_symbol_expr(*lhs).identifier());
      else
      {
        const exprt &root = perf_lhs_root(*lhs);
        if(root.id() == ID_symbol)
          l.partially_assigned.insert(to_symbol_expr(root).identifier());
        l.memory_writes.push_back(t);
      }
    }
    for(const auto &s : body->body.get_successors(t))
    {
      if(s == header)
      {
        l.latches.push_back(t);
        break;
      }
    }
  }
  perf_findingt finding;
  finding.finding_class = "M1r";
  finding.work.kind = perf_workt::kindt::ITERATIONS;
  gating->gate(*context, l, {}, finding);
  return finding.size;
}

/// The words of \p read and \p function that say configuration or data.
void classify_words(
  const std::vector<std::string> &texts,
  std::set<std::string> &config,
  std::set<std::string> &data)
{
  for(const auto &text : texts)
  {
    for(const auto &w : words(text))
    {
      if(is_config_word(w))
        config.insert(w);
      else if(is_data_word(w))
        data.insert(w);
    }
  }
}

/// \return the words of \p set joined by ", "
std::string word_list(const std::set<std::string> &set)
{
  std::string result;
  for(const auto &w : set)
    result += (result.empty() ? "" : ", ") + w;
  return result;
}

/// \return true if \p file is test code (as S1 ranks it down)
bool is_test_file(const std::string &file)
{
  for(const char *d : {"/test/", "/tests/", "/testsuite/", "/unittest/"})
  {
    if(file.find(d) != std::string::npos)
      return true;
  }
  const std::size_t slash = file.rfind('/');
  const std::string base =
    slash == std::string::npos ? file : file.substr(slash + 1);
  return base.compare(0, 4, "test") == 0 ||
         (base.size() > 6 && base.compare(base.size() - 6, 6, "test.c") == 0);
}

void m1r_analysist::findings(
  std::vector<perf_findingt> &findings_out,
  std::vector<perf_findingt> &dropped,
  messaget &log)
{
  {
    perf_gating_optionst options;
    options.exported_functions = exported;
    gating = std::make_unique<perf_gatingt>(
      goto_model, ns, options, log.get_message_handler());
  }
  std::size_t reads = 0, helper_results = 0;
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!f.second.body_available() || is_library(f.first))
      continue;
    if(f.first == goto_functionst::entry_point())
      continue;
    if(!perf_analysed(f.second))
      continue;
    for(const auto &r : own_reads(f.first, false))
    {
      ++reads;
      usest u = uses_of(f.first, r);
      perf_findingt finding;
      finding.finding_class = "M1r";
      finding.function = f.first;
      finding.site_location = r.site->source_location();
      finding.loop_location = r.site->source_location();
      finding.callee = r.primitive;
      finding.operation = call_text(f.first, r.site);
      if(u.returned || u.out_parameter.has_value())
      {
        // a helper: its callers hold the buffer
        ++helper_results;
        const auto sites = callers.find(f.first);
        if(sites != callers.end() && !sites->second.empty())
          continue;
        finding.reason =
          "the buffer is returned to the caller, and the model "
          "has no call of " +
          perf_aspace_display_name(f.first);
        dropped.push_back(std::move(finding));
        continue;
      }
      if(!is_local(r.buffer))
      {
        finding.reason =
          "the buffer escapes, its uses are not followed: it "
          "is the global `" +
          variable(r.buffer) + "`";
        dropped.push_back(std::move(finding));
        continue;
      }
      // the uses inside helpers first
      usest all = r.inner;
      all.join_flags(u, "", true);
      all.passes.insert(all.passes.end(), u.passes.begin(), u.passes.end());
      std::string reason;
      if(!all.escapes.empty())
        reason =
          "the buffer escapes, its uses are not followed: " + all.escapes;
      else if(!all.retained.empty())
        reason = "the input is kept: " + all.retained;
      else if(!all.random.empty())
        reason = "random access: " + all.random;
      else if(!all.repeated.empty())
        reason = "more than one pass: " + all.repeated;
      else if(all.passes.size() > 1)
      {
        reason = "more than one pass:";
        for(std::size_t i = 0; i < all.passes.size() && i < 3; ++i)
          reason += (i == 0 ? " " : "; ") + all.passes[i];
      }
      else if(all.passes.empty())
      {
        reason = all.reads ? "no pass over the buffer: only reads at fixed "
                             "positions"
                           : "no pass over the buffer was found";
      }
      if(!reason.empty())
      {
        finding.reason = reason;
        dropped.push_back(std::move(finding));
        continue;
      }

      // a finding
      const std::string &pass = all.passes.front();
      if(u.pass_loops.size() == 1)
        finding.loop_location = loop_location(f.first, u.pass_loops.front());
      finding.evidence =
        all.assumed.empty() ? perf_evidencet::PROVEN : perf_evidencet::ASSUMED;
      const sourcet &source = r.source;
      const origint best = source.best();
      std::string input;
      for(const auto &e : source.evidence)
        input += (input.empty() ? "" : "; ") + e;
      if(input.empty())
        input = as_string(best);
      std::string origins;
      for(const auto o : source.origins)
        origins += (origins.empty() ? "" : ", ") + as_string(o);

      finding.size_expression =
        "peak memory proportional to the input: the whole input is held "
        "in one buffer (" +
        r.how + ") while one forward pass reads it (" + pass + ")";
      finding.fix =
        "process the input as it arrives, with a bounded buffer: read "
        "lines or blocks through a buffered reader (getline or fgets on a "
        "FILE stream, fread of fixed blocks; BufRead::lines in Rust; "
        "BufferedReader.readLine in Java) and run the pass on each piece; "
        "keep the reads buffered, or the patch makes the small reads that "
        "S1 reports";
      finding.notes.push_back("read-all: " + r.how);
      for(const auto &c : r.chain)
        finding.notes.push_back("through: " + c);
      finding.notes.push_back("input: " + origins + ": " + input);
      finding.notes.push_back("pass: " + pass + ", forward only");
      for(const auto &p : r.inner.passes)
      {
        if(p != pass)
          finding.notes.push_back("pass in a helper: " + p);
      }
      if(!all.frees.empty())
        finding.notes.push_back("lifetime: freed at " + all.frees.front());
      else
        finding.notes.push_back("lifetime: not freed in this function");
      for(const auto &a : all.assumed)
        finding.notes.push_back("assumed: " + a + " reads the buffer once");

      // the program's kind
      const std::string request = per_request(f.first, r.site);
      std::string program;
      int program_score = 0;
      if(!request.empty() || best == origint::NETWORK)
      {
        program =
          request.empty() ? "per connection: the input is a socket" : request;
        program_score = 3;
      }
      else if(has_main)
      {
        program =
          "a program (main), without an event loop around the read: "
          "a one-shot tool";
        program_score = 2;
      }
      else
      {
        program = "a library: the input is the caller's";
        program_score = 1;
      }
      finding.notes.push_back("program: " + program);

      // words of configuration and of data
      std::vector<std::string> texts{
        perf_aspace_display_name(f.first), variable(r.buffer)};
      for(const auto &c : r.chain)
        texts.push_back(c.substr(0, c.find(' ')));
      texts.insert(texts.end(), source.literals.begin(), source.literals.end());
      std::set<std::string> config, data;
      classify_words(texts, config, data);

      // the size
      perf_size_gatet size;
      size.saving = "peak O(n) -> O(B)";
      size.trip_count = "the size of the input (n bytes)";
      size.work =
        "each byte is read once, in order; B is the bounded "
        "buffer (a block or the longest line)";
      for(const auto &e : source.evidence)
        size.evidence.push_back(e);
      const bool large_origin =
        best == origint::NETWORK || best == origint::STANDARD_INPUT ||
        best == origint::COMMAND_LINE || best == origint::INPUT ||
        best == origint::DIRECTORY;
      std::optional<perf_size_gatet> trip;
      if(u.pass_loops.size() == 1)
        trip = trip_count(f.first, u.pass_loops.front());
      if(r.map)
      {
        size.category = perf_size_categoryt::SMALL;
        size.reason =
          "a file mapping: its pages are page cache that the "
          "kernel can reclaim, not anonymous memory";
      }
      else if(!r.cap.empty())
      {
        size.category = perf_size_categoryt::SMALL;
        size.reason = r.cap;
      }
      else if(best == origint::CONSTANT || best == origint::ENVIRONMENT)
      {
        size.category = perf_size_categoryt::SMALL;
        size.reason = best == origint::CONSTANT
                        ? "a constant path: a configuration or system file"
                        : "a path from the environment: a configuration file";
      }
      else if(!config.empty() && data.empty())
      {
        size.category = perf_size_categoryt::SMALL;
        size.reason = "the names say configuration (" + word_list(config) + ")";
      }
      else if(
        trip.has_value() && trip->category == perf_size_categoryt::SMALL &&
        !trip->reason.empty() &&
        trip->reason.find("at most") != std::string::npos)
      {
        size.category = perf_size_categoryt::SMALL;
        size.reason = "the pass runs a small number of times: " + trip->reason;
      }
      else if(large_origin)
        size.category = perf_size_categoryt::LARGE;
      else
      {
        size.category = perf_size_categoryt::UNKNOWN;
        size.reason = "the input's origin is " + as_string(best);
      }
      if(trip.has_value())
        finding.notes.push_back("pass trip count: " + trip->trip_count);

      // the rank
      const int tier = size.category == perf_size_categoryt::SMALL ? 0
                       : best == origint::NETWORK ||
                           best == origint::STANDARD_INPUT ||
                           best == origint::COMMAND_LINE
                         ? 3
                       : best == origint::INPUT || best == origint::DIRECTORY ||
                           best == origint::PARAMETER
                         ? 2
                         : 1;
      const int trip_score = !trip.has_value()                              ? 1
                             : trip->category == perf_size_categoryt::LARGE ? 2
                             : trip->category == perf_size_categoryt::UNKNOWN
                               ? 1
                               : 0;
      double rank =
        tier * 1000 + program_score * 100 + (data.empty() ? 0 : 20) +
        (finding.evidence == perf_evidencet::PROVEN ? 20 : 10) + trip_score;
      json_arrayt factors;
      std::string factor_text;
      auto factor = [&](const std::string &name, double value)
      {
        rank *= value;
        json_objectt o;
        std::ostringstream v;
        v << value;
        o["name"] = json_stringt{name};
        o["factor"] = json_stringt{v.str()};
        factors.push_back(std::move(o));
        factor_text +=
          (factor_text.empty() ? " (" : ", ") + name + " x" + v.str();
      };
      bool test = is_test_file(id2string(r.site->source_location().get_file()));
      for(const auto &w : words(perf_aspace_display_name(f.first)))
        test |= w == "test" || w == "tests" || w == "selftest";
      if(test)
        factor("test code", 0.3);
      // (initialisation, not P1's set-up words: loading and opening a file
      // is what M1r is about)
      if(perf_aspace_is_init_name(f.first))
        factor("initialisation", 0.3);
      if(!data.empty())
        finding.notes.push_back("data words: " + word_list(data));
      if(!factor_text.empty())
        factor_text += ")";
      finding.notes.push_back(
        "rank: " + std::to_string(static_cast<long long>(rank)) + factor_text);
      finding.score = rank;
      finding.size = size;

      json_objectt details;
      details["readAll"] = json_stringt{as_string(r.kind)};
      details["primitive"] = json_stringt{r.primitive};
      details["site"] = json_stringt{where(r.site)};
      json_arrayt origin_list;
      for(const auto o : source.origins)
        origin_list.push_back(json_stringt{as_string(o)});
      details["origins"] = std::move(origin_list);
      details["input"] = json_stringt{input};
      details["pass"] = json_stringt{pass};
      details["program"] = json_stringt{program};
      details["map"] = jsont::json_boolean(r.map);
      details["factors"] = std::move(factors);
      finding.details = std::move(details);
      findings_out.push_back(std::move(finding));
    }
  }
  std::size_t m1r = 0, small = 0;
  for(const auto &f : findings_out)
  {
    if(f.finding_class != "M1r")
      continue;
    ++m1r;
    small +=
      f.size.has_value() && f.size->category == perf_size_categoryt::SMALL;
  }
  log.status() << "perf-findings: whole input: " << reads
               << " read-all operations (" << helper_results
               << " returned to callers), " << m1r << " M1r findings (" << small
               << " small)" << messaget::eom;
}
} // namespace

void perf_whole_input_findings(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const std::optional<std::set<irep_idt>> &exported,
  bool jvm_model,
  bool rust_model,
  std::vector<perf_findingt> &findings,
  std::vector<perf_findingt> &dropped,
  messaget &log)
{
  m1r_analysist analysis{goto_model, ns, exported, jvm_model, rust_model};
  analysis.findings(findings, dropped, log);
}

namespace
{
/// \return (file, line, column) of \p location, for ordering
std::tuple<std::string, long, long>
position_of(const source_locationt &location)
{
  auto number = [](const irep_idt &text)
  {
    const std::string s = id2string(text);
    return s.empty() ? 0L : std::strtol(s.c_str(), nullptr, 10);
  };
  return std::make_tuple(
    id2string(location.get_file()),
    number(location.get_line()),
    number(location.get_column()));
}
} // namespace

void perf_whole_input_rank(std::vector<perf_findingt> &findings)
{
  std::vector<perf_findingt> result;
  std::vector<perf_findingt> ranked;
  for(auto &f : findings)
  {
    if(f.finding_class == "M1r")
      ranked.push_back(std::move(f));
    else
      result.push_back(std::move(f));
  }
  std::stable_sort(
    ranked.begin(),
    ranked.end(),
    [](const perf_findingt &a, const perf_findingt &b)
    {
      if(a.score != b.score)
        return a.score > b.score;
      return std::make_pair(
               position_of(a.site_location), position_of(a.loop_location)) <
             std::make_pair(
               position_of(b.site_location), position_of(b.loop_location));
    });
  for(auto &f : ranked)
    result.push_back(std::move(f));
  findings = std::move(result);
}
