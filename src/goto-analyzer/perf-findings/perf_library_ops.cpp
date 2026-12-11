/*******************************************************************\

Module: Performance findings: expensive library operations per item

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings, classes X1 and X1b: expensive library operations
/// with a cacheable key per item or per request (see perf_library_ops.h).

#include "perf_library_ops.h"

#include <util/arith_tools.h>
#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/message.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/string_constant.h>
#include <util/suffix.h>
#include <util/symbol.h>

#include <goto-programs/goto_model.h>

#include <analyses/natural_loops.h>
#include <langapi/language_util.h>
#include <linking/static_lifetime_init.h>

#include "perf_cache_tests.h"
#include "perf_detector.h"
#include "perf_findings.h"
#include "perf_function_context.h"
#include "perf_function_pointers.h"
#include "perf_gating.h"
#include "perf_input.h"
#include "perf_summary.h"
#include "perf_util.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>

std::string as_string(perf_x1_familyt family)
{
  switch(family)
  {
  case perf_x1_familyt::NSS:
    return "nss";
  case perf_x1_familyt::RESOLVER:
    return "resolver";
  case perf_x1_familyt::REGEX:
    return "regex";
  case perf_x1_familyt::LOCALE:
    return "locale";
  case perf_x1_familyt::DLOPEN:
    return "dlopen";
  case perf_x1_familyt::PROCESS:
    return "process";
  case perf_x1_familyt::PATH:
    return "path";
  case perf_x1_familyt::SYSTEM_INFO:
    return "system-info";
  }
  UNREACHABLE;
}

std::optional<perf_x1_familyt> perf_x1_family_of(const std::string &name)
{
  for(const auto family :
      {perf_x1_familyt::NSS,
       perf_x1_familyt::RESOLVER,
       perf_x1_familyt::REGEX,
       perf_x1_familyt::LOCALE,
       perf_x1_familyt::DLOPEN,
       perf_x1_familyt::PROCESS,
       perf_x1_familyt::PATH,
       perf_x1_familyt::SYSTEM_INFO})
  {
    if(as_string(family) == name)
      return family;
  }
  return {};
}

std::string as_string(perf_x1_tiert tier)
{
  switch(tier)
  {
  case perf_x1_tiert::A:
    return "A";
  case perf_x1_tiert::B:
    return "B";
  case perf_x1_tiert::C:
    return "C";
  }
  UNREACHABLE;
}

bool perf_x1_keyt::only_literals() const
{
  return parameters.empty() && globals.empty() && locals.empty() && !input &&
         !unknown && !literals.empty();
}

void perf_x1_keyt::join(const perf_x1_keyt &other)
{
  parameters.insert(other.parameters.begin(), other.parameters.end());
  globals.insert(other.globals.begin(), other.globals.end());
  locals.insert(other.locals.begin(), other.locals.end());
  for(const auto &l : other.literals)
  {
    if(literals.size() < 4)
      literals.insert(l);
  }
  input |= other.input;
  unknown |= other.unknown;
  restore |= other.restore;
}

bool perf_x1_keyt::operator<(const perf_x1_keyt &other) const
{
  return std::tie(parameters, globals, locals, literals, input, unknown) <
         std::tie(
           other.parameters,
           other.globals,
           other.locals,
           other.literals,
           other.input,
           other.unknown);
}

bool perf_x1_opt::operator<(const perf_x1_opt &other) const
{
  const perf_aspace_stept none;
  const perf_aspace_stept &site = chain.empty() ? none : chain.back();
  const perf_aspace_stept &other_site =
    other.chain.empty() ? none : other.chain.back();
  return std::tie(primitive, site, key) <
         std::tie(other.primitive, other_site, other.key);
}

namespace
{
/// What the arguments of a primitive must satisfy for the call to be an
/// expensive operation.
enum class conditiont
{
  NONE,
  /// setlocale: not a query (NULL), "C" and "POSIX" and restores are cheap.
  LOCALE_SET,
  /// newlocale: "C" and "POSIX" are cheap.
  LOCALE_NEW,
  /// getaddrinfo, gethostbyname: not a numeric host, not AI_NUMERICHOST.
  HOST,
  /// getnameinfo: not NI_NUMERICHOST.
  NAMEINFO,
  /// A system call on a path: an operation only if the path is constant.
  PATH,
  /// sysconf: only the names that read /proc or /sys.
  SYSCONF,
  /// dlopen: not of NULL (the main program).
  DLOPEN
};

/// A primitive of class X1 and its arguments.
struct x1_primitivet
{
  perf_x1_familyt family;
  perf_x1_tiert tier;
  /// The arguments that decide the result.
  std::vector<std::size_t> keys;
  conditiont condition;
  /// The measured cost (next-detectors.md section 3.3).
  const char *cost;
};

const char *const nss_cost =
  "177 to 226 us and 123 system calls for a miss that goes to nss-systemd "
  "(getpwnam), 488 to 533 us for a missing group, 2.3 to 2.9 us for a hit "
  "in /etc (glibc 2.43); depends on /etc/nsswitch.conf (systemd, sss, "
  "ldap add IPC or network round trips)";
const char *const group_list_cost =
  "5.4 us and 10 system calls for root from /etc/group (glibc 2.43); more "
  "with nss-systemd, sss or ldap in /etc/nsswitch.conf";
const char *const resolver_cost =
  "11.6 to 12.5 us and 15 system calls for a name in /etc/hosts (glibc "
  "2.43); a DNS query adds a network round trip";
const char *const service_cost =
  "2.8 to 3.9 us and 7 system calls (getservbyname, getprotobyname)";
const char *const regex_cost =
  "2.9 us for regcomp of a short pattern (glibc 2.43); grows with the "
  "pattern";
const char *const setlocale_cost =
  "2.8 to 4.0 us for setlocale of a locale name (glibc 2.43)";
const char *const newlocale_cost =
  "60 to 62 us and 63 system calls for newlocale of C.UTF-8 (glibc 2.43)";
const char *const dlopen_cost =
  "31 to 39 us and 18 system calls for dlopen and dlclose of a library "
  "that is not loaded (glibc 2.43)";
const char *const process_cost =
  "a fork and exec of a shell per call (milliseconds)";
const char *const path_cost =
  "one system call (0.2 to 0.9 us; fopen and fclose of /etc/hostname "
  "0.89 us)";
const char *const sysinfo_cost =
  "2.1 us and 3 system calls (sysconf(_SC_NPROCESSORS_ONLN), get_nprocs)";

/// \return the X1 primitive named \p name, or null
const x1_primitivet *x1_primitive_of(const std::string &name)
{
  using f = perf_x1_familyt;
  using t = perf_x1_tiert;
  using c = conditiont;
  static const std::map<std::string, x1_primitivet> table = {
    {"getpwnam", {f::NSS, t::A, {0}, c::NONE, nss_cost}},
    {"getpwnam_r", {f::NSS, t::A, {0}, c::NONE, nss_cost}},
    {"getpwuid", {f::NSS, t::A, {0}, c::NONE, nss_cost}},
    {"getpwuid_r", {f::NSS, t::A, {0}, c::NONE, nss_cost}},
    {"getgrnam", {f::NSS, t::A, {0}, c::NONE, nss_cost}},
    {"getgrnam_r", {f::NSS, t::A, {0}, c::NONE, nss_cost}},
    {"getgrgid", {f::NSS, t::A, {0}, c::NONE, nss_cost}},
    {"getgrgid_r", {f::NSS, t::A, {0}, c::NONE, nss_cost}},
    {"getspnam", {f::NSS, t::A, {0}, c::NONE, nss_cost}},
    {"getspnam_r", {f::NSS, t::A, {0}, c::NONE, nss_cost}},
    {"innetgr", {f::NSS, t::A, {0, 1, 2, 3}, c::NONE, nss_cost}},
    {"getgrouplist", {f::NSS, t::B, {0, 1}, c::NONE, group_list_cost}},
    {"initgroups", {f::NSS, t::B, {0, 1}, c::NONE, group_list_cost}},
    {"getaddrinfo", {f::RESOLVER, t::B, {0, 1}, c::HOST, resolver_cost}},
    {"gethostbyname", {f::RESOLVER, t::B, {0}, c::HOST, resolver_cost}},
    {"gethostbyname2", {f::RESOLVER, t::B, {0}, c::HOST, resolver_cost}},
    {"gethostbyname_r", {f::RESOLVER, t::B, {0}, c::HOST, resolver_cost}},
    {"gethostbyname2_r", {f::RESOLVER, t::B, {0}, c::HOST, resolver_cost}},
    {"gethostbyaddr", {f::RESOLVER, t::B, {0}, c::NONE, resolver_cost}},
    {"gethostbyaddr_r", {f::RESOLVER, t::B, {0}, c::NONE, resolver_cost}},
    {"getnameinfo", {f::RESOLVER, t::B, {0}, c::NAMEINFO, resolver_cost}},
    {"getservbyname", {f::RESOLVER, t::B, {0, 1}, c::NONE, service_cost}},
    {"getservbyport", {f::RESOLVER, t::B, {0, 1}, c::NONE, service_cost}},
    {"getprotobyname", {f::RESOLVER, t::B, {0}, c::NONE, service_cost}},
    {"getprotobynumber", {f::RESOLVER, t::B, {0}, c::NONE, service_cost}},
    {"regcomp", {f::REGEX, t::B, {1}, c::NONE, regex_cost}},
    {"pcre2_compile", {f::REGEX, t::B, {0}, c::NONE, regex_cost}},
    {"pcre2_compile_8", {f::REGEX, t::B, {0}, c::NONE, regex_cost}},
    {"pcre2_compile_16", {f::REGEX, t::B, {0}, c::NONE, regex_cost}},
    {"pcre2_compile_32", {f::REGEX, t::B, {0}, c::NONE, regex_cost}},
    {"pcre_compile", {f::REGEX, t::B, {0}, c::NONE, regex_cost}},
    {"pcre_compile2", {f::REGEX, t::B, {0}, c::NONE, regex_cost}},
    {"g_regex_new", {f::REGEX, t::B, {0}, c::NONE, regex_cost}},
    {"g_regex_match_simple", {f::REGEX, t::B, {0}, c::NONE, regex_cost}},
    {"g_regex_split_simple", {f::REGEX, t::B, {0}, c::NONE, regex_cost}},
    {"onig_new", {f::REGEX, t::B, {1}, c::NONE, regex_cost}},
    {"setlocale", {f::LOCALE, t::B, {1}, c::LOCALE_SET, setlocale_cost}},
    {"newlocale", {f::LOCALE, t::A, {1}, c::LOCALE_NEW, newlocale_cost}},
    {"dlopen", {f::DLOPEN, t::A, {0}, c::DLOPEN, dlopen_cost}},
    {"dlmopen", {f::DLOPEN, t::A, {1}, c::DLOPEN, dlopen_cost}},
    {"g_module_open", {f::DLOPEN, t::A, {0}, c::DLOPEN, dlopen_cost}},
    {"g_module_open_full", {f::DLOPEN, t::A, {0}, c::DLOPEN, dlopen_cost}},
    {"lt_dlopen", {f::DLOPEN, t::A, {0}, c::DLOPEN, dlopen_cost}},
    {"lt_dlopenext", {f::DLOPEN, t::A, {0}, c::DLOPEN, dlopen_cost}},
    {"popen", {f::PROCESS, t::A, {0}, c::NONE, process_cost}},
    {"system", {f::PROCESS, t::A, {0}, c::NONE, process_cost}},
    {"open", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"open64", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"__open_2", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"__open64_2", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"openat", {f::PATH, t::C, {1}, c::PATH, path_cost}},
    {"openat64", {f::PATH, t::C, {1}, c::PATH, path_cost}},
    {"__openat_2", {f::PATH, t::C, {1}, c::PATH, path_cost}},
    {"fopen", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"fopen64", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"stat", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"stat64", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"lstat", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"lstat64", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"__xstat", {f::PATH, t::C, {1}, c::PATH, path_cost}},
    {"__xstat64", {f::PATH, t::C, {1}, c::PATH, path_cost}},
    {"__lxstat", {f::PATH, t::C, {1}, c::PATH, path_cost}},
    {"__lxstat64", {f::PATH, t::C, {1}, c::PATH, path_cost}},
    {"fstatat", {f::PATH, t::C, {1}, c::PATH, path_cost}},
    {"fstatat64", {f::PATH, t::C, {1}, c::PATH, path_cost}},
    {"statx", {f::PATH, t::C, {1}, c::PATH, path_cost}},
    {"access", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"euidaccess", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"eaccess", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"faccessat", {f::PATH, t::C, {1}, c::PATH, path_cost}},
    {"readlink", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"readlinkat", {f::PATH, t::C, {1}, c::PATH, path_cost}},
    {"realpath", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"opendir", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"statfs", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"statvfs", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"g_file_test", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"g_file_get_contents", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"g_file_read_link", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"g_stat", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"g_lstat", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"g_access", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"g_open", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"g_fopen", {f::PATH, t::C, {0}, c::PATH, path_cost}},
    {"sysconf", {f::SYSTEM_INFO, t::B, {}, c::SYSCONF, sysinfo_cost}},
    {"get_nprocs", {f::SYSTEM_INFO, t::B, {}, c::NONE, sysinfo_cost}},
    {"get_nprocs_conf", {f::SYSTEM_INFO, t::B, {}, c::NONE, sysinfo_cost}},
    {"get_phys_pages", {f::SYSTEM_INFO, t::B, {}, c::NONE, sysinfo_cost}},
    {"get_avphys_pages", {f::SYSTEM_INFO, t::B, {}, c::NONE, sysinfo_cost}}};
  const auto entry = table.find(name);
  return entry == table.end() ? nullptr : &entry->second;
}

/// \return true if the result of \p name (or what it writes) is new in
///   every call: input, time, random numbers, directory entries, tokens
bool is_fresh(const irep_idt &name)
{
  static const std::set<irep_idt> names = {
    "time",           "rand",         "random",       "rand_r",
    "lrand48",        "drand48",      "mrand48",      "clock",
    "clock_gettime",  "gettimeofday", "getrandom",    "arc4random",
    "readdir",        "readdir64",    "readdir_r",    "strtok",
    "strtok_r",       "strsep",       "g_random_int", "g_get_real_time",
    "g_dir_read_name"};
  return names.count(name) != 0 ||
         perf_input_analysist::is_input_function(name);
}

/// \return true if \p name runs a function once per process
///   (pthread_once, call_once, g_once_impl): the callback it is passed is
///   initialisation
bool is_once_call(const irep_idt &name)
{
  static const std::set<std::string> names = {
    "pthread_once", "__pthread_once", "call_once", "g_once_impl"};
  return names.count(perf_aspace_display_name(name)) != 0;
}

/// \return 1 if \p name enters a region that runs once (g_once_init_enter
///   and its variants, the guard of a C++ static), 2 if it leaves one, 0
///   otherwise
int once_region_call(const irep_idt &name)
{
  static const std::set<std::string> enter = {
    "g_once_init_enter",
    "g_once_init_enter_impl",
    "g_once_init_enter_pointer",
    "g_once_init_enter_pointer_impl",
    "__cxa_guard_acquire"};
  static const std::set<std::string> leave = {
    "g_once_init_leave",
    "g_once_init_leave_impl",
    "g_once_init_leave_pointer",
    "g_once_init_leave_pointer_impl",
    "__cxa_guard_release"};
  const std::string n = perf_aspace_display_name(name);
  return enter.count(n) != 0 ? 1 : leave.count(n) != 0 ? 2 : 0;
}

/// \return true if \p name is a call that closes a shared object
bool is_dlclose(const irep_idt &name)
{
  static const std::set<irep_idt> names = {
    "dlclose", "g_module_close", "lt_dlclose"};
  return names.count(name) != 0;
}

/// \return true if \p name is the name of a primitive whose body (glibc's
///   fortified inline `open`) is not analysed
bool is_primitive_name(const std::string &name)
{
  return x1_primitive_of(name) != nullptr;
}

/// \return true if the identifier \p name has a word that names a
///   configuration (config, conf, cfg, configuration, settings, options)
bool is_config_name(const irep_idt &name)
{
  static const std::set<std::string> words = {
    "config", "conf", "cfg", "configuration", "settings", "options", "rc"};
  for(const auto &w : perf_aspace_name_words(perf_aspace_display_name(name)))
  {
    if(words.count(w) != 0)
      return true;
  }
  return false;
}

/// \return true if the name of \p callee says that it recovers from a
///   failed request before the request is repeated: it authenticates,
///   logs in, reconnects or waits (libcups's cupsDoAuthentication and
///   httpReconnect2)
bool is_recovery_name(const irep_idt &callee)
{
  static const std::set<std::string> words = {
    "auth",
    "authenticate",
    "authentication",
    "reauth",
    "reauthenticate",
    "login",
    "relogin",
    "reconnect",
    "retry",
    "backoff",
    "sleep",
    "usleep",
    "nanosleep",
    "credentials"};
  for(auto w : perf_aspace_name_words(perf_aspace_display_name(callee)))
  {
    while(!w.empty() && std::isdigit(static_cast<unsigned char>(w.back())))
      w.pop_back();
    if(words.count(w) != 0)
      return true;
  }
  return false;
}

/// \return true if \p command (a literal of the command of popen or
///   system) only queries facts that do not change while the program runs
///   (`uname -r`, `id -u`, `getconf PAGESIZE`, `pkg-config --libs x`,
///   `foo --version`), so that its output could be cached; a redirection
///   (`>`) writes a file
bool is_query_command(const std::string &command)
{
  if(command.find('>') != std::string::npos)
    return false;
  std::istringstream words{command};
  std::string program;
  if(!(words >> program))
    return false;
  const auto slash = program.rfind('/');
  if(slash != std::string::npos)
    program = program.substr(slash + 1);
  static const std::set<std::string> queries = {
    "uname",
    "hostname",
    "id",
    "whoami",
    "logname",
    "groups",
    "getconf",
    "arch",
    "nproc",
    "lsb_release",
    "which",
    "pkg-config"};
  if(queries.count(program) != 0)
    return true;
  if(
    program.size() > 7 &&
    program.compare(program.size() - 7, 7, "-config") == 0)
  {
    return true;
  }
  std::string word;
  while(words >> word)
  {
    if(word == "--version")
      return true;
  }
  return false;
}

/// \return true if \p text is a numeric host or service (digits, dots,
///   colons, hexadecimal digits of IPv6 addresses)
bool is_numeric_host(const std::string &text)
{
  if(text.empty())
    return false;
  bool digit = false;
  for(const char ch : text)
  {
    const unsigned char u = static_cast<unsigned char>(ch);
    if(std::isdigit(u))
      digit = true;
    else if(ch != '.' && ch != ':' && !std::isxdigit(u))
      return false;
  }
  return digit || text.find(':') != std::string::npos;
}

/// How the key of an operation behaves at the evidence: in a loop, or at
/// a function's entry (a callback or an exported function).
enum class key_classt
{
  /// It changes with the item (it is assigned in the loop, or read from
  /// input): one operation per distinct key; a cache by key helps only if
  /// keys repeat.
  VARIANT,
  /// Not known.
  UNKNOWN,
  /// It depends on the arguments of the callback or exported function.
  CLIENT,
  /// It does not change in the loop.
  INVARIANT,
  /// Literals and globals that are only written during initialisation.
  CONSTANT
};

std::string as_string(key_classt c)
{
  switch(c)
  {
  case key_classt::VARIANT:
    return "variant";
  case key_classt::UNKNOWN:
    return "unknown";
  case key_classt::CLIENT:
    return "from the caller";
  case key_classt::INVARIANT:
    return "invariant";
  case key_classt::CONSTANT:
    return "constant";
  }
  UNREACHABLE;
}

int key_score(key_classt c)
{
  switch(c)
  {
  case key_classt::VARIANT:
  case key_classt::UNKNOWN:
    return 0;
  case key_classt::CLIENT:
    return 1;
  case key_classt::INVARIANT:
    return 2;
  case key_classt::CONSTANT:
    return 3;
  }
  UNREACHABLE;
}

/// The kinds of frequency evidence, weakest first.
enum class evidence_kindt
{
  NONE,
  EXPORTED,
  CALLBACK,
  CLIENT_LOOP,
  LOOP,
  EVENT_LOOP
};

std::string as_string(evidence_kindt kind)
{
  switch(kind)
  {
  case evidence_kindt::NONE:
    return "none";
  case evidence_kindt::EXPORTED:
    return "exported";
  case evidence_kindt::CALLBACK:
    return "callback";
  case evidence_kindt::CLIENT_LOOP:
    return "client-loop";
  case evidence_kindt::LOOP:
    return "loop";
  case evidence_kindt::EVENT_LOOP:
    return "event-loop";
  }
  UNREACHABLE;
}

int kind_score(evidence_kindt kind)
{
  switch(kind)
  {
  case evidence_kindt::NONE:
    return 0;
  case evidence_kindt::EXPORTED:
    return 1;
  case evidence_kindt::CALLBACK:
    return 2;
  case evidence_kindt::CLIENT_LOOP:
  case evidence_kindt::LOOP:
    return 3;
  case evidence_kindt::EVENT_LOOP:
    return 4;
  }
  UNREACHABLE;
}

/// \return true if the parameter \p index of the function that \p call
///   calls points to const (the call does not write through it)
static bool
points_to_const(goto_programt::const_targett call, std::size_t index)
{
  const typet &type = call->call_function().type();
  if(type.id() != ID_code)
    return false;
  const auto &parameters = to_code_type(type).parameters();
  if(index >= parameters.size())
    return false;
  const typet &p = parameters[index].type();
  return p.id() == ID_pointer &&
         to_pointer_type(p).base_type().get_bool(ID_C_constant);
}

/// \return true if \p type points to characters or to void: a buffer that
///   string and memory functions write (a path, a name), not a structure
static bool is_buffer_pointer(const typet &type)
{
  if(type.id() != ID_pointer)
    return false;
  const typet &base = to_pointer_type(type).base_type();
  if(base.id() == ID_empty)
    return true;
  return (base.id() == ID_signedbv || base.id() == ID_unsignedbv) &&
         to_bitvector_type(base).get_width() == 8;
}

/// \return the variable that the pointer \p pointer is derived from
///   (`p`, `p + k`, `&a[k]`, an element `ptrs[i]` of an array of pointers),
///   or nothing
static std::optional<irep_idt> buffer_base(const exprt &pointer)
{
  const exprt &p = skip_typecast(pointer);
  if(p.id() == ID_index)
  {
    const exprt &root = perf_lhs_root(p);
    if(root.id() == ID_symbol)
      return to_symbol_expr(root).identifier();
    return {};
  }
  return perf_pointer_base(p);
}

/// \return true if the function that \p call calls declares a parameter
///   \p index (not a variable argument of `...`)
static bool
is_declared_parameter(goto_programt::const_targett call, std::size_t index)
{
  const typet &type = call->call_function().type();
  return type.id() == ID_code && index < to_code_type(type).parameters().size();
}

/// A call site of a function with a body or of a primitive.
struct call_sitet
{
  irep_idt caller;
  goto_programt::const_targett call;
  irep_idt callee;
  bool through_pointer = false;
};

/// How a function's address is used.
struct address_uset
{
  std::set<std::string> members;
  /// The members of entries of command or option tables among `members`:
  /// elements of an array of structures that name the entry with a string
  /// literal (git's `commands[]` and `OPT_SUBCOMMAND`).
  std::set<std::string> table_members;
  std::set<irep_idt> registrars;
  bool thread_start = false;
  bool other = false;
};

/// A definition of a variable in a function: an assignment, a call's
/// result, or a buffer that a call fills.
struct deft
{
  /// The defining instruction.
  goto_programt::const_targett at;
  /// True for a call's result or a buffer a call fills.
  bool call = false;
  irep_idt callee;
  /// The expressions the value is computed from.
  std::vector<exprt> sources;
  bool fresh = false;
  bool through_pointer = false;
  /// True for a call's result (the sources are the call's arguments).
  bool result = false;
};

/// What the frequency search found for one operation.
struct evidencet
{
  evidence_kindt kind = evidence_kindt::NONE;
  key_classt key_class = key_classt::UNKNOWN;
  std::string key_text;
  std::size_t depth = 0;
  /// The function of the evidence and its call that continues the path
  /// (or the primitive call).
  irep_idt function;
  goto_programt::const_targett site;
  /// The calls from the evidence's function down to the function where the
  /// operation starts.
  std::vector<perf_aspace_stept> path;
  /// The operation as seen in the evidence's function.
  perf_x1_opt op;
  std::string text;
  source_locationt location;
  std::optional<goto_programt::const_targett> header;
  /// For an exported function: the client packages that call a function on
  /// the path in a loop, and the first such function.
  std::set<std::string> clients;
  std::string client_via;
  /// Retry loops that were not taken as evidence.
  std::vector<std::string> retry;
};

/// The trip count of a loop, from the size gating.
struct tript
{
  perf_size_categoryt category = perf_size_categoryt::UNKNOWN;
  std::string text;
};

/// The analysis of one model.
class x1_analysist
{
public:
  using targett = goto_programt::const_targett;

  x1_analysist(
    const goto_modelt &goto_model,
    const namespacet &ns,
    const perf_function_pointerst &function_pointers,
    const perf_summary_databaset &database)
    : goto_model{goto_model},
      ns{ns},
      function_pointers{function_pointers},
      database{database}
  {
    collect();
  }

  /// The operations a call of \p function may perform, with keys in terms
  /// of its parameters.
  const std::vector<perf_x1_opt> &ops(const irep_idt &function);

  void read_client_loops(const std::string &file, messaget &log);

  void findings(
    const std::optional<std::set<irep_idt>> &exported,
    std::vector<perf_findingt> &findings,
    std::vector<perf_findingt> &dropped,
    messaget &log);

private:
  const goto_modelt &goto_model;
  const namespacet &ns;
  const perf_function_pointerst &function_pointers;
  const perf_summary_databaset &database;

  std::map<irep_idt, std::vector<call_sitet>> call_sites;
  std::map<irep_idt, std::vector<call_sitet>> callers;
  std::map<irep_idt, address_uset> address_uses;
  std::set<irep_idt> init_only;
  /// In a program: the functions reachable from main (see collect).
  std::set<irep_idt> reachable;
  /// Globals assigned in a function that is not init-only.
  std::set<irep_idt> runtime_written;
  bool library = false;
  std::map<std::string, std::set<std::string>> client_loops;
  bool client_loops_known = false;

  std::map<irep_idt, std::vector<perf_x1_opt>> memo;
  std::set<irep_idt> in_progress;
  std::map<irep_idt, std::unique_ptr<natural_loopst>> loops_cache;
  std::map<irep_idt, std::map<irep_idt, std::vector<deft>>> defs_cache;
  std::map<std::pair<irep_idt, irep_idt>, perf_x1_keyt> resolved_cache;
  std::set<std::pair<irep_idt, irep_idt>> resolving;
  /// The writes into character buffers through pointer values in a
  /// function: the pointer variables (locals and parameters) that may
  /// point into the same buffer form a class (through assignments of one
  /// to another, pointer arithmetic and arrays of pointers; the parameters
  /// that point to characters that are not const are one class, as a
  /// buffer and a pointer into it), with the writes through any of them.
  struct buffer_writest
  {
    std::map<irep_idt, irep_idt> parent;
    std::map<irep_idt, std::vector<deft>> writes;
    /// \return the representative of the class of \p id
    irep_idt find(const irep_idt &id) const;
  };
  std::map<irep_idt, buffer_writest> buffer_writes_cache;
  /// \return the buffer writes of \p function
  const buffer_writest &buffer_writes(const irep_idt &function);
  /// \return the writes into the buffer that the pointer variable \p id
  ///   of \p function points to (empty if it is not a buffer pointer)
  const std::vector<deft> &
  writes_into(const irep_idt &function, const irep_idt &id);
  /// \return true if \p id is a local variable or parameter of a buffer
  ///   pointer type
  bool is_buffer_variable(const irep_idt &id) const;
  /// Add what the definition \p def of \p variable in \p function is
  ///   computed from to \p part (with the locals resolved).
  void join_definition(
    const irep_idt &function,
    const irep_idt &variable,
    const deft &def,
    perf_x1_keyt &part);
  std::map<std::pair<irep_idt, unsigned>, std::set<irep_idt>> variant_cache;
  std::map<irep_idt, perf_target_sett> cold_cache;
  struct cache_testst
  {
    std::vector<perf_cache_testt> tests;
    perf_target_sett hit;
  };
  std::map<irep_idt, cache_testst> cache_tests_cache;

  // the size gating of the loops with an operation
  std::unique_ptr<perf_gatingt> gating;
  summariest no_summaries;
  perf_type_factst no_type_facts;
  std::map<irep_idt, std::unique_ptr<function_contextt>> contexts;
  std::map<std::pair<irep_idt, unsigned>, tript> trip_cache;

  static const std::size_t max_ops = 32;
  static const std::size_t max_chain = 12;
  static const std::size_t max_depth = 6;
  static const std::size_t max_candidates = 32;
  static const std::size_t max_sites = 3;

  const goto_functiont *body_of(const irep_idt &function) const
  {
    const auto &map = goto_model.goto_functions.function_map;
    const auto entry = map.find(function);
    if(entry == map.end() || !entry->second.body_available())
      return nullptr;
    return &entry->second;
  }

  const natural_loopst &loops(const irep_idt &function)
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

  bool is_public(const irep_idt &function) const
  {
    const symbolt *symbol = goto_model.symbol_table.lookup(function);
    return symbol != nullptr && !symbol->is_file_local;
  }

  std::string text(const irep_idt &function, const exprt &expr) const
  {
    return from_expr(ns, function, expr);
  }

  std::string name(const irep_idt &function, const irep_idt &id) const
  {
    const symbolt *symbol = nullptr;
    if(!ns.lookup(id, symbol) && !symbol->base_name.empty())
      return id2string(symbol->base_name);
    (void)function;
    return perf_aspace_display_name(id);
  }

  std::string call_text(const irep_idt &function, targett call) const;
  void collect();
  /// Record the uses of the addresses of functions in \p expr: stored in
  ///   \p member, passed to \p registrar, or otherwise; \p in_array is
  ///   true for an element of an array literal.
  void note_addresses(
    const exprt &expr,
    const std::optional<std::string> &member,
    const std::optional<irep_idt> &registrar,
    bool in_array = false);
  /// \return true if the address of \p function is only stored in entries
  ///   of command or option tables (see address_uset::table_members)
  bool only_in_tables(const irep_idt &function) const;
  void compute_init_only();

  /// \return the iterating loops of \p function that contain \p t,
  ///   innermost first
  std::vector<targett> loops_of(const irep_idt &function, targett t);
  bool event_loop(const irep_idt &function, targett header);
  source_locationt loop_location(const irep_idt &function, targett header);

  /// Add what \p expr in \p function is computed from to \p key.
  void
  roots(const irep_idt &function, const exprt &expr, perf_x1_keyt &key) const;
  /// The definitions of the variables of \p function.
  const std::map<irep_idt, std::vector<deft>> &defs(const irep_idt &function);
  /// Add the definitions that \p t makes to \p result.
  void add_defs(targett t, std::map<irep_idt, std::vector<deft>> &result) const;
  /// \return \p key with the local variables of \p function replaced by
  ///   what they are computed from (flow-insensitively)
  perf_x1_keyt resolve(const irep_idt &function, const perf_x1_keyt &key);
  perf_x1_keyt resolve_local(const irep_idt &function, const irep_idt &local);
  /// \return what the return values of \p function are computed from, in
  ///   terms of its parameters
  perf_x1_keyt return_roots(const irep_idt &function);
  /// \return true if \p function only computes its result: it (and the
  ///   functions it calls) writes only its own local variables and calls
  ///   only such functions and the C library's string and character
  ///   functions; its result does not change while its arguments do not
  bool pure(const irep_idt &function);
  std::map<irep_idt, bool> pure_cache;
  std::map<irep_idt, perf_x1_keyt> return_cache;
  std::set<irep_idt> returning;

  /// \return the variables of \p function that may change from one
  ///   iteration of the loop with header \p header to the next
  const std::set<irep_idt> &variant(const irep_idt &function, targett header);
  /// \return the class of \p key (in terms of \p function) at the loop
  ///   with header \p header, with a description in \p description
  key_classt classify_loop(
    const irep_idt &function,
    targett header,
    const perf_x1_keyt &key,
    std::string &description);
  /// \return the class of \p key (resolved) at the entry of a callback or an
  ///   exported function
  key_classt classify_entry(
    const irep_idt &function,
    const perf_x1_keyt &key,
    std::string &description) const;
  /// \return a description of the roots of \p key
  std::string
  key_roots_text(const irep_idt &function, const perf_x1_keyt &key) const;
  /// \return true if the loop with header \p header of \p function repeats
  ///   \p call only to retry it: every exit and back edge of the loop that
  ///   depends on a variable assigned in the loop depends on the call's
  ///   result, `errno`, a doubled size or a counter compared with a
  ///   constant, and one depends on the result or `errno`
  bool retry_loop(const irep_idt &function, targett header, targett call);
  bool
  compute_retry_loop(const irep_idt &function, targett header, targett call);
  std::map<std::tuple<irep_idt, unsigned, unsigned>, bool> retry_cache;
  /// A test of a status before a call (see status_guard).
  struct status_guardt
  {
    std::optional<targett> guard;
    std::string text;
  };
  /// \return the test of a status before \p call in \p function: a test
  ///   of an integer variable that only the results of other calls set (a
  ///   status) against a constant, such that \p call is only made when the
  ///   status equals the constant and the function recovers on that side
  ///   (a call named for authenticating, reconnecting or waiting); libcups
  ///   calls cupsDoAuthentication when the server answered HTTP 401
  const status_guardt &status_guard(const irep_idt &function, targett call);
  status_guardt compute_status_guard(const irep_idt &function, targett call);
  std::map<std::pair<irep_idt, unsigned>, status_guardt> status_guard_cache;
  /// \return a description of the status test if the test of
  ///   status_guard is in the loop with header \p header: the loop repeats
  ///   a request after a failed status (libcups's request functions);
  ///   empty otherwise
  std::string
  status_retry(const irep_idt &function, targett header, targett call);
  /// \return a description of the failed environment lookup if \p call in
  ///   \p function is only made when getenv (secure_getenv, g_getenv)
  ///   returned NULL or an empty string: every path from the entry to the
  ///   call takes the edge of a test of the result on which it is NULL or
  ///   empty (Ruby's rb_default_home_dir looks the account up only when
  ///   `HOME` is not set); empty otherwise
  std::string environment_guard(const irep_idt &function, targett call);
  std::map<std::pair<irep_idt, unsigned>, std::string> environment_cache;
  /// \return why a function on the path makes its call only when the
  ///   environment lacks a variable, or empty
  std::string environment_reason(
    const std::vector<std::pair<irep_idt, std::optional<targett>>> &levels);
  /// \return why a function on the path makes its call only when a request
  ///   is retried after a failed status, or empty
  std::string retried_reason(
    const std::vector<std::pair<irep_idt, std::optional<targett>>> &levels);

  std::optional<perf_x1_opt> primitive_op(
    const irep_idt &function,
    targett call,
    const std::string &primitive,
    std::string &why_not);
  std::optional<perf_x1_opt> lift(
    const perf_x1_opt &op,
    const irep_idt &function,
    targett call,
    const irep_idt &callee,
    bool through_pointer);
  /// Apply the argument conditions that depend on the key (a literal locale
  /// name, a numeric host) to \p op. \return false if \p op is cheap
  bool key_conditions(perf_x1_opt &op) const;
  void add(std::vector<perf_x1_opt> &ops, perf_x1_opt op) const;
  /// The operations of \p function that start in its own code, with keys
  /// in terms of its local variables and parameters, and their calls.
  std::vector<std::pair<perf_x1_opt, targett>>
  own_ops(const irep_idt &function);

  std::vector<evidencet> frequency(
    const irep_idt &function,
    targett site,
    const perf_x1_opt &op,
    const std::optional<std::set<irep_idt>> &exported);

  /// The client packages that call \p function in a loop.
  const std::set<std::string> *clients_of(const irep_idt &function) const;

  /// \return the instructions of \p function from which every path reaches
  ///   a call that does not return
  const perf_target_sett &cold(const irep_idt &function);
  /// \return true if \p call does not return: perf_does_not_return, or
  ///   a function with a body from whose entry every path ends the process
  bool does_not_return(targett call) const;
  std::set<irep_idt> cold_in_progress;
  const cache_testst &cache_tests(const irep_idt &function);
  /// \return the call of \p callee at \p location in \p function
  std::optional<targett> call_at(
    const irep_idt &function,
    const irep_idt &callee,
    const std::string &location) const;
  /// The functions on the path of \p e with the call that continues it.
  std::vector<std::pair<irep_idt, std::optional<targett>>>
  levels(const evidencet &e, const irep_idt &function, targett site) const;
  /// \return why a function on the path makes its call only on the miss
  ///   side of a cache test, or empty
  std::string cached_reason(
    const std::vector<std::pair<irep_idt, std::optional<targett>>> &levels);
  /// \return why the call is on an error path, or empty
  std::string cold_reason(
    const std::vector<std::pair<irep_idt, std::optional<targett>>> &levels);
  tript trip_count(const irep_idt &function, targett header);
  /// \return true if an exit of the loop with header \p header compares a
  ///   counter (only incremented or decremented by constants in the loop)
  ///   with an expression of constants and globals that are only written
  ///   during initialisation
  bool constant_bound(const irep_idt &function, targett header);
};

std::string
x1_analysist::call_text(const irep_idt &function, targett call) const
{
  std::string result;
  const exprt &f = call->call_function();
  if(f.id() == ID_symbol)
    result = perf_aspace_display_name(to_symbol_expr(f).get_identifier());
  else
    result = text(function, f);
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

void x1_analysist::note_addresses(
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
      (member.has_value() ? *member
                          : perf_aspace_display_name(
                              to_struct_tag_type(e.type()).get_identifier())) +
      ".";
    // an entry of a command or option table: an element of an array that
    // a string literal names (`{"add", cmd_add, ...}`)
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
        const exprt *f = &skip_typecast(e.operands()[i]);
        if(f->id() == ID_address_of)
          f = &skip_typecast(to_address_of_expr(*f).object());
        if(f->id() == ID_symbol && f->type().id() == ID_code)
        {
          address_uses[to_symbol_expr(*f).get_identifier()]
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

bool x1_analysist::only_in_tables(const irep_idt &function) const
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

void x1_analysist::collect()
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
        irep_idt callee;
        if(function.id() == ID_symbol)
        {
          callee = to_symbol_expr(function).get_identifier();
          call_sites[f.first].push_back({f.first, t, callee, false});
          callers[callee].push_back({f.first, t, callee, false});
        }
        else if(
          const auto targets =
            function_pointers.candidates(function, ns, max_candidates))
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
        for(std::size_t i = 0; i < arguments.size(); ++i)
        {
          if(start.has_value() && i == *start)
          {
            const exprt *a = &skip_typecast(arguments[i]);
            if(a->id() == ID_address_of)
              a = &skip_typecast(to_address_of_expr(*a).object());
            if(a->id() == ID_symbol && a->type().id() == ID_code)
              address_uses[to_symbol_expr(*a).get_identifier()].thread_start =
                true;
            continue;
          }
          note_addresses(
            arguments[i],
            {},
            callee.empty() ? std::optional<irep_idt>{}
                           : std::optional<irep_idt>{callee});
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
          {
            type = perf_aspace_display_name(
              to_struct_tag_type(compound.type()).get_identifier());
          }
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
    }
  }
  compute_init_only();
  // in a program, the functions that main, the initialisation and the
  // functions whose address is taken (callbacks, thread start routines)
  // reach: the code of libraries linked into the model that the program
  // does not use is no evidence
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
      const auto sites = call_sites.find(f);
      if(sites == call_sites.end())
        continue;
      for(const auto &site : sites->second)
        work.push_back(site.callee);
    }
  }
  // the globals written outside initialisation (also through an address
  // passed to a parameter that does not point to const)
  for(const auto &f : functions)
  {
    if(!f.second.body_available() || init_only.count(f.first) != 0)
      continue;
    for(auto it = f.second.body.instructions.begin();
        it != f.second.body.instructions.end();
        ++it)
    {
      const auto &t = *it;
      if(t.is_function_call())
      {
        const auto &arguments = t.call_arguments();
        for(std::size_t i = 0; i < arguments.size(); ++i)
        {
          const exprt &a = skip_typecast(arguments[i]);
          if(a.id() != ID_address_of || points_to_const(it, i))
            continue;
          const exprt &o = perf_lhs_root(to_address_of_expr(a).object());
          if(o.id() != ID_symbol || o.type().id() == ID_code)
            continue;
          const symbolt *symbol =
            goto_model.symbol_table.lookup(to_symbol_expr(o).identifier());
          if(symbol != nullptr && symbol->is_static_lifetime)
            runtime_written.insert(symbol->name);
        }
      }
      const exprt *lhs = t.is_assign()          ? &t.assign_lhs()
                         : t.is_function_call() ? &t.call_lhs()
                                                : nullptr;
      if(lhs == nullptr || lhs->is_nil())
        continue;
      const exprt &root = perf_lhs_root(*lhs);
      if(root.id() != ID_symbol)
        continue;
      const symbolt *symbol =
        goto_model.symbol_table.lookup(to_symbol_expr(root).identifier());
      if(symbol != nullptr && symbol->is_static_lifetime)
        runtime_written.insert(symbol->name);
    }
  }
}

void x1_analysist::compute_init_only()
{
  const auto &functions = goto_model.goto_functions.function_map;
  std::vector<irep_idt> candidates;
  for(const auto &f : functions)
  {
    if(!f.second.body_available())
      continue;
    if(f.first == INITIALIZE_FUNCTION || perf_aspace_is_init_name(f.first))
      init_only.insert(f.first);
    else if(library && is_public(f.first))
    {
      // an entry point of the library
    }
    else if(f.first != "main")
    {
      const auto use = address_uses.find(f.first);
      if(use != address_uses.end())
      {
        // a callback only registered for start-up, or to run once, is
        // init-only
        const bool init_callback =
          !use->second.registrars.empty() && use->second.members.empty() &&
          !use->second.other && !use->second.thread_start &&
          std::all_of(
            use->second.registrars.begin(),
            use->second.registrars.end(),
            [](const irep_idt &r)
            { return perf_aspace_is_init_registrar(r) || is_once_call(r); });
        if(init_callback)
          init_only.insert(f.first);
        continue;
      }
      if(callers.count(f.first) != 0)
        candidates.push_back(f.first);
    }
  }
  for(bool changed = true; changed;)
  {
    changed = false;
    for(const auto &f : candidates)
    {
      if(init_only.count(f) != 0)
        continue;
      bool all = true;
      for(const auto &site : callers.at(f))
      {
        if(init_only.count(site.caller) != 0)
          continue;
        if(site.caller == "main" && loops_of(site.caller, site.call).empty())
          continue;
        all = false;
        break;
      }
      if(all)
      {
        init_only.insert(f);
        changed = true;
      }
    }
  }
}

std::vector<x1_analysist::targett>
x1_analysist::loops_of(const irep_idt &function, targett t)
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
      return a.first < b.first ||
             (a.first == b.first &&
              a.second->location_number < b.second->location_number);
    });
  std::vector<targett> result;
  for(const auto &f : found)
    result.push_back(f.second);
  return result;
}

bool x1_analysist::event_loop(const irep_idt &function, targett header)
{
  const natural_loopst &l = loops(function);
  const auto loop = l.loop_map.find(header);
  if(loop == l.loop_map.end())
    return false;
  for(const auto &t : loop->second)
  {
    if(
      t->is_function_call() && t->call_function().id() == ID_symbol &&
      perf_aspace_is_event_wait(
        to_symbol_expr(t->call_function()).get_identifier()))
    {
      return true;
    }
  }
  return false;
}

source_locationt
x1_analysist::loop_location(const irep_idt &function, targett header)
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

void x1_analysist::roots(
  const irep_idt &function,
  const exprt &expr,
  perf_x1_keyt &key) const
{
  if(const auto literal = perf_string_literal(expr))
  {
    if(key.literals.size() < 4)
      key.literals.insert(*literal);
    return;
  }
  if(expr.id() == ID_string_constant)
  {
    if(key.literals.size() < 4)
      key.literals.insert(id2string(to_string_constant(expr).value()));
    return;
  }
  if(expr.is_constant() || expr.id() == ID_nil)
    return;
  if(expr.id() == ID_symbol)
  {
    if(expr.type().id() == ID_code)
      return;
    const irep_idt &id = to_symbol_expr(expr).get_identifier();
    const symbolt *symbol = goto_model.symbol_table.lookup(id);
    if(symbol != nullptr && symbol->is_static_lifetime)
    {
      key.globals.insert(id);
      return;
    }
    const goto_functiont *body = body_of(function);
    if(body != nullptr)
    {
      const auto &p = body->parameter_identifiers;
      const auto it = std::find(p.begin(), p.end(), id);
      if(it != p.end())
      {
        key.parameters.insert(static_cast<std::size_t>(it - p.begin()));
        return;
      }
    }
    key.locals.insert(id);
    return;
  }
  if(expr.id() == ID_side_effect || expr.id() == ID_nondet_symbol)
  {
    key.unknown = true;
    return;
  }
  for(const auto &op : expr.operands())
    roots(function, op, key);
}

void x1_analysist::add_defs(
  targett t,
  std::map<irep_idt, std::vector<deft>> &result) const
{
  if(t->is_assign())
  {
    const exprt &lhs = t->assign_lhs();
    const exprt &root = perf_lhs_root(lhs);
    if(root.id() != ID_symbol)
      return;
    deft d;
    d.at = t;
    d.sources.push_back(t->assign_rhs());
    // the index of an element written
    if(&root != &lhs)
    {
      lhs.visit_pre(
        [&d](const exprt &e)
        {
          if(e.id() == ID_index)
            d.sources.push_back(to_index_expr(e).index());
        });
    }
    result[to_symbol_expr(root).identifier()].push_back(std::move(d));
    return;
  }
  if(!t->is_function_call())
    return;
  const exprt &function = t->call_function();
  const bool through_pointer = function.id() != ID_symbol;
  const irep_idt callee =
    through_pointer ? irep_idt{} : to_symbol_expr(function).get_identifier();
  const std::string callee_name = perf_aspace_display_name(callee);
  const auto &arguments = t->call_arguments();
  const exprt &lhs = t->call_lhs();
  if(lhs.is_not_nil())
  {
    const exprt &root = perf_lhs_root(lhs);
    if(root.id() == ID_symbol)
    {
      deft d;
      d.at = t;
      d.call = true;
      d.callee = callee;
      d.sources = arguments;
      d.fresh = is_fresh(callee);
      d.through_pointer = through_pointer;
      d.result = true;
      result[to_symbol_expr(root).identifier()].push_back(std::move(d));
    }
  }
  // buffers that the call fills (not through parameters that point to
  // const, as the keys of the primitives)
  for(std::size_t i = 0; i < arguments.size(); ++i)
  {
    const exprt &a = skip_typecast(arguments[i]);
    if(a.id() != ID_address_of)
      continue;
    const exprt &object = perf_lhs_root(to_address_of_expr(a).object());
    if(object.id() != ID_symbol || object.type().id() == ID_code)
      continue;
    if(points_to_const(t, i))
      continue;
    deft d;
    d.at = t;
    d.call = true;
    d.callee = callee;
    for(std::size_t j = 0; j < arguments.size(); ++j)
    {
      if(j != i)
        d.sources.push_back(arguments[j]);
    }
    d.fresh = is_fresh(callee);
    d.through_pointer = through_pointer;
    result[to_symbol_expr(object).identifier()].push_back(std::move(d));
  }
}

const std::map<irep_idt, std::vector<deft>> &
x1_analysist::defs(const irep_idt &function)
{
  const auto known = defs_cache.find(function);
  if(known != defs_cache.end())
    return known->second;
  std::map<irep_idt, std::vector<deft>> result;
  const goto_functiont *body = body_of(function);
  if(body != nullptr)
  {
    const auto &instructions = body->body.instructions;
    for(auto t = instructions.begin(); t != instructions.end(); ++t)
      add_defs(t, result);
  }
  return defs_cache[function] = std::move(result);
}

void x1_analysist::join_definition(
  const irep_idt &function,
  const irep_idt &variable,
  const deft &def,
  perf_x1_keyt &result)
{
  perf_x1_keyt part;
  if(def.fresh)
    part.input = true;
  if(def.through_pointer)
    part.unknown = true;
  if(def.call && perf_aspace_display_name(def.callee) == "setlocale")
    part.restore = true;
  if(
    def.result && !def.fresh && !def.through_pointer &&
    body_of(def.callee) != nullptr &&
    !is_primitive_name(perf_aspace_display_name(def.callee)))
  {
    // the result of a function with a body: what its return values are
    // computed from, with its parameters replaced by the arguments
    const perf_x1_keyt returned = return_roots(def.callee);
    part.join(returned);
    part.parameters.clear();
    for(const auto p : returned.parameters)
    {
      if(p < def.sources.size())
        roots(function, def.sources[p], part);
      else
        part.unknown = true;
    }
  }
  else
  {
    for(const auto &s : def.sources)
      roots(function, s, part);
  }
  const std::set<irep_idt> locals = std::move(part.locals);
  part.locals.clear();
  for(const auto &l : locals)
  {
    if(l != variable)
      part.join(resolve_local(function, l));
  }
  // (the parameters of a resolved key are what the caller passes; those
  // that the function assigns are also resolved)
  const goto_functiont *body = body_of(function);
  if(body != nullptr)
  {
    const std::set<std::size_t> parameters = part.parameters;
    for(const auto p : parameters)
    {
      if(p < body->parameter_identifiers.size())
      {
        const irep_idt &id = body->parameter_identifiers[p];
        if(id != variable)
          part.join(resolve_local(function, id));
      }
    }
  }
  result.join(part);
}

irep_idt x1_analysist::buffer_writest::find(const irep_idt &id) const
{
  irep_idt current = id;
  for(auto it = parent.find(current);
      it != parent.end() && it->second != current;
      it = parent.find(current))
  {
    current = it->second;
  }
  return current;
}

bool x1_analysist::is_buffer_variable(const irep_idt &id) const
{
  const symbolt *symbol = goto_model.symbol_table.lookup(id);
  if(symbol == nullptr || symbol->is_static_lifetime)
    return false;
  const typet &type = symbol->type;
  if(type.id() == ID_array)
    return is_buffer_pointer(to_array_type(type).element_type());
  return is_buffer_pointer(type);
}

const x1_analysist::buffer_writest &
x1_analysist::buffer_writes(const irep_idt &function)
{
  const auto known = buffer_writes_cache.find(function);
  if(known != buffer_writes_cache.end())
    return known->second;
  buffer_writest result;
  const goto_functiont *body = body_of(function);
  if(body != nullptr)
  {
    auto unite = [&result](const irep_idt &a, const irep_idt &b)
    {
      const irep_idt ra = result.find(a), rb = result.find(b);
      if(ra != rb)
        result.parent[ra] = rb;
    };
    // the parameters that point to characters that are not const: a
    // buffer and pointers into it
    std::optional<irep_idt> first;
    for(const auto &p : body->parameter_identifiers)
    {
      const symbolt *symbol = goto_model.symbol_table.lookup(p);
      if(
        symbol == nullptr || !is_buffer_pointer(symbol->type) ||
        to_pointer_type(symbol->type).base_type().get_bool(ID_C_constant))
      {
        continue;
      }
      if(first.has_value())
        unite(p, *first);
      else
        first = p;
    }
    const auto &instructions = body->body.instructions;
    // the classes: assignments of a pointer derived from another
    for(const auto &t : instructions)
    {
      if(!t.is_assign())
        continue;
      const exprt &lhs_root = perf_lhs_root(t.assign_lhs());
      if(
        lhs_root.id() != ID_symbol ||
        !is_buffer_variable(to_symbol_expr(lhs_root).identifier()))
      {
        continue;
      }
      const auto base = buffer_base(t.assign_rhs());
      if(base.has_value() && is_buffer_variable(*base))
        unite(to_symbol_expr(lhs_root).identifier(), *base);
    }
    // the writes: through a pointer (`*p = c`, `p[i] = c`), and calls that
    // are passed a pointer to a parameter that does not point to const
    // (memcpy, strcpy, sprintf, a function that fills the buffer)
    for(auto t = instructions.begin(); t != instructions.end(); ++t)
    {
      if(t->is_assign())
      {
        const exprt &root = perf_lhs_root(t->assign_lhs());
        if(root.id() != ID_dereference)
          continue;
        const auto base = buffer_base(to_dereference_expr(root).pointer());
        if(!base.has_value() || !is_buffer_variable(*base))
          continue;
        deft d;
        d.at = t;
        d.sources.push_back(t->assign_rhs());
        result.writes[result.find(*base)].push_back(std::move(d));
        continue;
      }
      if(!t->is_function_call())
        continue;
      const exprt &function_expr = t->call_function();
      const bool through_pointer = function_expr.id() != ID_symbol;
      const irep_idt callee = through_pointer
                                ? irep_idt{}
                                : to_symbol_expr(function_expr).identifier();
      const auto &arguments = t->call_arguments();
      for(std::size_t i = 0; i < arguments.size(); ++i)
      {
        const exprt &a = skip_typecast(arguments[i]);
        // (an address of a variable is a definition of it, see add_defs)
        if(a.id() == ID_address_of || !is_buffer_pointer(a.type()))
          continue;
        if(points_to_const(t, i))
          continue;
        // a variable argument is read (printf, a log function), except by
        // the scanf family
        if(
          !is_declared_parameter(t, i) &&
          !has_suffix(perf_aspace_display_name(callee), "scanf"))
        {
          continue;
        }
        const auto base = buffer_base(a);
        if(!base.has_value() || !is_buffer_variable(*base))
          continue;
        deft d;
        d.at = t;
        d.call = true;
        d.callee = callee;
        for(std::size_t j = 0; j < arguments.size(); ++j)
        {
          if(j != i)
            d.sources.push_back(arguments[j]);
        }
        d.fresh = is_fresh(callee);
        d.through_pointer = through_pointer;
        result.writes[result.find(*base)].push_back(std::move(d));
      }
    }
  }
  return buffer_writes_cache[function] = std::move(result);
}

const std::vector<deft> &
x1_analysist::writes_into(const irep_idt &function, const irep_idt &id)
{
  static const std::vector<deft> none;
  if(!is_buffer_variable(id))
    return none;
  const buffer_writest &b = buffer_writes(function);
  const auto entry = b.writes.find(b.find(id));
  return entry == b.writes.end() ? none : entry->second;
}

perf_x1_keyt
x1_analysist::resolve_local(const irep_idt &function, const irep_idt &local)
{
  const auto id = std::make_pair(function, local);
  const auto known = resolved_cache.find(id);
  if(known != resolved_cache.end())
    return known->second;
  if(!resolving.insert(id).second)
    return {};
  perf_x1_keyt result;
  const auto &d = defs(function);
  const auto entry = d.find(local);
  const goto_functiont *body = body_of(function);
  const bool parameter =
    body != nullptr && std::find(
                         body->parameter_identifiers.begin(),
                         body->parameter_identifiers.end(),
                         local) != body->parameter_identifiers.end();
  if(entry == d.end())
  {
    // (a parameter that the function does not assign is what the caller
    // passes)
    if(!parameter)
      result.unknown = true;
  }
  else
  {
    for(const auto &def : entry->second)
      join_definition(function, local, def, result);
  }
  // what is written into the buffer that it points to (a path built in a
  // heap or caller buffer with memcpy or strcpy, or through a pointer into
  // it)
  for(const auto &def : writes_into(function, local))
    join_definition(function, local, def, result);
  resolving.erase(id);
  resolved_cache.emplace(id, result);
  return result;
}

bool x1_analysist::pure(const irep_idt &function)
{
  static const std::set<std::string> library = {
    "strlen",  "strcmp",        "strncmp", "strcasecmp", "strncasecmp",
    "strchr",  "strrchr",       "strstr",  "memcmp",     "memchr",
    "getenv",  "secure_getenv", "tolower", "toupper",    "isalpha",
    "isdigit", "isalnum",       "isspace", "isupper",    "islower"};
  const auto known = pure_cache.find(function);
  if(known != pure_cache.end())
    return known->second;
  const goto_functiont *body = body_of(function);
  if(body == nullptr)
    return library.count(perf_aspace_display_name(function)) != 0;
  // (recursion: impure)
  pure_cache[function] = false;
  bool result = true;
  for(const auto &t : body->body.instructions)
  {
    const exprt *lhs = t.is_assign()          ? &t.assign_lhs()
                       : t.is_function_call() ? &t.call_lhs()
                                              : nullptr;
    if(lhs != nullptr && lhs->is_not_nil())
    {
      const exprt &root = perf_lhs_root(*lhs);
      if(root.id() != ID_symbol)
        result = false;
      else
      {
        const symbolt *symbol =
          goto_model.symbol_table.lookup(to_symbol_expr(root).identifier());
        if(symbol != nullptr && symbol->is_static_lifetime)
          result = false;
      }
    }
    if(t.is_function_call())
    {
      if(t.call_function().id() != ID_symbol)
        result = false;
      else if(!pure(to_symbol_expr(t.call_function()).get_identifier()))
        result = false;
    }
    if(!result)
      break;
  }
  return pure_cache[function] = result;
}

perf_x1_keyt x1_analysist::return_roots(const irep_idt &function)
{
  const auto known = return_cache.find(function);
  if(known != return_cache.end())
    return known->second;
  if(!returning.insert(function).second)
    return {};
  perf_x1_keyt key;
  const goto_functiont *body = body_of(function);
  if(body != nullptr)
  {
    for(const auto &t : body->body.instructions)
    {
      if(t.is_set_return_value())
        roots(function, t.return_value(), key);
    }
  }
  key = resolve(function, key);
  returning.erase(function);
  return return_cache[function] = key;
}

perf_x1_keyt
x1_analysist::resolve(const irep_idt &function, const perf_x1_keyt &key)
{
  perf_x1_keyt result = key;
  result.locals.clear();
  for(const auto &l : key.locals)
    result.join(resolve_local(function, l));
  // a parameter that the function assigns (libbfd's try_load_plugin
  // replaces its name by that of a list entry) or whose buffer it writes
  // also depends on what is assigned or written
  const goto_functiont *body = body_of(function);
  if(body != nullptr)
  {
    for(const auto p : key.parameters)
    {
      if(p < body->parameter_identifiers.size())
        result.join(resolve_local(function, body->parameter_identifiers[p]));
    }
  }
  result.locals.clear();
  return result;
}

const std::set<irep_idt> &
x1_analysist::variant(const irep_idt &function, targett header)
{
  const auto id = std::make_pair(function, header->location_number);
  const auto known = variant_cache.find(id);
  if(known != variant_cache.end())
    return known->second;
  const natural_loopst &l = loops(function);
  const auto &loop = l.loop_map.at(header);
  std::map<irep_idt, std::vector<deft>> in_loop;
  for(const auto &t : loop)
    add_defs(t, in_loop);
  std::set<irep_idt> result;
  for(const auto &d : in_loop)
    result.insert(d.first);
  // a variable whose every definition in the loop is an assignment of an
  // expression of variables that do not change is invariant
  for(bool changed = true; changed;)
  {
    changed = false;
    for(auto it = result.begin(); it != result.end();)
    {
      bool invariant = true;
      for(const auto &d : in_loop.at(*it))
      {
        // (the result of a function that only computes it does not change
        // while its arguments do not)
        if(d.call && !(d.result && !d.fresh && pure(d.callee)))
        {
          invariant = false;
          break;
        }
        for(const auto &s : d.sources)
        {
          for(const auto &symbol : find_symbol_identifiers(s))
          {
            if(result.count(symbol) != 0)
              invariant = false;
          }
        }
        if(!invariant)
          break;
      }
      if(invariant)
      {
        it = result.erase(it);
        changed = true;
      }
      else
        ++it;
    }
  }
  return variant_cache[id] = std::move(result);
}

std::string x1_analysist::key_roots_text(
  const irep_idt &function,
  const perf_x1_keyt &key) const
{
  std::vector<std::string> parts;
  for(const auto &l : key.literals)
    parts.push_back("\"" + l + "\"");
  const goto_functiont *body = body_of(function);
  for(const auto p : key.parameters)
  {
    if(body != nullptr && p < body->parameter_identifiers.size())
      parts.push_back(
        "`" + name(function, body->parameter_identifiers[p]) + "`");
    else
      parts.push_back("argument " + std::to_string(p + 1));
  }
  for(const auto &l : key.locals)
    parts.push_back("`" + name(function, l) + "`");
  for(const auto &g : key.globals)
    parts.push_back("global `" + name(function, g) + "`");
  if(key.input)
    parts.push_back("input");
  if(key.unknown)
    parts.push_back("unknown values");
  if(parts.empty())
    return "constants";
  std::string result;
  for(std::size_t i = 0; i < parts.size() && i < 6; ++i)
    result += (i == 0 ? "" : ", ") + parts[i];
  return result;
}

key_classt x1_analysist::classify_loop(
  const irep_idt &function,
  targett header,
  const perf_x1_keyt &key,
  std::string &description)
{
  const std::set<irep_idt> &v = variant(function, header);
  const std::string roots = key_roots_text(function, key);
  if(key.input)
  {
    description = "variant: read from input (" + roots + ")";
    return key_classt::VARIANT;
  }
  std::vector<std::string> changing;
  const goto_functiont *body = body_of(function);
  for(const auto p : key.parameters)
  {
    if(
      body != nullptr && p < body->parameter_identifiers.size() &&
      v.count(body->parameter_identifiers[p]) != 0)
    {
      changing.push_back(name(function, body->parameter_identifiers[p]));
    }
  }
  for(const auto &l : key.locals)
  {
    if(v.count(l) != 0)
      changing.push_back(name(function, l));
  }
  for(const auto &g : key.globals)
  {
    if(v.count(g) != 0)
      changing.push_back(name(function, g));
  }
  if(!changing.empty())
  {
    std::string list;
    for(std::size_t i = 0; i < changing.size() && i < 4; ++i)
      list += (i == 0 ? "`" : ", `") + changing[i] + "`";
    description = "variant: " + list + " changes in the loop (key from " +
                  roots + "); a cache by key helps if the keys repeat";
    return key_classt::VARIANT;
  }
  // a buffer that the key points to and that the loop writes with values
  // that change (a path built from each directory entry); the pointer
  // itself is not variant, nor what else depends on it
  {
    std::vector<irep_idt> pointers{key.locals.begin(), key.locals.end()};
    for(const auto p : key.parameters)
    {
      if(body != nullptr && p < body->parameter_identifiers.size())
        pointers.push_back(body->parameter_identifiers[p]);
    }
    const auto &loop = loops(function).loop_map.at(header);
    for(const auto &pointer : pointers)
    {
      for(const auto &w : writes_into(function, pointer))
      {
        if(!loop.contains(w.at))
          continue;
        bool changes = w.fresh || w.through_pointer;
        for(const auto &source : w.sources)
        {
          for(const auto &symbol : find_symbol_identifiers(source))
            changes |= v.count(symbol) != 0;
        }
        if(changes)
        {
          description = "variant: the buffer of `" + name(function, pointer) +
                        "` is written in the loop (key from " + roots +
                        "); a cache by key helps if the keys repeat";
          return key_classt::VARIANT;
        }
      }
    }
  }
  if(key.unknown)
  {
    description = "unknown: depends on " + roots;
    return key_classt::UNKNOWN;
  }
  // (locals that do not change in the loop are constant if what they are
  // computed from is)
  const perf_x1_keyt resolved = resolve(function, key);
  bool constant =
    resolved.parameters.empty() && !resolved.input && !resolved.unknown;
  for(const auto &g : resolved.globals)
    constant &= runtime_written.count(g) == 0;
  if(constant)
  {
    description = "constant: " + key_roots_text(function, resolved);
    return key_classt::CONSTANT;
  }
  description = "invariant: depends on " + roots + ", not assigned in the loop";
  return key_classt::INVARIANT;
}

key_classt x1_analysist::classify_entry(
  const irep_idt &function,
  const perf_x1_keyt &key,
  std::string &description) const
{
  const std::string roots = key_roots_text(function, key);
  if(key.input)
  {
    description = "variant: read from input (" + roots + ")";
    return key_classt::VARIANT;
  }
  if(!key.parameters.empty())
  {
    description = "from the caller: depends on the arguments (" + roots + ")";
    return key_classt::CLIENT;
  }
  if(key.unknown)
  {
    description = "unknown: depends on " + roots;
    return key_classt::UNKNOWN;
  }
  bool constant = true;
  for(const auto &g : key.globals)
    constant &= runtime_written.count(g) == 0;
  description = (constant ? "constant: " : "invariant: global state: ") + roots;
  return constant ? key_classt::CONSTANT : key_classt::INVARIANT;
}

bool x1_analysist::retry_loop(
  const irep_idt &function,
  targett header,
  targett call)
{
  const auto id =
    std::make_tuple(function, header->location_number, call->location_number);
  const auto known = retry_cache.find(id);
  if(known != retry_cache.end())
    return known->second;
  return retry_cache[id] = compute_retry_loop(function, header, call) ||
                           !status_retry(function, header, call).empty();
}

std::string x1_analysist::status_retry(
  const irep_idt &function,
  targett header,
  targett call)
{
  const status_guardt &g = status_guard(function, call);
  if(!g.guard.has_value())
    return {};
  const auto &loop = loops(function).loop_map.at(header);
  return loop.contains(*g.guard) ? g.text : std::string{};
}

const x1_analysist::status_guardt &
x1_analysist::status_guard(const irep_idt &function, targett call)
{
  const auto id = std::make_pair(function, call->location_number);
  const auto known = status_guard_cache.find(id);
  if(known != status_guard_cache.end())
    return known->second;
  return status_guard_cache[id] = compute_status_guard(function, call);
}

x1_analysist::status_guardt
x1_analysist::compute_status_guard(const irep_idt &function, targett call)
{
  status_guardt result;
  const goto_functiont *f = body_of(function);
  if(f == nullptr || f->body.instructions.size() > 20000)
    return result;
  const goto_programt &body = f->body;
  const auto &d = defs(function);
  // a status: an integer variable that the function sets only from the
  // results of calls other than \p call that do more than compute (not
  // strcmp), also through a temporary or a buffer the call fills, and from
  // constants
  auto is_call_def = [&](const deft &def)
  {
    return def.call && def.at != call && !def.fresh &&
           (def.through_pointer || !pure(def.callee));
  };
  auto from_calls = [&](const irep_idt &v)
  {
    const auto entry = d.find(v);
    if(entry == d.end())
      return false;
    bool any_call = false;
    for(const auto &def : entry->second)
    {
      if(def.call)
      {
        if(!is_call_def(def))
          return false;
        any_call = true;
        continue;
      }
      if(def.sources.size() != 1)
        return false;
      const exprt &rhs = skip_typecast(def.sources.front());
      if(rhs.is_constant())
        continue;
      if(rhs.id() != ID_symbol)
        return false;
      const auto temporary = d.find(to_symbol_expr(rhs).identifier());
      if(temporary == d.end())
        return false;
      for(const auto &td : temporary->second)
      {
        if(!is_call_def(td))
          return false;
      }
      any_call = true;
    }
    return any_call;
  };
  auto is_status = [&](const exprt &e)
  {
    const exprt &v = skip_typecast(e);
    if(v.id() != ID_symbol)
      return false;
    const typet &type = v.type();
    if(
      type.id() != ID_signedbv && type.id() != ID_unsignedbv &&
      type.id() != ID_c_enum_tag && type.id() != ID_c_enum &&
      type.id() != ID_c_bool && type.id() != ID_bool)
    {
      return false;
    }
    const symbolt *symbol =
      goto_model.symbol_table.lookup(to_symbol_expr(v).identifier());
    if(symbol == nullptr || symbol->is_static_lifetime)
      return false;
    return from_calls(to_symbol_expr(v).identifier());
  };
  // the instructions that the entry reaches without the edge of \p guard
  // to its target (\p avoid_target) or to the next instruction
  auto reach = [&](targett guard, bool avoid_target)
  {
    perf_target_sett seen;
    std::vector<targett> work{body.instructions.begin()};
    while(!work.empty())
    {
      const targett t = work.back();
      work.pop_back();
      if(t == body.instructions.end() || !seen.insert(t).second)
        continue;
      for(const auto &next : body.get_successors(t))
      {
        if(t == guard)
        {
          const bool is_target = next == t->get_target();
          const bool is_fallthrough = next == std::next(t);
          // (a goto to the next instruction is both edges)
          if(
            (avoid_target && is_target && !is_fallthrough) ||
            (!avoid_target && is_fallthrough && !is_target))
          {
            continue;
          }
        }
        work.push_back(next);
      }
    }
    return seen;
  };
  for(auto g = body.instructions.begin(); g != body.instructions.end(); ++g)
  {
    if(!g->is_goto() || g->condition().is_true() || g->targets.size() != 1)
      continue;
    // the side of the test on which the status equals a constant
    exprt c = g->condition();
    bool positive = true;
    while(c.id() == ID_not)
    {
      positive = !positive;
      c = to_not_expr(c).op();
    }
    if(
      (c.id() != ID_equal && c.id() != ID_notequal) || c.operands().size() != 2)
    {
      continue;
    }
    if(c.id() == ID_notequal)
      positive = !positive;
    const exprt &a = c.operands()[0];
    const exprt &b = c.operands()[1];
    const exprt *status = nullptr;
    const exprt *value = nullptr;
    if(skip_typecast(b).is_constant() && is_status(a))
    {
      status = &a;
      value = &b;
    }
    else if(skip_typecast(a).is_constant() && is_status(b))
    {
      status = &b;
      value = &a;
    }
    if(status == nullptr)
      continue;
    // `positive`: the status equals the constant when the goto is taken;
    // the call must not be reachable from the entry without that edge
    const perf_target_sett without = reach(g, positive);
    if(without.count(call) != 0)
      continue;
    // the recovery: the call or a call made only on that side
    bool recovers = false;
    for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
    {
      if(
        t->is_function_call() && t->call_function().id() == ID_symbol &&
        without.count(t) == 0 &&
        is_recovery_name(to_symbol_expr(t->call_function()).identifier()))
      {
        recovers = true;
        break;
      }
    }
    if(!recovers)
      continue;
    // (the nearest test before the call: the status of the request, not
    // the success of an earlier call)
    if(
      result.guard.has_value() &&
      !(g->location_number < call->location_number &&
        g->location_number > (*result.guard)->location_number))
    {
      continue;
    }
    result.guard = g;
    result.text = "`" + text(function, skip_typecast(*status)) + "` is " +
                  text(function, skip_typecast(*value)) + " (" +
                  perf_aspace_location_text(g->source_location()) + ")";
  }
  return result;
}

bool x1_analysist::compute_retry_loop(
  const irep_idt &function,
  targett header,
  targett call)
{
  const natural_loopst &l = loops(function);
  const auto &loop = l.loop_map.at(header);
  std::map<irep_idt, std::vector<deft>> in_loop;
  for(const auto &t : loop)
    add_defs(t, in_loop);
  // the call's result and the buffers it fills, errno, doubled sizes
  std::set<irep_idt> result;
  std::map<irep_idt, std::vector<deft>> of_call;
  add_defs(call, of_call);
  for(const auto &d : of_call)
    result.insert(d.first);
  std::set<irep_idt> counters;
  for(const auto &d : in_loop)
  {
    bool errno_location = false, doubled = true, counter = true;
    for(const auto &def : d.second)
    {
      errno_location |=
        def.call && perf_aspace_display_name(def.callee) == "__errno_location";
      const exprt *rhs = def.call || def.sources.empty()
                           ? nullptr
                           : &skip_typecast(def.sources[0]);
      const bool self =
        rhs != nullptr && rhs->operands().size() == 2 &&
        skip_typecast(rhs->operands()[0]).id() == ID_symbol &&
        to_symbol_expr(skip_typecast(rhs->operands()[0])).get_identifier() ==
          d.first;
      const bool constant_operand =
        self && skip_typecast(rhs->operands()[1]).is_constant();
      doubled &= self && (rhs->id() == ID_mult || rhs->id() == ID_shl) &&
                 constant_operand;
      counter &= self && (rhs->id() == ID_plus || rhs->id() == ID_minus) &&
                 constant_operand;
    }
    if(errno_location || doubled)
      result.insert(d.first);
    else if(counter)
      counters.insert(d.first);
  }
  // values computed from the call's result, errno and constants only
  // (goto-cc's temporaries of `pw == 0 && errno == EINTR`)
  for(std::size_t round = 0; round < 3; ++round)
  {
    for(const auto &d : in_loop)
    {
      if(result.count(d.first) != 0)
        continue;
      bool from_result = false, other = false;
      for(const auto &def : d.second)
      {
        other |= def.call;
        for(const auto &s : def.sources)
        {
          for(const auto &symbol : find_symbol_identifiers(s))
          {
            if(result.count(symbol) != 0)
              from_result = true;
            else
              other = true;
          }
        }
      }
      if(from_result && !other)
        result.insert(d.first);
    }
  }
  bool depends = false;
  for(const auto &t : loop)
  {
    if(!t->is_goto() || t->condition().is_true())
      continue;
    bool exits = false;
    for(const auto &target : t->targets)
      exits |= !loop.contains(target) || target == header;
    if(!exits)
      continue;
    bool on_result = false, on_counter = false, on_bound = false;
    for(const auto &symbol : find_symbol_identifiers(t->condition()))
    {
      const symbolt *s = goto_model.symbol_table.lookup(symbol);
      if(s != nullptr && s->type.id() == ID_code)
        continue;
      if(result.count(symbol) != 0)
        on_result = true;
      else if(counters.count(symbol) != 0)
        on_counter = true;
      else if(in_loop.count(symbol) != 0)
      {
        // another variable that changes in the loop: an iteration
        return false;
      }
      else
        on_bound = true;
    }
    // a counter compared with a variable (`i < n`) iterates over items; a
    // counter compared with a constant bounds the retries
    if(on_counter && on_bound)
      return false;
    depends |= on_result;
  }
  return depends;
}

bool x1_analysist::key_conditions(perf_x1_opt &op) const
{
  const x1_primitivet *p = x1_primitive_of(id2string(op.primitive));
  if(p == nullptr || !op.key.only_literals())
    return true;
  const auto &literals = op.key.literals;
  auto all = [&literals](const std::function<bool(const std::string &)> &f)
  { return std::all_of(literals.begin(), literals.end(), f); };
  auto c_locale = [](const std::string &l) { return l == "C" || l == "POSIX"; };
  switch(p->condition)
  {
  case conditiont::LOCALE_SET:
    if(all(c_locale) && op.tier != perf_x1_tiert::C)
    {
      op.tier = perf_x1_tiert::C;
      op.notes.push_back(
        "the locale is C or POSIX: 0.32 to 0.50 us per switch and restore");
    }
    return true;
  case conditiont::LOCALE_NEW:
    // 0.047 us with strtod_l and freelocale
    return !all(c_locale);
  case conditiont::HOST:
    return !all(is_numeric_host);
  case conditiont::NONE:
  case conditiont::NAMEINFO:
  case conditiont::PATH:
  case conditiont::SYSCONF:
  case conditiont::DLOPEN:
    return true;
  }
  UNREACHABLE;
}

std::optional<perf_x1_opt> x1_analysist::primitive_op(
  const irep_idt &function,
  targett call,
  const std::string &primitive,
  std::string &why_not)
{
  const x1_primitivet *p = x1_primitive_of(primitive);
  if(p == nullptr)
    return {};
  const auto &arguments = call->call_arguments();
  auto constant_argument = [&](std::size_t i) -> std::optional<mp_integer>
  {
    if(i >= arguments.size())
      return {};
    const exprt s = simplify_expr(arguments[i], ns);
    if(!s.is_constant())
      return {};
    return numeric_cast<mp_integer>(to_constant_expr(s));
  };
  auto null_argument = [&](std::size_t i)
  {
    if(i >= arguments.size())
      return false;
    const exprt s = simplify_expr(skip_typecast(arguments[i]), ns);
    return s.is_constant() && (s.is_zero() || s.get(ID_value) == ID_NULL);
  };
  perf_x1_opt op;
  op.family = p->family;
  op.tier = p->tier;
  op.primitive = primitive;
  op.chain.push_back(
    {function,
     primitive,
     perf_aspace_location_text(call->source_location()),
     false});
  for(const auto k : p->keys)
  {
    if(k < arguments.size())
    {
      roots(function, arguments[k], op.key);
      if(op.key.text.empty())
        op.key.text = text(function, arguments[k]);
    }
  }
  switch(p->condition)
  {
  case conditiont::NONE:
  case conditiont::PATH:
    break;
  case conditiont::LOCALE_SET:
  {
    if(null_argument(1))
    {
      why_not = "a query of the current locale";
      return {};
    }
    // a restore of a locale that setlocale returned
    const perf_x1_keyt resolved = resolve(function, op.key);
    if(resolved.restore)
    {
      op.tier = perf_x1_tiert::C;
      op.notes.push_back(
        "restores a locale that setlocale returned (a save and restore "
        "pair)");
    }
    break;
  }
  case conditiont::LOCALE_NEW:
    break;
  case conditiont::HOST:
  {
    if(null_argument(0))
    {
      why_not = "no host name (a local or passive address)";
      return {};
    }
    // hints->ai_flags with AI_NUMERICHOST (4) in every assignment of the
    // function
    if(primitive == "getaddrinfo" && arguments.size() >= 3)
    {
      bool any = false, numeric = true;
      for(const auto &t : body_of(function)->body.instructions)
      {
        if(
          !t.is_assign() || t.assign_lhs().id() != ID_member ||
          to_member_expr(t.assign_lhs()).get_component_name() != "ai_flags")
        {
          continue;
        }
        any = true;
        const exprt value = simplify_expr(t.assign_rhs(), ns);
        const auto flags = value.is_constant()
                             ? numeric_cast<mp_integer>(to_constant_expr(value))
                             : std::optional<mp_integer>{};
        numeric &= flags.has_value() && (*flags / 4) % 2 == 1;
      }
      if(any && numeric)
      {
        why_not = "AI_NUMERICHOST: no name resolution";
        return {};
      }
    }
    break;
  }
  case conditiont::NAMEINFO:
  {
    const auto flags = constant_argument(6);
    if(flags.has_value() && *flags % 2 == 1)
    {
      why_not = "NI_NUMERICHOST: no name resolution";
      return {};
    }
    break;
  }
  case conditiont::SYSCONF:
  {
    // _SC_NPROCESSORS_CONF, _SC_NPROCESSORS_ONLN, _SC_PHYS_PAGES,
    // _SC_AVPHYS_PAGES read /sys or /proc on Linux (glibc)
    const auto name = constant_argument(0);
    if(!name.has_value() || *name < 83 || *name > 86)
    {
      why_not = "a sysconf value that glibc answers without a system call";
      return {};
    }
    op.notes.push_back(
      "sysconf(" + integer2string(*name) + ") reads /sys or /proc");
    break;
  }
  case conditiont::DLOPEN:
    if(null_argument(p->keys.front()))
    {
      why_not = "dlopen of the main program";
      return {};
    }
    break;
  }
  if(!key_conditions(op))
  {
    why_not = "a cheap argument (" + op.key.text + ")";
    return {};
  }
  return op;
}

std::optional<perf_x1_opt> x1_analysist::lift(
  const perf_x1_opt &op,
  const irep_idt &function,
  targett call,
  const irep_idt &callee,
  bool through_pointer)
{
  if(op.chain.size() >= max_chain)
    return {};
  perf_x1_opt result = op;
  result.chain.insert(
    result.chain.begin(),
    perf_aspace_stept{
      function,
      callee,
      perf_aspace_location_text(call->source_location()),
      through_pointer});
  result.key.parameters.clear();
  result.key.locals.clear();
  const auto &arguments = call->call_arguments();
  for(const auto p : op.key.parameters)
  {
    if(p < arguments.size())
      roots(function, arguments[p], result.key);
    else
      result.key.unknown = true;
  }
  if(!key_conditions(result))
    return {};
  return result;
}

void x1_analysist::add(std::vector<perf_x1_opt> &ops, perf_x1_opt op) const
{
  if(ops.size() >= max_ops)
    return;
  // a path operation whose key can never be constant is not one
  if(op.family == perf_x1_familyt::PATH && (op.key.input || op.key.unknown))
    return;
  if(op.family == perf_x1_familyt::PATH)
  {
    for(const auto &g : op.key.globals)
    {
      if(runtime_written.count(g) != 0)
        return;
    }
  }
  for(const auto &o : ops)
  {
    if(!(o < op) && !(op < o))
      return;
  }
  ops.push_back(std::move(op));
}

std::vector<std::pair<perf_x1_opt, x1_analysist::targett>>
x1_analysist::own_ops(const irep_idt &function)
{
  std::vector<std::pair<perf_x1_opt, targett>> result;
  const auto sites = call_sites.find(function);
  if(sites == call_sites.end())
    return result;
  for(const auto &site : sites->second)
  {
    if(site.through_pointer)
      continue;
    const std::string callee = perf_aspace_display_name(site.callee);
    std::string why_not;
    if(auto op = primitive_op(function, site.call, callee, why_not))
    {
      // (the key's locals are kept: the loops of this function see them)
      if(result.size() < max_ops)
        result.emplace_back(std::move(*op), site.call);
      continue;
    }
    if(is_primitive_name(callee) || body_of(site.callee) != nullptr)
      continue;
    if(const auto *summary = database.find(site.callee))
    {
      for(const auto &o : summary->library_ops)
      {
        if(auto lifted = lift(o, function, site.call, site.callee, false))
        {
          if(result.size() < max_ops)
            result.emplace_back(std::move(*lifted), site.call);
        }
      }
    }
  }
  return result;
}

const std::vector<perf_x1_opt> &x1_analysist::ops(const irep_idt &function)
{
  static const std::vector<perf_x1_opt> none;
  const auto done = memo.find(function);
  if(done != memo.end())
    return done->second;
  if(body_of(function) == nullptr || !in_progress.insert(function).second)
    return none;
  std::vector<perf_x1_opt> result;
  if(!is_primitive_name(perf_aspace_display_name(function)))
  {
    for(auto &own : own_ops(function))
    {
      own.first.key = resolve(function, own.first.key);
      add(result, std::move(own.first));
    }
    const auto sites = call_sites.find(function);
    if(sites != call_sites.end())
    {
      for(const auto &site : sites->second)
      {
        if(is_primitive_name(perf_aspace_display_name(site.callee)))
          continue;
        std::vector<perf_x1_opt> callee_ops;
        if(body_of(site.callee) != nullptr)
          callee_ops = ops(site.callee);
        else if(site.through_pointer)
        {
          if(const auto *summary = database.find(site.callee))
            callee_ops = summary->library_ops;
        }
        for(const auto &o : callee_ops)
        {
          if(
            auto lifted =
              lift(o, function, site.call, site.callee, site.through_pointer))
          {
            lifted->key = resolve(function, lifted->key);
            add(result, std::move(*lifted));
          }
        }
      }
    }
  }
  in_progress.erase(function);
  return memo.emplace(function, std::move(result)).first->second;
}

void x1_analysist::read_client_loops(const std::string &file, messaget &log)
{
  std::ifstream in{file};
  if(!in)
  {
    log.warning() << "perf-findings: cannot read client loops from '" << file
                  << "'" << messaget::eom;
    return;
  }
  client_loops_known = true;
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

const std::set<std::string> *
x1_analysist::clients_of(const irep_idt &function) const
{
  const auto entry = client_loops.find(perf_aspace_display_name(function));
  return entry == client_loops.end() ? nullptr : &entry->second;
}

std::vector<evidencet> x1_analysist::frequency(
  const irep_idt &function,
  targett site,
  const perf_x1_opt &op,
  const std::optional<std::set<irep_idt>> &exported)
{
  std::vector<evidencet> result;
  struct nodet
  {
    irep_idt function;
    perf_x1_opt op;
    std::size_t depth;
    std::vector<perf_aspace_stept> path;
    targett site;
  };
  std::vector<std::string> retry;
  auto loop_evidence = [&](const nodet &node)
  {
    for(const auto &header : loops_of(node.function, node.site))
    {
      if(retry_loop(node.function, header, node.site))
      {
        const std::string text =
          "a retry loop at " +
          perf_aspace_location_text(loop_location(node.function, header));
        if(std::find(retry.begin(), retry.end(), text) == retry.end())
          retry.push_back(text);
        continue;
      }
      evidencet e;
      e.kind = event_loop(node.function, header) ? evidence_kindt::EVENT_LOOP
                                                 : evidence_kindt::LOOP;
      e.depth = node.depth;
      e.function = node.function;
      e.site = node.site;
      e.path = node.path;
      e.op = node.op;
      e.header = header;
      e.location = loop_location(node.function, header);
      e.key_class =
        classify_loop(node.function, header, node.op.key, e.key_text);
      e.text =
        std::string{
          e.kind == evidence_kindt::EVENT_LOOP ? "in the event loop of "
                                               : "in the loop of "} +
        perf_aspace_display_name(node.function) + " at " +
        perf_aspace_location_text(e.location);
      result.push_back(std::move(e));
      return;
    }
  };
  std::vector<nodet> queue{{function, op, 0, {}, site}};
  std::set<std::pair<irep_idt, perf_x1_keyt>> seen;
  loop_evidence(queue.front());
  for(std::size_t next = 0; next < queue.size() && next < 400; ++next)
  {
    // copy: the queue grows
    const nodet node = queue[next];
    perf_x1_opt resolved = node.op;
    resolved.key = resolve(node.function, node.op.key);
    if(!seen.insert({node.function, resolved.key}).second && next != 0)
      continue;
    auto entry_evidence = [&](evidence_kindt kind, const std::string &what)
    {
      evidencet e;
      e.kind = kind;
      e.depth = node.depth;
      e.function = node.function;
      e.site = node.site;
      e.path = node.path;
      e.op = resolved;
      e.key_class = classify_entry(node.function, resolved.key, e.key_text);
      const goto_functiont *body = body_of(node.function);
      if(body != nullptr && !body->body.instructions.empty())
        e.location = body->body.instructions.front().source_location();
      e.text = what;
      return e;
    };
    if(init_only.count(node.function) == 0)
    {
      const auto use = address_uses.find(node.function);
      // (a command or option handler runs once per command, not per
      // request)
      if(use != address_uses.end() && !only_in_tables(node.function))
      {
        std::string as;
        if(!use->second.members.empty())
          as = "stored in " + *use->second.members.begin();
        else
        {
          for(const auto &r : use->second.registrars)
          {
            if(!is_once_call(r))
            {
              as = "passed to " + perf_aspace_display_name(r);
              break;
            }
          }
        }
        if(!as.empty())
        {
          result.push_back(entry_evidence(
            evidence_kindt::CALLBACK,
            "callback " + perf_aspace_display_name(node.function) + " (" + as +
              ")"));
        }
      }
      if(
        library && (exported.has_value() ? exported->count(node.function) != 0
                                         : is_public(node.function)))
      {
        const auto *clients = clients_of(node.function);
        evidencet e = entry_evidence(
          clients != nullptr ? evidence_kindt::CLIENT_LOOP
                             : evidence_kindt::EXPORTED,
          "exported " + perf_aspace_display_name(node.function));
        if(clients != nullptr)
        {
          e.clients = *clients;
          e.client_via = perf_aspace_display_name(node.function);
          e.text += " (called in a loop by " + std::to_string(clients->size()) +
                    " client packages)";
        }
        result.push_back(std::move(e));
      }
    }
    if(node.depth >= max_depth)
      continue;
    const auto sites = callers.find(node.function);
    if(sites == callers.end())
      continue;
    for(const auto &s : sites->second)
    {
      if(init_only.count(s.caller) != 0)
        continue;
      if(s.caller == "main" && loops_of(s.caller, s.call).empty())
        continue;
      auto lifted =
        lift(resolved, s.caller, s.call, node.function, s.through_pointer);
      if(!lifted.has_value())
        continue;
      std::vector<perf_aspace_stept> path = node.path;
      path.insert(path.begin(), lifted->chain.front());
      nodet caller{s.caller, *lifted, node.depth + 1, std::move(path), s.call};
      loop_evidence(caller);
      queue.push_back(std::move(caller));
    }
  }
  for(auto &e : result)
    e.retry = retry;
  return result;
}

bool x1_analysist::does_not_return(targett call) const
{
  if(perf_does_not_return(*call, ns))
    return true;
  const exprt &function = call->call_function();
  if(function.id() != ID_symbol)
    return false;
  const irep_idt &callee = to_symbol_expr(function).get_identifier();
  // a function with a body from whose entry every path ends the process
  // (Ruby's rb_assert_failure ends in rb_bug and abort)
  const goto_functiont *body = body_of(callee);
  if(
    body == nullptr || body->body.instructions.empty() ||
    cold_in_progress.count(callee) != 0)
  {
    return false;
  }
  return const_cast<x1_analysist *>(this)->cold(callee).count(
           body->body.instructions.begin()) != 0;
}

const perf_target_sett &x1_analysist::cold(const irep_idt &function)
{
  const auto known = cold_cache.find(function);
  if(known != cold_cache.end())
    return known->second;
  perf_target_sett result;
  const goto_functiont *body = body_of(function);
  if(body != nullptr && body->body.instructions.size() <= 20000)
  {
    cold_in_progress.insert(function);
    const auto &instructions = body->body.instructions;
    for(auto t = instructions.begin(); t != instructions.end(); ++t)
    {
      if(t->is_function_call() && does_not_return(t))
        result.insert(t);
    }
    cold_in_progress.erase(function);
    for(bool changed = !result.empty(); changed;)
    {
      changed = false;
      for(auto t = instructions.begin(); t != instructions.end(); ++t)
      {
        if(result.count(t) != 0 || t->is_end_function())
          continue;
        const auto successors = body->body.get_successors(t);
        if(successors.empty())
          continue;
        bool all = true;
        for(const auto &s : successors)
          all &= result.count(s) != 0;
        if(all)
        {
          result.insert(t);
          changed = true;
        }
      }
    }
  }
  return cold_cache[function] = std::move(result);
}

const x1_analysist::cache_testst &
x1_analysist::cache_tests(const irep_idt &function)
{
  const auto known = cache_tests_cache.find(function);
  if(known != cache_tests_cache.end())
    return known->second;
  cache_testst result;
  const goto_functiont *f = body_of(function);
  if(
    f != nullptr && !f->body.instructions.empty() &&
    f->body.instructions.size() <= 3000)
  {
    const auto &body = f->body;
    const auto no_fill = [](targett t)
    {
      const exprt &callee = t->call_function();
      if(callee.id() != ID_symbol)
        return false;
      for(const auto &word : perf_aspace_name_words(
            perf_aspace_display_name(to_symbol_expr(callee).identifier())))
      {
        if(
          word == "lock" || word == "unlock" || word == "log" ||
          word == "printf")
          return true;
      }
      return false;
    };
    std::vector<perf_cache_testt> tests = perf_find_cache_tests(
      body, nullptr, body.instructions.begin(), ns, no_fill);
    // a cache that the function clears before it tests it (after a check
    // of the cached object against the current key) may miss on every
    // call (GLib's tz_local when TZ is not set): an assignment of zero to
    // what the test reads, directly or through a pointer to it, or a call
    // named for clearing that is passed its address
    auto clearing = [](const irep_idt &callee)
    {
      for(const auto &w :
          perf_aspace_name_words(perf_aspace_display_name(callee)))
      {
        if(
          w == "clear" || w == "free" || w == "unref" || w == "destroy" ||
          w == "reset" || w == "invalidate" || w == "flush")
        {
          return true;
        }
      }
      return false;
    };
    for(const auto &test : tests)
    {
      const auto read = find_symbol_identifiers(test.test->condition());
      auto reads = [&read](const exprt &e)
      {
        const exprt &o = perf_lhs_root(e);
        return o.id() == ID_symbol &&
               read.count(to_symbol_expr(o).identifier()) != 0;
      };
      std::set<irep_idt> pointers;
      bool cleared = false;
      for(const auto &t : body.instructions)
      {
        if(t.location_number >= test.test->location_number)
          break;
        if(t.is_assign())
        {
          const exprt &lhs = t.assign_lhs();
          const exprt rhs = simplify_expr(t.assign_rhs(), ns);
          const exprt &value = skip_typecast(rhs);
          if(value.id() == ID_address_of && lhs.id() == ID_symbol)
          {
            if(reads(to_address_of_expr(value).object()))
              pointers.insert(to_symbol_expr(lhs).identifier());
          }
          if(
            !rhs.is_zero() &&
            !(rhs.is_constant() && rhs.get(ID_value) == ID_NULL))
            continue;
          if(reads(lhs) && lhs.id() == ID_symbol)
            cleared = true;
          if(lhs.id() == ID_dereference)
          {
            const exprt &p = skip_typecast(to_dereference_expr(lhs).pointer());
            cleared |= p.id() == ID_symbol &&
                       pointers.count(to_symbol_expr(p).identifier()) != 0;
          }
        }
        else if(
          t.is_function_call() && t.call_function().id() == ID_symbol &&
          clearing(to_symbol_expr(t.call_function()).get_identifier()))
        {
          for(const auto &a : t.call_arguments())
          {
            const exprt &e = skip_typecast(a);
            if(e.id() == ID_address_of && reads(to_address_of_expr(e).object()))
              cleared = true;
          }
        }
      }
      if(!cleared)
        result.tests.push_back(test);
    }
    if(!result.tests.empty())
    {
      result.hit =
        perf_hit_path(body, nullptr, body.instructions.begin(), result.tests);
    }
  }
  return cache_tests_cache[function] = std::move(result);
}

std::optional<x1_analysist::targett> x1_analysist::call_at(
  const irep_idt &function,
  const irep_idt &callee,
  const std::string &location) const
{
  const auto sites = call_sites.find(function);
  if(sites == call_sites.end())
    return {};
  for(const auto &s : sites->second)
  {
    if(
      s.callee == callee &&
      perf_aspace_location_text(s.call->source_location()) == location)
    {
      return s.call;
    }
  }
  return {};
}

std::vector<std::pair<irep_idt, std::optional<x1_analysist::targett>>>
x1_analysist::levels(const evidencet &e, const irep_idt &function, targett site)
  const
{
  std::vector<std::pair<irep_idt, std::optional<targett>>> result;
  for(const auto &step : e.path)
  {
    result.emplace_back(
      step.function, call_at(step.function, step.callee, step.location));
  }
  result.emplace_back(function, site);
  return result;
}

std::string x1_analysist::cached_reason(
  const std::vector<std::pair<irep_idt, std::optional<targett>>> &levels)
{
  for(const auto &level : levels)
  {
    if(!level.second.has_value())
      continue;
    // a lazy static: the call is between the entry into a region that
    // runs once and its exit
    {
      const goto_programt &body = body_of(level.first)->body;
      auto reachable = [&body](targett from, auto &&pred)
      {
        perf_target_sett seen;
        std::vector<targett> work{from};
        while(!work.empty())
        {
          const targett t = work.back();
          work.pop_back();
          if(t == body.instructions.end() || !seen.insert(t).second)
            continue;
          if(t != from && pred(t))
            return true;
          for(const auto &next : body.get_successors(t))
            work.push_back(next);
        }
        return false;
      };
      auto is_region = [](int kind)
      {
        return [kind](targett t)
        {
          return t->is_function_call() &&
                 t->call_function().id() == ID_symbol &&
                 once_region_call(
                   to_symbol_expr(t->call_function()).get_identifier()) == kind;
        };
      };
      bool enters = false;
      for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
      {
        if(
          is_region(1)(t) &&
          reachable(t, [&](targett u) { return u == *level.second; }))
        {
          enters = true;
          break;
        }
      }
      if(enters && reachable(*level.second, is_region(2)))
      {
        return perf_aspace_display_name(level.first) + " makes the call at " +
               perf_aspace_location_text((*level.second)->source_location()) +
               " once per process (a lazy static)";
      }
    }
    const cache_testst &c = cache_tests(level.first);
    if(c.tests.empty() || c.hit.count(*level.second) != 0)
      continue;
    // only the tests that the call or code after it fills cache its
    // result (not a test of a request attribute that the function looks
    // up before its loop)
    const goto_programt &body = body_of(level.first)->body;
    perf_target_sett after;
    std::vector<targett> work{*level.second};
    while(!work.empty())
    {
      const targett t = work.back();
      work.pop_back();
      if(t == body.instructions.end() || !after.insert(t).second)
        continue;
      for(const auto &next : body.get_successors(t))
        work.push_back(next);
    }
    std::vector<perf_cache_testt> filled;
    for(const auto &test : c.tests)
    {
      if(after.count(test.fill) != 0)
        filled.push_back(test);
    }
    if(filled.empty())
      continue;
    const perf_target_sett hit =
      perf_hit_path(body, nullptr, body.instructions.begin(), filled);
    if(hit.count(*level.second) != 0)
      continue;
    return perf_aspace_display_name(level.first) + " makes the call at " +
           perf_aspace_location_text((*level.second)->source_location()) +
           " only on a cache miss: " +
           perf_cache_test_text(filled.front(), ns, level.first);
  }
  return {};
}

std::string x1_analysist::cold_reason(
  const std::vector<std::pair<irep_idt, std::optional<targett>>> &levels)
{
  for(const auto &level : levels)
  {
    if(!level.second.has_value())
      continue;
    if(cold(level.first).count(*level.second) != 0)
    {
      return perf_aspace_display_name(level.first) + " makes the call at " +
             perf_aspace_location_text((*level.second)->source_location()) +
             " on a path that ends the process";
    }
  }
  return {};
}

std::string
x1_analysist::environment_guard(const irep_idt &function, targett call)
{
  const auto id = std::make_pair(function, call->location_number);
  const auto known = environment_cache.find(id);
  if(known != environment_cache.end())
    return known->second;
  std::string &result = environment_cache[id];
  const goto_functiont *f = body_of(function);
  if(f == nullptr || f->body.instructions.size() > 20000)
    return result;
  const goto_programt &body = f->body;
  const auto &d = defs(function);
  // the local variables that hold the result of getenv (also through a
  // copy), with the name of the variable
  auto getenv_call = [](const irep_idt &callee)
  {
    const std::string n = perf_aspace_display_name(callee);
    return n == "getenv" || n == "secure_getenv" || n == "__secure_getenv" ||
           n == "g_getenv";
  };
  std::map<irep_idt, std::string> results;
  for(const auto &entry : d)
  {
    std::string name;
    bool all = !entry.second.empty();
    for(const auto &def : entry.second)
    {
      const deft *call_def = &def;
      if(!def.call && def.sources.size() == 1)
      {
        // (a copy of another local that holds a call's result)
        const exprt &rhs = skip_typecast(def.sources.front());
        const auto other = rhs.id() == ID_symbol
                             ? d.find(to_symbol_expr(rhs).identifier())
                             : d.end();
        call_def = other != d.end() && other->second.size() == 1
                     ? &other->second.front()
                     : nullptr;
      }
      if(
        call_def == nullptr || !call_def->result ||
        !getenv_call(call_def->callee))
      {
        all = false;
        break;
      }
      if(!call_def->sources.empty())
      {
        if(const auto literal = perf_string_literal(call_def->sources.front()))
          name = *literal;
      }
    }
    const symbolt *symbol = goto_model.symbol_table.lookup(entry.first);
    if(
      all && symbol != nullptr && !symbol->is_static_lifetime &&
      symbol->type.id() == ID_pointer)
    {
      results.emplace(entry.first, name);
    }
  }
  if(results.empty())
    return result;
  // the edges on which a tested result is NULL or empty: \p c with the
  // truth value \p truth implies that the result of getenv in `results`
  // is NULL or empty (`!dir`, `dir == 0 || *dir == 0`)
  std::string variable;
  std::function<bool(const exprt &, bool)> implies_failure =
    [&](const exprt &c, bool truth) -> bool
  {
    const exprt &e = skip_typecast(c);
    if(e.id() == ID_not)
      return implies_failure(to_not_expr(e).op(), !truth);
    if(e.id() == ID_or || e.id() == ID_and)
    {
      // (an `or` that holds, or an `and` that does not, needs every operand
      // to imply the failure)
      const bool every = (e.id() == ID_or) == truth;
      bool all = !e.operands().empty(), any = false;
      for(const auto &op : e.operands())
      {
        const bool f = implies_failure(op, truth);
        all &= f;
        any |= f;
      }
      return every ? all : any;
    }
    if(
      (e.id() != ID_equal && e.id() != ID_notequal) || e.operands().size() != 2)
    {
      return false;
    }
    const exprt &a = skip_typecast(e.operands()[0]);
    const exprt &b = skip_typecast(e.operands()[1]);
    auto is_zero = [](const exprt &x)
    { return x.is_constant() && (x.is_zero() || x.get(ID_value) == ID_NULL); };
    const exprt *v = is_zero(b) ? &a : is_zero(a) ? &b : nullptr;
    if(v == nullptr)
      return false;
    // `v == NULL`, or `*v == 0` (an empty value)
    const exprt *tested = v;
    if(v->id() == ID_dereference)
      tested = &skip_typecast(to_dereference_expr(*v).pointer());
    else if(v->id() == ID_index)
      tested = &skip_typecast(to_index_expr(*v).array());
    if(tested->id() != ID_symbol)
      return false;
    const auto r = results.find(to_symbol_expr(*tested).identifier());
    if(r == results.end())
      return false;
    if((e.id() == ID_equal) != truth)
      return false;
    variable = r->second;
    return true;
  };
  std::map<
    targett,
    std::set<targett, goto_programt::target_less_than>,
    goto_programt::target_less_than>
    cuts;
  for(auto g = body.instructions.begin(); g != body.instructions.end(); ++g)
  {
    if(!g->is_goto() || g->condition().is_true() || g->targets.size() != 1)
      continue;
    if(implies_failure(g->condition(), true))
      cuts[g].insert(g->get_target());
    if(implies_failure(g->condition(), false))
      cuts[g].insert(std::next(g));
  }
  if(cuts.empty())
    return result;
  perf_target_sett seen;
  std::vector<targett> work{body.instructions.begin()};
  while(!work.empty())
  {
    const targett t = work.back();
    work.pop_back();
    if(t == body.instructions.end() || !seen.insert(t).second)
      continue;
    const auto cut = cuts.find(t);
    for(const auto &next : body.get_successors(t))
    {
      if(cut != cuts.end() && cut->second.count(next) != 0)
        continue;
      work.push_back(next);
    }
  }
  if(seen.count(call) == 0)
  {
    result = "getenv(" +
             (variable.empty() ? std::string{"..."} : "\"" + variable + "\"") +
             ") returned NULL or an empty string";
  }
  return result;
}

std::string x1_analysist::environment_reason(
  const std::vector<std::pair<irep_idt, std::optional<targett>>> &levels)
{
  for(const auto &level : levels)
  {
    if(!level.second.has_value())
      continue;
    const std::string g = environment_guard(level.first, *level.second);
    if(!g.empty())
    {
      return perf_aspace_display_name(level.first) + " makes the call at " +
             perf_aspace_location_text((*level.second)->source_location()) +
             " only when " + g + " (a fallback)";
    }
  }
  return {};
}

std::string x1_analysist::retried_reason(
  const std::vector<std::pair<irep_idt, std::optional<targett>>> &levels)
{
  for(const auto &level : levels)
  {
    if(!level.second.has_value())
      continue;
    const status_guardt &g = status_guard(level.first, *level.second);
    if(!g.guard.has_value())
      continue;
    std::string result =
      perf_aspace_display_name(level.first) + " makes the call at " +
      perf_aspace_location_text((*level.second)->source_location()) +
      " only when " + g.text +
      " and it recovers before repeating the "
      "request";
    for(const auto &header : loops_of(level.first, *level.second))
    {
      if(loops(level.first).loop_map.at(header).contains(*g.guard))
      {
        result += ", in its retry loop at " +
                  perf_aspace_location_text(loop_location(level.first, header));
        break;
      }
    }
    return result;
  }
  return {};
}

tript x1_analysist::trip_count(const irep_idt &function, targett header)
{
  const auto id = std::make_pair(function, header->location_number);
  const auto known = trip_cache.find(id);
  if(known != trip_cache.end())
    return known->second;
  tript result;
  const goto_functiont *body = body_of(function);
  if(gating == nullptr || body == nullptr || !perf_analysed(*body))
  {
    result.text = "not computed";
    return trip_cache[id] = result;
  }
  auto &context = contexts[function];
  if(context == nullptr)
  {
    context = std::make_unique<function_contextt>(
      function, *body, ns, no_summaries, no_type_facts);
    context->function_pointers = &function_pointers;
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
  finding.finding_class = "X1";
  finding.work.kind = perf_workt::kindt::ITERATIONS;
  gating->gate(*context, l, {}, finding);
  if(finding.size.has_value())
  {
    result.category = finding.size->category;
    result.text = finding.size->trip_count;
    const std::string &reason = finding.size->reason;
    if(!reason.empty() && reason.find(result.text) == std::string::npos)
      result.text += " (" + reason + ")";
  }
  return trip_cache[id] = result;
}

bool x1_analysist::constant_bound(const irep_idt &function, targett header)
{
  const auto &loop = loops(function).loop_map.at(header);
  std::map<irep_idt, std::vector<deft>> in_loop;
  for(const auto &t : loop)
    add_defs(t, in_loop);
  auto counter = [&](const exprt &e)
  {
    const exprt &v = skip_typecast(e);
    if(v.id() != ID_symbol)
      return false;
    const auto d = in_loop.find(to_symbol_expr(v).get_identifier());
    if(d == in_loop.end())
      return false;
    for(const auto &def : d->second)
    {
      if(def.call || def.sources.empty())
        return false;
      const exprt &rhs = skip_typecast(def.sources.front());
      if(
        (rhs.id() != ID_plus && rhs.id() != ID_minus) ||
        rhs.operands().size() != 2 || skip_typecast(rhs.operands()[0]) != v ||
        !skip_typecast(rhs.operands()[1]).is_constant())
      {
        return false;
      }
    }
    return true;
  };
  auto constant = [&](const exprt &e)
  {
    perf_x1_keyt key;
    roots(function, e, key);
    for(const auto &l : key.locals)
    {
      if(in_loop.count(l) != 0)
        return false;
    }
    key = resolve(function, key);
    if(!key.parameters.empty() || key.input || key.unknown)
      return false;
    for(const auto &g : key.globals)
    {
      if(runtime_written.count(g) != 0)
        return false;
    }
    return true;
  };
  for(const auto &t : loop)
  {
    if(!t->is_goto() || t->condition().is_true())
      continue;
    bool exits = false;
    for(const auto &target : t->targets)
      exits |= !loop.contains(target) || target == header;
    if(!exits)
      continue;
    exprt c = t->condition();
    if(c.id() == ID_not)
      c = to_not_expr(c).op();
    if(
      (c.id() == ID_lt || c.id() == ID_le || c.id() == ID_gt ||
       c.id() == ID_ge || c.id() == ID_notequal || c.id() == ID_equal) &&
      c.operands().size() == 2)
    {
      const exprt &a = c.operands()[0];
      const exprt &b = c.operands()[1];
      if((counter(a) && constant(b)) || (counter(b) && constant(a)))
        return true;
    }
  }
  return false;
}

/// \return the path from the evidence's function down to the primitive:
///   the chain of \p op, as seen in the evidence's function
std::string path_text(const perf_x1_opt &op)
{
  const std::vector<perf_aspace_stept> &steps = op.chain;
  if(steps.empty())
    return {};
  std::string result = perf_aspace_display_name(steps.front().function);
  for(const auto &s : steps)
  {
    result += " -> " + perf_aspace_display_name(s.callee) + " (" + s.location +
              (s.through_pointer ? ", through a function pointer" : "") + ")";
  }
  return result;
}

/// One operation at one evidence site.
struct entryt
{
  perf_x1_opt op;
  evidencet evidence;
  irep_idt start;
  std::string setup, cached, cold, retry;
  /// The operation is made only when a request is retried after a failed
  /// status.
  std::string retried;
  /// The operation starts a process whose result is not cacheable (class
  /// X1p).
  std::string uncacheable;
  /// The operation is made only when an environment variable is not set.
  std::string environment;
  /// Other evidence beyond the sites at which the operation is reported.
  std::vector<std::string> others;
  tript trip;
  bool init = false;
  bool dlclose = true;
  double rank = 0;
  perf_size_categoryt category = perf_size_categoryt::UNKNOWN;
  std::string reason;
};
} // namespace

void x1_analysist::findings(
  const std::optional<std::set<irep_idt>> &exported,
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
  std::size_t operations = 0, without_evidence = 0;
  // the groups: class, evidence function, site
  std::map<std::string, std::vector<entryt>> groups;
  std::vector<std::string> order;
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!f.second.body_available())
      continue;
    if(is_primitive_name(perf_aspace_display_name(f.first)))
      continue;
    for(const auto &own : own_ops(f.first))
    {
      ++operations;
      const perf_x1_opt &op = own.first;
      const targett site = own.second;
      std::vector<evidencet> evidence = frequency(f.first, site, op, exported);
      // path operations need a constant path at the evidence; in a
      // program, evidence must be reachable from main
      const bool path_op = op.family == perf_x1_familyt::PATH;
      const bool unused = !library && reachable.count(f.first) == 0;
      evidence.erase(
        std::remove_if(
          evidence.begin(),
          evidence.end(),
          [&](const evidencet &e)
          {
            return (path_op && e.key_class != key_classt::CONSTANT) ||
                   (!library && reachable.count(e.function) == 0);
          }),
        evidence.end());
      if(evidence.empty())
      {
        ++without_evidence;
        if(op.tier != perf_x1_tiert::C && !path_op)
        {
          perf_findingt record;
          record.finding_class = "X1";
          record.function = perf_aspace_display_name(f.first);
          record.site_location = site->source_location();
          record.callee = perf_aspace_display_name(op.chain.front().callee);
          record.operation = call_text(f.first, site);
          record.reason = unused ? "not reachable from main"
                          : init_only.count(f.first) != 0
                            ? "only called during initialisation or from "
                              "main outside its loops"
                            : "no per-item evidence within " +
                                std::to_string(max_depth) +
                                " calls (no loop that is not a retry loop, "
                                "callback that is not a command or option "
                                "handler, or exported function)";
          dropped.push_back(std::move(record));
        }
        continue;
      }
      // the best evidence first: a key that does not change, then the kind,
      // the key class and the depth
      // (the nearest loop is where the operation repeats most often)
      std::stable_sort(
        evidence.begin(),
        evidence.end(),
        [](const evidencet &a, const evidencet &b)
        {
          const bool ga = key_score(a.key_class) > 0;
          const bool gb = key_score(b.key_class) > 0;
          if(ga != gb)
            return ga;
          if(a.depth != b.depth)
            return a.depth < b.depth;
          if(kind_score(a.kind) != kind_score(b.kind))
            return kind_score(a.kind) > kind_score(b.kind);
          return key_score(a.key_class) > key_score(b.key_class);
        });
      // evidence at which the key changes is not reported if its path
      // passes through evidence at which it does not (an event loop above
      // the per-item loop); without such evidence only the nearest is
      if(key_score(evidence.front().key_class) > 0)
      {
        std::vector<const evidencet *> good;
        for(const auto &e : evidence)
        {
          if(key_score(e.key_class) > 0)
            good.push_back(&e);
        }
        std::vector<evidencet> kept;
        for(const auto &e : evidence)
        {
          bool through_good = false;
          if(key_score(e.key_class) == 0)
          {
            for(const auto *g : good)
            {
              const std::string location =
                perf_aspace_location_text(g->site->source_location());
              for(const auto &step : e.op.chain)
              {
                through_good |=
                  step.function == g->function && step.location == location;
              }
            }
          }
          if(!through_good)
            kept.push_back(e);
        }
        evidence = std::move(kept);
      }
      else
        evidence.resize(1);
      std::set<std::string> sites_taken;
      // the functions and call locations of the sites taken
      std::set<std::pair<irep_idt, std::string>> taken_calls;
      std::vector<std::string> others;
      std::vector<std::pair<std::string, entryt>> picked;
      for(const auto &e : evidence)
      {
        const std::string location =
          perf_aspace_location_text(e.site->source_location());
        const std::string where = id2string(e.function) + " " + location + " " +
                                  std::to_string(e.site->location_number);
        if(sites_taken.count(where) != 0)
          continue;
        // beyond the first sites, a loop around one of them (the job loop
        // around a helper's loop over groups) is also reported
        bool around = false;
        for(const auto &step : e.op.chain)
          around |= taken_calls.count({step.function, step.location}) != 0;
        if(
          sites_taken.size() >= 2 * max_sites ||
          (sites_taken.size() >= max_sites &&
           !(around && key_score(e.key_class) > 0)))
        {
          if(others.size() < 5)
            others.push_back(e.text);
          continue;
        }
        sites_taken.insert(where);
        taken_calls.insert({e.function, location});
        entryt entry;
        entry.op = e.op;
        entry.evidence = e;
        entry.start = f.first;
        const auto path_levels = levels(e, f.first, site);
        entry.cached = cached_reason(path_levels);
        entry.cold = cold_reason(path_levels);
        entry.retried = retried_reason(path_levels);
        entry.environment = environment_reason(path_levels);
        entry.init = init_only.count(e.function) != 0;
        if(!e.retry.empty())
          entry.retry = e.retry.front();
        // set-up: a function on the path sets an object up or reads the
        // configuration
        std::vector<irep_idt> on_path{e.function};
        for(const auto &step : e.path)
          on_path.push_back(step.callee);
        for(const auto &step : op.chain)
        {
          if(body_of(step.function) != nullptr)
            on_path.push_back(step.function);
        }
        for(const auto &g : on_path)
        {
          if(perf_aspace_is_setup_name(g) || is_config_name(g))
          {
            entry.setup = "on the path through " + perf_aspace_display_name(g) +
                          ", which sets an object up or reads the "
                          "configuration";
            break;
          }
        }
        if(op.family == perf_x1_familyt::DLOPEN)
        {
          entry.dlclose = false;
          for(const auto &g : on_path)
          {
            const auto s = call_sites.find(g);
            if(s == call_sites.end())
              continue;
            for(const auto &c : s->second)
              entry.dlclose |= is_dlclose(c.callee);
          }
        }
        if(
          e.header.has_value() && (e.kind == evidence_kindt::LOOP ||
                                   e.kind == evidence_kindt::EVENT_LOOP))
        {
          entry.trip = trip_count(e.function, *e.header);
          // (the gating takes bounds of unknown provenance, the results of
          // library calls, for small; per-item costs of microseconds need
          // a constant bound)
          if(
            entry.trip.category == perf_size_categoryt::SMALL &&
            !constant_bound(e.function, *e.header))
          {
            entry.trip.category = perf_size_categoryt::UNKNOWN;
            entry.trip.text += "; the bound is not a constant";
          }
        }
        // a process whose command is not a query of fixed facts: its
        // result may depend on state that the loop changes (a file it
        // writes), so it is not cacheable (class X1p)
        bool uncacheable = op.family == perf_x1_familyt::PROCESS;
        if(uncacheable && !e.op.key.literals.empty())
        {
          uncacheable = !std::all_of(
            e.op.key.literals.begin(),
            e.op.key.literals.end(),
            is_query_command);
        }
        if(uncacheable)
        {
          entry.uncacheable =
            "a process per " +
            std::string{
              e.kind == evidence_kindt::LOOP ||
                  e.kind == evidence_kindt::EVENT_LOOP
                ? "iteration"
                : "call"} +
            " whose command (" +
            (e.op.key.literals.empty()
               ? std::string{"not a literal"}
               : "\"" + *e.op.key.literals.begin() + "\"") +
            ") is not a query of fixed facts: its result may depend on "
            "state that the program changes (files it writes), so a cache "
            "or a hoist would change the behaviour; running the command "
            "once for all items or a library call would remove the cost";
        }
        const std::string key =
          std::string{
            op.family == perf_x1_familyt::PATH ||
                op.family == perf_x1_familyt::SYSTEM_INFO
              ? "X1b"
            : uncacheable ? "X1p"
                          : "X1"} +
          " " + where;
        picked.emplace_back(key, std::move(entry));
      }
      for(auto &p : picked)
      {
        p.second.others = others;
        auto &group = groups[p.first];
        if(group.empty())
          order.push_back(p.first);
        group.push_back(std::move(p.second));
      }
    }
  }
  // the findings, one per group
  struct rankedt
  {
    double rank;
    perf_findingt record;
  };
  std::vector<rankedt> ranked;
  std::size_t x1b = 0, x1p = 0;
  for(const auto &key : order)
  {
    auto &group = groups.at(key);
    const bool is_x1b = key.compare(0, 4, "X1b ") == 0;
    const bool is_x1p = key.compare(0, 4, "X1p ") == 0;
    // X1b: the system calls on constant paths per call add up. The
    // operations are counted per callee of the call at the site: the
    // candidates of a call through a function pointer are alternatives
    // (cupsd's select loop calls one read callback per descriptor), so their
    // operations do not add up
    auto first_callee = [](const entryt &entry)
    {
      const evidencet &e = entry.evidence;
      return e.path.empty() ? entry.op.chain.front().callee
                            : e.path.front().callee;
    };
    std::map<irep_idt, std::set<std::string>> distinct;
    std::map<irep_idt, std::set<std::string>> expensive_ops;
    for(const auto &entry : group)
    {
      const std::string id =
        id2string(entry.op.primitive) + " " + entry.op.chain.back().location;
      distinct[first_callee(entry)].insert(id);
      if(entry.op.tier != perf_x1_tiert::C)
        expensive_ops[first_callee(entry)].insert(id);
    }
    for(auto &entry : group)
    {
      const irep_idt callee = first_callee(entry);
      const std::size_t expensive =
        std::max<std::size_t>(expensive_ops[callee].size(), 1);
      perf_x1_tiert tier = entry.op.tier;
      if(is_x1b && entry.op.family == perf_x1_familyt::PATH)
      {
        tier =
          distinct[callee].size() >= 3 ? perf_x1_tiert::B : perf_x1_tiert::C;
      }
      if(!entry.dlclose)
        tier = perf_x1_tiert::C;
      const evidencet &e = entry.evidence;
      const int trip = entry.trip.category == perf_size_categoryt::LARGE   ? 2
                       : entry.trip.category == perf_size_categoryt::SMALL ? 0
                                                                           : 1;
      // (more expensive operations per iteration rank higher)
      const int more =
        static_cast<int>(std::min<std::size_t>(expensive, 4)) - 1;
      double rank = static_cast<int>(tier) * 1000 + kind_score(e.kind) * 100 +
                    key_score(e.key_class) * 10 + trip * 3 + more;
      for(const std::string *factor :
          {&entry.setup,
           &entry.cached,
           &entry.cold,
           &entry.retried,
           &entry.environment,
           &entry.uncacheable})
      {
        if(!factor->empty())
          rank *= 0.3;
      }
      entry.rank = rank;
      if(tier == perf_x1_tiert::C)
      {
        entry.category = perf_size_categoryt::SMALL;
        entry.reason = !entry.dlclose
                         ? "no dlclose on the path: a repeated dlopen of a "
                           "loaded library only takes a reference"
                         : "a cheap operation (tier C, below 1 us)";
      }
      else if(entry.init)
      {
        entry.category = perf_size_categoryt::SMALL;
        entry.reason = "the loop runs during initialisation";
      }
      else if(!entry.cached.empty())
      {
        entry.category = perf_size_categoryt::SMALL;
        entry.reason = "the caller caches: " + entry.cached;
      }
      else if(!entry.cold.empty())
      {
        entry.category = perf_size_categoryt::SMALL;
        entry.reason = "an error path: " + entry.cold;
      }
      else if(!entry.retried.empty())
      {
        entry.category = perf_size_categoryt::SMALL;
        entry.reason = "only when a request is retried: " + entry.retried;
      }
      else if(!entry.environment.empty())
      {
        entry.category = perf_size_categoryt::SMALL;
        entry.reason =
          "only when the environment lacks a variable: " + entry.environment;
      }
      else if(!entry.uncacheable.empty())
      {
        entry.category = perf_size_categoryt::SMALL;
        entry.reason = "not cacheable: " + entry.uncacheable;
      }
      else if(entry.trip.category == perf_size_categoryt::SMALL)
      {
        entry.category = perf_size_categoryt::SMALL;
        entry.reason =
          "the loop runs a small number of times: " + entry.trip.text;
      }
      else if(
        (e.key_class == key_classt::CONSTANT ||
         e.key_class == key_classt::INVARIANT ||
         (e.key_class == key_classt::CLIENT && !e.clients.empty())) &&
        e.kind != evidence_kindt::EXPORTED && entry.setup.empty())
      {
        entry.category = perf_size_categoryt::LARGE;
      }
      else
      {
        entry.category = perf_size_categoryt::UNKNOWN;
        entry.reason =
          !entry.setup.empty() ? "set-up: " + entry.setup
          : e.kind == evidence_kindt::EXPORTED
            ? "per call of an exported function; no client is known to "
              "call it in a loop"
            : "the key " + as_string(e.key_class) +
                ": one operation per distinct key";
      }
    }
    std::stable_sort(
      group.begin(),
      group.end(),
      [](const entryt &a, const entryt &b)
      {
        if(a.category != b.category)
          return a.category == perf_size_categoryt::LARGE ||
                 (a.category == perf_size_categoryt::UNKNOWN &&
                  b.category == perf_size_categoryt::SMALL);
        return a.rank > b.rank;
      });
    const entryt &main = group.front();
    const evidencet &e = main.evidence;
    perf_findingt record;
    record.finding_class = is_x1b ? "X1b" : is_x1p ? "X1p" : "X1";
    x1b += is_x1b;
    x1p += is_x1p;
    record.function = perf_aspace_display_name(e.function);
    record.site_location = e.site->source_location();
    record.loop_location = e.location;
    record.callee = perf_aspace_display_name(
      e.path.empty() ? main.op.chain.front().callee : e.path.front().callee);
    record.operation = call_text(e.function, e.site);
    record.evidence =
      e.kind == evidence_kindt::LOOP || e.kind == evidence_kindt::EVENT_LOOP
        ? perf_evidencet::PROVEN
        : perf_evidencet::ASSUMED;
    std::string list;
    std::set<std::string> listed;
    for(const auto &entry : group)
    {
      const std::string item = id2string(entry.op.primitive) + " (" +
                               as_string(entry.op.family) + ", key " +
                               as_string(entry.evidence.key_class) + ")";
      if(!listed.insert(item).second)
        continue;
      if(listed.size() > 6)
      {
        list += ", ...";
        break;
      }
      list += (list.empty() ? "" : ", ") + item;
    }
    const std::string per =
      e.kind == evidence_kindt::LOOP || e.kind == evidence_kindt::EVENT_LOOP
        ? "per iteration"
        : "per call";
    record.size_expression = per + ": " + e.text + ": " + list;
    record.notes.push_back("frequency: " + as_string(e.kind) + ": " + e.text);
    if(!e.clients.empty())
    {
      std::string text = std::to_string(e.clients.size()) +
                         " client packages call " + e.client_via +
                         " in a loop (";
      std::size_t shown = 0;
      for(const auto &c : e.clients)
      {
        if(shown++ == 5)
        {
          text += ", ...";
          break;
        }
        text += (shown == 1 ? "" : ", ") + c;
      }
      record.notes.push_back("clients: " + text + ")");
    }
    std::size_t shown = 0;
    std::set<std::string> nss;
    for(const auto &entry : group)
    {
      if(shown++ == 8)
      {
        record.notes.push_back(
          "operation: " + std::to_string(group.size() - 8) + " more");
        break;
      }
      const x1_primitivet *p = x1_primitive_of(id2string(entry.op.primitive));
      std::string op_text =
        "operation: " + id2string(entry.op.primitive) + "(" +
        entry.op.key.text + ") in " +
        perf_aspace_display_name(entry.op.chain.back().function) + " (" +
        entry.op.chain.back().location + "), " + as_string(entry.op.family) +
        ", tier " + as_string(entry.op.tier) + ": " +
        (p != nullptr ? p->cost : "");
      record.notes.push_back(op_text);
      record.notes.push_back(
        "key: " + entry.evidence.key_text + " (`" + entry.op.key.text +
        "` in " + perf_aspace_display_name(entry.op.chain.back().function) +
        ")");
      record.notes.push_back("path: " + path_text(entry.op));
      for(const auto &n : entry.op.notes)
        record.notes.push_back("argument: " + n);
      if(
        entry.op.family == perf_x1_familyt::NSS ||
        entry.op.family == perf_x1_familyt::RESOLVER)
      {
        nss.insert(as_string(entry.op.family));
      }
    }
    if(!nss.empty())
    {
      record.notes.push_back(
        "configuration: the cost depends on /etc/nsswitch.conf (passwd, "
        "group, hosts: files, systemd, sss, ldap, dns) and on caches (nscd, "
        "sssd, systemd-resolved)");
    }
    for(const std::string *s :
        {&main.setup,
         &main.cached,
         &main.cold,
         &main.retried,
         &main.environment,
         &main.uncacheable})
    {
      if(!s->empty())
      {
        record.notes.push_back(
          std::string{
            s == &main.setup         ? "set-up: "
            : s == &main.cached      ? "cache: "
            : s == &main.cold        ? "error path: "
            : s == &main.retried     ? "retry: "
            : s == &main.environment ? "environment: "
                                     : "not cacheable: "} +
          *s);
      }
    }
    if(!main.retry.empty())
      record.notes.push_back("not evidence: " + main.retry);
    for(const auto &o : main.others)
      record.notes.push_back("other frequency evidence: " + o);
    if(!main.trip.text.empty())
      record.notes.push_back("trip count: " + main.trip.text);
    std::vector<std::string> factors;
    if(!main.setup.empty())
      factors.push_back("set-up x0.3");
    if(!main.cached.empty())
      factors.push_back("cache x0.3");
    if(!main.cold.empty())
      factors.push_back("error path x0.3");
    if(!main.retried.empty())
      factors.push_back("retry x0.3");
    if(!main.environment.empty())
      factors.push_back("environment x0.3");
    if(!main.uncacheable.empty())
      factors.push_back("not cacheable x0.3");
    std::string rank_text =
      "rank: " + std::to_string(static_cast<long long>(main.rank));
    for(std::size_t i = 0; i < factors.size(); ++i)
      rank_text += (i == 0 ? " (" : ", ") + factors[i];
    record.notes.push_back(rank_text + (factors.empty() ? "" : ")"));
    perf_size_gatet gate;
    gate.category = main.category;
    gate.reason = main.reason;
    gate.trip_count =
      e.kind == evidence_kindt::LOOP || e.kind == evidence_kindt::EVENT_LOOP
        ? (main.trip.text.empty() ? std::string{"unknown"} : main.trip.text)
        : "per call: " + e.text;
    gate.work =
      id2string(main.op.primitive) + ", tier " + as_string(main.op.tier);
    gate.saving = "one " + id2string(main.op.primitive) + " " + per +
                  " -> one per distinct key (hoist, or cache by key)";
    record.size = gate;
    record.fix =
      is_x1p ? "run the command once for all items, or replace it by a "
               "library call"
      : e.key_class == key_classt::VARIANT
        ? "memoise the results by key, if the keys repeat"
        : "do the operation once before the loop or cache its result (per "
          "request or per process)";
    record.score = main.rank;
    ranked.push_back({main.rank, std::move(record)});
  }
  std::stable_sort(
    ranked.begin(),
    ranked.end(),
    [](const rankedt &a, const rankedt &b) { return a.rank > b.rank; });
  for(auto &r : ranked)
    findings_out.push_back(std::move(r.record));
  log.status() << "perf-findings: library operations: " << operations
               << " operations, " << operations - without_evidence
               << " per item or request, " << ranked.size() - x1b
               << " X1 findings"
               << (x1p == 0 ? std::string{}
                            : " (" + std::to_string(x1p) + " of them X1p)")
               << ", " << x1b << " X1b findings" << messaget::eom;
}

void perf_library_ops_summaries(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const perf_function_pointerst &function_pointers,
  const perf_summary_databaset &database,
  std::map<irep_idt, function_summaryt> &summaries)
{
  x1_analysist analysis{goto_model, ns, function_pointers, database};
  for(const auto &f : goto_model.goto_functions.function_map)
  {
    if(!f.second.body_available())
      continue;
    const auto entry = summaries.find(f.first);
    if(entry == summaries.end() || !entry->second.from_model())
      continue;
    entry->second.library_ops = analysis.ops(f.first);
  }
}

void perf_library_ops_findings(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const perf_function_pointerst &function_pointers,
  const perf_summary_databaset &database,
  const std::optional<std::set<irep_idt>> &exported,
  const std::string &client_loops_file,
  std::vector<perf_findingt> &findings,
  std::vector<perf_findingt> &dropped,
  messaget &log)
{
  x1_analysist analysis{goto_model, ns, function_pointers, database};
  if(!client_loops_file.empty())
    analysis.read_client_loops(client_loops_file, log);
  analysis.findings(exported, findings, dropped, log);
}
