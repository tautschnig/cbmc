/*******************************************************************\

Module: Memory effects of C library functions for the ITS translation

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Memory effects of C library functions for the ITS translation

#include "its_library.h"

#include <map>
#include <string>

namespace
{
using effectst = its_library_effectst;

effectst pure()
{
  return {};
}

effectst writes(std::set<std::size_t> arguments)
{
  effectst e;
  e.written_arguments = std::move(arguments);
  return e;
}

effectst streams()
{
  effectst e;
  e.writes_streams = true;
  return e;
}

effectst fresh()
{
  effectst e;
  e.returns_fresh = true;
  return e;
}

effectst unknown()
{
  effectst e;
  e.unknown = true;
  e.captures_arguments = true;
  return e;
}

/// A function writing into argument \p written and returning a pointer
/// into argument \p returned.
effectst writes_returns(std::size_t written, std::size_t returned)
{
  effectst e;
  e.written_arguments.insert(written);
  e.returns_into_argument = returned;
  return e;
}

effectst returns_into(std::size_t argument)
{
  effectst e;
  e.returns_into_argument = argument;
  return e;
}

/// A printf-like function with format argument \p format.
effectst printf_like(std::size_t format, bool stream)
{
  effectst e;
  e.printf_format = format;
  e.writes_streams = stream;
  return e;
}

/// A scanf-like function writing through all arguments from \p from on.
effectst scanf_like(std::size_t from, bool stream)
{
  effectst e;
  e.written_arguments_from = from;
  e.writes_streams = stream;
  return e;
}

effectst operator|(effectst a, const effectst &b)
{
  a.written_arguments.insert(
    b.written_arguments.begin(), b.written_arguments.end());
  if(b.written_arguments_from.has_value())
    a.written_arguments_from = b.written_arguments_from;
  a.written_globals.insert(b.written_globals.begin(), b.written_globals.end());
  a.writes_streams |= b.writes_streams;
  a.unknown |= b.unknown;
  a.captures_arguments |= b.captures_arguments;
  a.returns_fresh |= b.returns_fresh;
  if(b.returns_into_argument.has_value())
    a.returns_into_argument = b.returns_into_argument;
  if(b.printf_format.has_value())
    a.printf_format = b.printf_format;
  return a;
}

effectst captures()
{
  effectst e;
  e.captures_arguments = true;
  return e;
}

effectst globals(std::set<irep_idt> names)
{
  effectst e;
  e.written_globals = std::move(names);
  return e;
}

const std::map<std::string, effectst> &table()
{
  // clang-format off
  static const std::map<std::string, effectst> map = {
    // Functions that only read memory.
    {"strlen", pure()}, {"strnlen", pure()}, {"strcmp", pure()},
    {"strncmp", pure()}, {"strcasecmp", pure()}, {"strncasecmp", pure()},
    {"strcoll", pure()}, {"strverscmp", pure()}, {"memcmp", pure()},
    {"bcmp", pure()}, {"strspn", pure()}, {"strcspn", pure()},
    {"wcslen", pure()}, {"wcscmp", pure()}, {"wcsncmp", pure()},
    {"wmemcmp", pure()}, {"wcswidth", pure()}, {"mbsinit", pure()},
    {"abs", pure()}, {"labs", pure()}, {"llabs", pure()},
    {"imaxabs", pure()}, {"toupper", pure()}, {"tolower", pure()},
    {"towupper", pure()}, {"towlower", pure()}, {"isalpha", pure()},
    {"isalnum", pure()}, {"isdigit", pure()}, {"isxdigit", pure()},
    {"isspace", pure()}, {"isupper", pure()}, {"islower", pure()},
    {"isprint", pure()}, {"ispunct", pure()}, {"iscntrl", pure()},
    {"isgraph", pure()}, {"isblank", pure()}, {"isascii", pure()},
    {"iswspace", pure()}, {"iswalpha", pure()}, {"iswalnum", pure()},
    {"iswdigit", pure()}, {"iswprint", pure()}, {"iswupper", pure()},
    {"iswlower", pure()}, {"iswpunct", pure()}, {"iswcntrl", pure()},
    {"iswgraph", pure()}, {"iswblank", pure()}, {"iswxdigit", pure()},
    {"wcwidth", pure()}, {"btowc", pure()}, {"wctob", pure()},
    {"c_isdigit", pure()}, {"c_isspace", pure()}, {"c_isalpha", pure()},
    {"c_isalnum", pure()}, {"c_isupper", pure()}, {"c_islower", pure()},
    {"c_toupper", pure()}, {"c_tolower", pure()}, {"c_isxdigit", pure()},
    {"c_isprint", pure()}, {"c_iscntrl", pure()}, {"c_ispunct", pure()},
    {"c_isgraph", pure()}, {"c_isblank", pure()}, {"c_isascii", pure()},
    {"c_strcasecmp", pure()}, {"c_strncasecmp", pure()},
    {"__ctype_b_loc", pure()}, {"__ctype_toupper_loc", pure()},
    {"__ctype_tolower_loc", pure()}, {"__ctype_get_mb_cur_max", pure()},
    {"__errno_location", pure()}, {"__builtin_expect", pure()},
    {"__builtin_object_size", pure()},
    {"__builtin_dynamic_object_size", pure()},
    {"__builtin_constant_p", pure()}, {"__builtin_clz", pure()},
    {"__builtin_clzl", pure()}, {"__builtin_clzll", pure()},
    {"__builtin_ctz", pure()}, {"__builtin_ctzl", pure()},
    {"__builtin_ctzll", pure()}, {"__builtin_popcount", pure()},
    {"__builtin_popcountl", pure()}, {"__builtin_popcountll", pure()},
    {"ffs", pure()}, {"ffsl", pure()}, {"ffsll", pure()},
    {"__builtin_bswap16", pure()}, {"__builtin_bswap32", pure()},
    {"__builtin_bswap64", pure()},
    {"htons", pure()}, {"htonl", pure()}, {"ntohs", pure()},
    {"ntohl", pure()}, {"getenv", pure()}, {"secure_getenv", pure()},
    {"atoi", pure()}, {"atol", pure()}, {"atoll", pure()}, {"atof", pure()},
    {"dcgettext", pure()}, {"gettext", pure()}, {"dgettext", pure()},
    {"ngettext", pure()}, {"dngettext", pure()}, {"dcngettext", pure()},
    {"nl_langinfo", pure()}, {"setlocale", pure()},
    {"bindtextdomain", pure()}, {"textdomain", pure()},
    {"getpid", pure()}, {"getppid", pure()}, {"getuid", pure()},
    {"geteuid", pure()}, {"getgid", pure()}, {"getegid", pure()},
    {"getpagesize", pure()}, {"sysconf", pure()}, {"isatty", pure()},
    {"fileno", pure()}, {"feof", pure()}, {"ferror", pure()},
    {"close", pure()}, {"open", pure()}, {"openat", pure()},
    {"creat", pure()}, {"lseek", pure()}, {"write", pure()},
    {"pwrite", pure()}, {"unlink", pure()}, {"unlinkat", pure()},
    {"rmdir", pure()}, {"rename", pure()}, {"renameat", pure()},
    {"mkdir", pure()}, {"mkdirat", pure()}, {"chmod", pure()},
    {"fchmod", pure()}, {"fchmodat", pure()}, {"chown", pure()},
    {"fchown", pure()}, {"lchown", pure()}, {"fchownat", pure()},
    {"link", pure()}, {"linkat", pure()}, {"symlink", pure()},
    {"symlinkat", pure()}, {"access", pure()}, {"faccessat", pure()},
    {"chdir", pure()}, {"fchdir", pure()}, {"dup", pure()},
    {"dup2", pure()}, {"fcntl", pure()}, {"fsync", pure()},
    {"fdatasync", pure()}, {"ftruncate", pure()}, {"truncate", pure()},
    {"kill", pure()}, {"raise", pure()}, {"alarm", pure()},
    {"sleep", pure()}, {"umask", pure()}, {"exit", pure()},
    {"_exit", pure()}, {"_Exit", pure()}, {"abort", pure()},
    {"__assert_fail", pure()}, {"__stack_chk_fail", pure()},
    {"mkfifo", pure()}, {"mknod", pure()}, {"mkfifoat", pure()},
    {"mknodat", pure()},
    // Functions that only read memory and return a pointer into an
    // argument.
    {"strchr", returns_into(0)}, {"strrchr", returns_into(0)},
    {"strchrnul", returns_into(0)}, {"strstr", returns_into(0)},
    {"strcasestr", returns_into(0)}, {"strpbrk", returns_into(0)},
    {"memchr", returns_into(0)}, {"memrchr", returns_into(0)},
    {"rawmemchr", returns_into(0)}, {"index", returns_into(0)},
    {"rindex", returns_into(0)}, {"wcschr", returns_into(0)},
    {"wcsrchr", returns_into(0)}, {"wmemchr", returns_into(0)},
    // Functions that write into an argument.
    {"memcpy", writes_returns(0, 0)}, {"memmove", writes_returns(0, 0)},
    {"memset", writes_returns(0, 0)}, {"mempcpy", writes_returns(0, 0)},
    {"memccpy", writes_returns(0, 0)}, {"bzero", writes({0})},
    {"explicit_bzero", writes({0})}, {"strcpy", writes_returns(0, 0)},
    {"strncpy", writes_returns(0, 0)}, {"stpcpy", writes_returns(0, 0)},
    {"stpncpy", writes_returns(0, 0)}, {"strcat", writes_returns(0, 0)},
    {"strncat", writes_returns(0, 0)}, {"strlcpy", writes({0})},
    {"strlcat", writes({0})}, {"wcscpy", writes_returns(0, 0)},
    {"wcsncpy", writes_returns(0, 0)}, {"wcscat", writes_returns(0, 0)},
    {"wmemcpy", writes_returns(0, 0)}, {"wmemmove", writes_returns(0, 0)},
    {"wmemset", writes_returns(0, 0)}, {"strxfrm", writes({0})},
    {"strtol", writes({1})}, {"strtoul", writes({1})},
    {"strtoll", writes({1})}, {"strtoull", writes({1})},
    {"strtoimax", writes({1})}, {"strtoumax", writes({1})},
    {"strtod", writes({1})}, {"strtof", writes({1})},
    {"strtold", writes({1})}, {"c_strtod", writes({1})},
    {"c_strtold", writes({1})},
    {"time", writes({0})}, {"gettimeofday", writes({0, 1})},
    {"clock_gettime", writes({1})}, {"localtime_r", writes({1})},
    {"gmtime_r", writes({1})}, {"stat", writes({1})},
    {"lstat", writes({1})}, {"fstat", writes({1})},
    {"fstatat", writes({2})}, {"stat64", writes({1})},
    {"lstat64", writes({1})}, {"fstat64", writes({1})},
    {"statfs", writes({1})}, {"fstatfs", writes({1})},
    {"read", writes({1})}, {"pread", writes({1})},
    {"readlink", writes({1})}, {"readlinkat", writes({2})},
    {"getcwd", writes_returns(0, 0)}, {"pipe", writes({0})},
    {"sigemptyset", writes({0})}, {"sigfillset", writes({0})},
    {"sigaddset", writes({0})}, {"sigdelset", writes({0})},
    {"sigismember", pure()}, {"sigprocmask", writes({2})},
    {"pthread_sigmask", writes({2})}, {"sigaction", writes({2})},
    {"mbrtowc", writes({0, 3})}, {"mbrtoc32", writes({0, 3})},
    {"mbrlen", writes({2})}, {"wcrtomb", writes({0, 2})},
    {"c32rtomb", writes({0, 2})}, {"mbstowcs", writes({0})},
    {"wcstombs", writes({0})}, {"mbtowc", writes({0})},
    {"wctomb", writes({0})}, {"getgroups", writes({1})},
    {"getpwnam", pure()}, {"getpwuid", pure()}, {"getgrnam", pure()},
    {"getgrgid", pure()}, {"getlogin", pure()}, {"ttyname", pure()},
    {"uname", writes({0})}, {"localtime", pure()}, {"gmtime", pure()},
    {"strerror", pure()}, {"strsignal", pure()},
    {"getopt", writes({1}) | globals({"optind", "optarg", "optopt"})},
    {"getopt_long",
     writes({1, 4}) | globals({"optind", "optarg", "optopt"})},
    {"getopt_long_only",
     writes({1, 4}) | globals({"optind", "optarg", "optopt"})},
    // Formatted output; sprintf-like functions also write their buffer.
    {"printf", printf_like(0, true)}, {"vprintf", printf_like(0, true)},
    {"fprintf", printf_like(1, true)}, {"vfprintf", printf_like(1, true)},
    {"dprintf", printf_like(1, false)}, {"vdprintf", printf_like(1, false)},
    {"__printf_chk", printf_like(1, true)},
    {"__vprintf_chk", printf_like(1, true)},
    {"__fprintf_chk", printf_like(2, true)},
    {"__vfprintf_chk", printf_like(2, true)},
    {"__dprintf_chk", printf_like(2, false)},
    {"sprintf", writes({0}) | printf_like(1, false)},
    {"vsprintf", writes({0}) | printf_like(1, false)},
    {"snprintf", writes({0}) | printf_like(2, false)},
    {"vsnprintf", writes({0}) | printf_like(2, false)},
    {"__sprintf_chk", writes({0}) | printf_like(3, false)},
    {"__vsprintf_chk", writes({0}) | printf_like(3, false)},
    {"__snprintf_chk", writes({0}) | printf_like(4, false)},
    {"__vsnprintf_chk", writes({0}) | printf_like(4, false)},
    {"__builtin___sprintf_chk", writes({0}) | printf_like(3, false)},
    {"__builtin___vsprintf_chk", writes({0}) | printf_like(3, false)},
    {"__builtin___snprintf_chk", writes({0}) | printf_like(4, false)},
    {"__builtin___vsnprintf_chk", writes({0}) | printf_like(4, false)},
    {"asprintf", writes({0}) | printf_like(1, false)},
    {"vasprintf", writes({0}) | printf_like(1, false)},
    // Formatted input.
    {"sscanf", scanf_like(2, false)}, {"scanf", scanf_like(1, true)},
    {"fscanf", scanf_like(2, true)},
    // Other input and output on streams.
    {"puts", streams()}, {"fputs", streams()}, {"fputc", streams()},
    {"putc", streams()}, {"putchar", streams()}, {"fwrite", streams()},
    {"fflush", streams()}, {"fclose", streams()}, {"fpurge", streams()},
    {"__fpurge", streams()}, {"perror", streams()}, {"error", streams()},
    {"error_at_line", streams()}, {"warn", streams()},
    {"warnx", streams()}, {"syslog", streams()}, {"vsyslog", streams()},
    {"__syslog_chk", streams()}, {"getc", streams()},
    {"fgetc", streams()}, {"getchar", streams()}, {"ungetc", streams()},
    {"__uflow", streams()}, {"__overflow", streams()},
    {"fseek", streams()}, {"fseeko", streams()}, {"ftell", streams()},
    {"ftello", streams()}, {"rewind", streams()}, {"clearerr", streams()},
    {"fopen", fresh()}, {"fdopen", fresh()}, {"freopen", streams()},
    {"setvbuf", streams() | captures()}, {"setbuf", streams() | captures()},
    {"fgets", streams() | writes({0})}, {"fread", streams() | writes({0})},
    {"getline", streams() | writes({0, 1})},
    {"getdelim", streams() | writes({0, 1})},
    {"opendir", fresh()}, {"fdopendir", fresh()}, {"readdir", pure()},
    {"closedir", writes({0})},
    // Allocation; free and realloc end the lifetime of their argument,
    // which counts as a write.
    {"malloc", fresh()}, {"calloc", fresh()}, {"aligned_alloc", fresh()},
    {"valloc", fresh()}, {"alloca", fresh()}, {"strdup", fresh()},
    {"strndup", fresh()}, {"xmalloc", fresh()}, {"xzalloc", fresh()},
    {"xcalloc", fresh()}, {"xcharalloc", fresh()}, {"ximalloc", fresh()},
    {"xizalloc", fresh()}, {"xicalloc", fresh()}, {"xnmalloc", fresh()},
    {"xinmalloc", fresh()}, {"xmemdup", fresh()}, {"ximemdup", fresh()},
    {"ximemdup0", fresh()}, {"xstrdup", fresh()}, {"xstrndup", fresh()},
    {"free", writes({0})}, {"realloc", writes({0}) | fresh()},
    {"reallocarray", writes({0}) | fresh()},
    {"xrealloc", writes({0}) | fresh()},
    {"xirealloc", writes({0}) | fresh()},
    {"xnrealloc", writes({0}) | fresh()},
    {"xreallocarray", writes({0}) | fresh()},
    {"xireallocarray", writes({0}) | fresh()},
    {"x2realloc", writes({0, 1}) | fresh()},
    {"x2nrealloc", writes({0, 1}) | fresh()},
    {"xpalloc", writes({0, 1}) | fresh()},
    // Functions that keep their arguments or call back into the program.
    {"strtok", writes({0}) | captures()},
    {"strtok_r", writes({0, 2}) | captures()},
    {"atexit", captures()}, {"signal", captures()},
    {"qsort", unknown()}, {"qsort_r", unknown()}, {"bsearch", unknown()},
    {"strsep", unknown()}, {"iconv", unknown()},
  };
  // clang-format on
  return map;
}

/// \return \p name without the prefixes and suffixes of builtin,
///   fortified, ISO C and gnulib replacement variants
std::string canonical(const std::string &name)
{
  std::string s = name;
  for(const std::string prefix :
      {"__builtin___", "__builtin_", "__isoc99_", "__isoc23_", "rpl_"})
  {
    if(s.rfind(prefix, 0) == 0)
    {
      s = s.substr(prefix.size());
      break;
    }
  }
  const std::string chk = "_chk";
  if(
    s.size() > chk.size() + 2 && s.rfind("__", 0) == 0 &&
    s.compare(s.size() - chk.size(), chk.size(), chk) == 0)
  {
    s = s.substr(2, s.size() - chk.size() - 2);
  }
  else if(
    s.size() > chk.size() &&
    s.compare(s.size() - chk.size(), chk.size(), chk) == 0)
  {
    s = s.substr(0, s.size() - chk.size());
  }
  const std::string unlocked = "_unlocked";
  if(
    s.size() > unlocked.size() &&
    s.compare(s.size() - unlocked.size(), unlocked.size(), unlocked) == 0)
  {
    s = s.substr(0, s.size() - unlocked.size());
  }
  return s;
}
} // namespace

std::optional<its_library_effectst> its_library_effects(const irep_idt &name)
{
  const auto &map = table();
  // the fortified printf variants have their own entries, since their
  // format argument is at another position
  auto entry = map.find(id2string(name));
  if(entry == map.end())
    entry = map.find(canonical(id2string(name)));
  if(entry == map.end())
    return {};
  return entry->second;
}

bool its_library_is_errno_location(const irep_idt &name)
{
  return name == "__errno_location" || name == "__error" || name == "_errno" ||
         name == "__errno";
}
