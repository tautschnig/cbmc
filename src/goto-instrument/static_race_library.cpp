/*******************************************************************\

Module: The C library functions that the static data-race analysis knows

Author: Kiro

\*******************************************************************/

/// \file
/// The table of C library and POSIX functions of the static data-race
/// analysis (see the header). Policy: a function is listed only if its
/// effects on memory are those of its arguments (and errno), which POSIX
/// requires of thread-safe functions; the functions that POSIX allows to
/// be not thread-safe (XSH 2.9.1: rand, strtok, localtime, getenv, ...)
/// keep hidden state and are not listed, nor are the functions that call
/// the program (qsort, pthread_once, atexit), that change the control flow
/// (longjmp, signal) or that the analysis does not model (C11 threads,
/// thread-specific data, robust and priority mutexes, stacks that the
/// program provides). Streams are left out of the accesses: POSIX requires
/// the stdio functions (other than the *_unlocked ones, which are not
/// listed) to lock them.

#include "static_race_library.h"

#include <string>
#include <unordered_map>

namespace
{
using summaryt = static_race_summaryt;
using argumentt = static_race_argumentt;
using extentt = static_race_extentt;
using contentt = static_race_contentt;

/// Reads the object that argument \p index points to.
argumentt
reads(std::size_t index, extentt extent = extentt::POINTEE, std::size_t n = 0)
{
  argumentt a;
  a.index = index;
  a.read = true;
  a.extent = extent;
  a.size_argument = n;
  return a;
}

/// Writes the object that argument \p index points to, storing \p content.
argumentt writes(
  std::size_t index,
  extentt extent = extentt::POINTEE,
  std::size_t n = 0,
  contentt content = contentt::NONE,
  std::size_t value = 0)
{
  argumentt a;
  a.index = index;
  a.write = true;
  a.extent = extent;
  a.size_argument = n;
  a.content = content;
  a.value_argument = value;
  return a;
}

/// Reads and writes the object that argument \p index points to.
argumentt updates(
  std::size_t index,
  extentt extent = extentt::POINTEE,
  contentt content = contentt::NONE)
{
  argumentt a = writes(index, extent, 0, content);
  a.read = true;
  return a;
}

/// A synchronisation operation's atomic access of its own object.
argumentt atomic_update(std::size_t index)
{
  argumentt a = updates(index);
  a.atomic = true;
  return a;
}

/// A function without effects on memory.
summaryt pure()
{
  summaryt s;
  s.sets_errno = false;
  return s;
}

/// A function with the accesses \p arguments.
summaryt accesses(std::vector<argumentt> arguments)
{
  summaryt s;
  s.arguments = std::move(arguments);
  return s;
}

/// A function that returns a pointer into argument \p index's object.
summaryt returning_argument(std::size_t index, std::vector<argumentt> arguments)
{
  summaryt s = accesses(std::move(arguments));
  s.returns = static_race_returnt::ARGUMENT;
  s.returned_argument = index;
  return s;
}

/// The synchronisation of a lock function with \p operation.
static_race_synct sync_of(lock_operationt operation)
{
  switch(operation)
  {
  case lock_operationt::ACQUIRE:
    return static_race_synct::ACQUIRE;
  case lock_operationt::ACQUIRE_READ:
    return static_race_synct::ACQUIRE_SHARED;
  case lock_operationt::TRY_ACQUIRE:
  case lock_operationt::TRY_ACQUIRE_READ:
    return static_race_synct::TRY_ACQUIRE;
  case lock_operationt::RELEASE:
    return static_race_synct::RELEASE;
  case lock_operationt::WAIT:
    return static_race_synct::WAIT;
  case lock_operationt::NONE:
    return static_race_synct::NONE;
  }
  UNREACHABLE;
}

/// The lock function \p name: its operation and kind as lock_operations.h
/// classifies them (which the thread-modular pass shares), an atomic access
/// of its lock (also by those that may fail), plus \p more accesses.
summaryt lock_function(const irep_idt &name, std::vector<argumentt> more = {})
{
  summaryt s;
  const lock_operationt operation = lock_operation(name);
  s.sync = sync_of(operation);
  s.lock_kind = lock_kind(name);
  s.arguments.push_back(atomic_update(lock_argument(operation)));
  for(auto &a : more)
    s.arguments.push_back(a);
  return s;
}

/// The initialisation of a lock of kind \p kind (a plain write), reading
/// the attributes that argument 1 points to if \p attributes.
summaryt lock_init(lock_kindt kind, bool attributes)
{
  summaryt s = accesses({writes(0)});
  s.sync = static_race_synct::LOCK_INIT;
  s.lock_kind = kind;
  if(attributes)
    s.arguments.push_back(reads(1));
  return s;
}

/// The destruction of a lock of kind \p kind (a plain write).
summaryt lock_destroy(lock_kindt kind)
{
  summaryt s = accesses({writes(0)});
  s.sync = static_race_synct::LOCK_DESTROY;
  s.lock_kind = kind;
  return s;
}

/// A function that synchronises \p sync without memory effects.
summaryt control(static_race_synct sync)
{
  summaryt s;
  s.sync = sync;
  return s;
}

/// printf-like: reads the format (argument \p format) and everything that
/// the variadic arguments point to, plus \p more accesses.
summaryt printf_like(std::size_t format, std::vector<argumentt> more = {})
{
  summaryt s = accesses(std::move(more));
  s.arguments.push_back(reads(format, extentt::OBJECT));
  s.varargs = static_race_varargst::READ;
  s.has_format = true;
  s.format_argument = format;
  return s;
}

/// scanf-like: reads the format and writes the variadic arguments'
/// objects (whatever the format), plus \p more accesses.
summaryt scanf_like(std::size_t format, std::vector<argumentt> more = {})
{
  summaryt s = accesses(std::move(more));
  s.arguments.push_back(reads(format, extentt::OBJECT));
  s.varargs = static_race_varargst::WRITE;
  return s;
}

/// An allocation of argument \p size's value bytes (times \p factor's).
summaryt allocation(std::size_t size, bool has_factor, std::size_t factor)
{
  summaryt s;
  s.sync = static_race_synct::ALLOCATE;
  s.returns = static_race_returnt::FRESH;
  s.size_argument = size;
  s.has_size_factor = has_factor;
  s.size_factor = factor;
  return s;
}

using tablet = std::unordered_map<std::string, summaryt>;

void add_threads(tablet &t)
{
  using st = static_race_synct;
  summaryt create = control(st::CREATE);
  // the handle (written by the creator once the thread may run), the
  // attributes
  create.arguments = {writes(0), reads(1)};
  t["pthread_create"] = create;
  summaryt join = control(st::JOIN);
  join.arguments = {writes(1, extentt::POINTEE, 0, contentt::THREAD_RESULT)};
  t["pthread_join"] = join;
  t["pthread_exit"] = control(st::EXIT_THREAD);
  t["pthread_detach"] = control(st::DETACH);
  t["pthread_self"] = pure();
  t["pthread_equal"] = pure();
  t["sched_yield"] = accesses({});
  t["pthread_yield"] = accesses({});
}

void add_locks(tablet &t)
{
  using lk = lock_kindt;
  // (the timed ones are no lock operations for lock_operations.h: they
  // access their lock atomically, which then protects nothing)
  for(const char *f :
      {"pthread_mutex_lock",
       "pthread_mutex_unlock",
       "pthread_mutex_trylock",
       "pthread_spin_lock",
       "pthread_spin_unlock",
       "pthread_spin_trylock",
       "pthread_rwlock_rdlock",
       "pthread_rwlock_wrlock",
       "pthread_rwlock_unlock",
       "pthread_rwlock_tryrdlock",
       "pthread_rwlock_trywrlock"})
  {
    t[f] = lock_function(f);
  }
  for(const char *f :
      {"pthread_mutex_timedlock",
       "pthread_rwlock_timedrdlock",
       "pthread_rwlock_timedwrlock"})
  {
    t[f] = lock_function(f, {reads(1)});
  }
  t["pthread_mutex_init"] = lock_init(lk::MUTEX, true);
  t["pthread_spin_init"] = lock_init(lk::SPIN, false);
  t["pthread_rwlock_init"] = lock_init(lk::RWLOCK, true);
  t["pthread_mutex_destroy"] = lock_destroy(lk::MUTEX);
  t["pthread_spin_destroy"] = lock_destroy(lk::SPIN);
  t["pthread_rwlock_destroy"] = lock_destroy(lk::RWLOCK);
}

void add_conditions_barriers_semaphores(tablet &t)
{
  // condition variables, barriers, semaphores: atomic accesses, no order
  t["pthread_cond_init"] = accesses({writes(0), reads(1)});
  t["pthread_cond_destroy"] = accesses({writes(0)});
  t["pthread_cond_signal"] = accesses({atomic_update(0)});
  t["pthread_cond_broadcast"] = accesses({atomic_update(0)});
  // (pthread_cond_wait releases its mutex and acquires it again; it also
  // accesses the condition variable atomically)
  t["pthread_cond_wait"] =
    lock_function("pthread_cond_wait", {atomic_update(0)});
  t["pthread_cond_timedwait"] =
    lock_function("pthread_cond_timedwait", {atomic_update(0), reads(2)});
  t["pthread_barrier_init"] = accesses({writes(0), reads(1)});
  t["pthread_barrier_destroy"] = accesses({writes(0)});
  t["pthread_barrier_wait"] = accesses({atomic_update(0)});
  t["sem_init"] = accesses({writes(0)});
  t["sem_destroy"] = accesses({writes(0)});
  t["sem_wait"] = accesses({atomic_update(0)});
  t["sem_trywait"] = accesses({atomic_update(0)});
  t["sem_post"] = accesses({atomic_update(0)});
  t["sem_timedwait"] = accesses({atomic_update(0), reads(1)});
  t["sem_getvalue"] = accesses({atomic_update(0), writes(1)});
}

void add_attributes(tablet &t)
{
  // the attribute objects: initialisation, setters and getters of values
  // that are no pointers
  for(const char *prefix :
      {"pthread_attr_",
       "pthread_mutexattr_",
       "pthread_condattr_",
       "pthread_rwlockattr_",
       "pthread_barrierattr_"})
  {
    const std::string p = prefix;
    t[p + "init"] = accesses({writes(0)});
    t[p + "destroy"] = accesses({writes(0)});
    t[p + "setpshared"] = accesses({updates(0)});
    t[p + "getpshared"] = accesses({reads(0), writes(1)});
  }
  for(const char *field :
      {"stacksize",
       "guardsize",
       "scope",
       "schedpolicy",
       "inheritsched",
       "schedparam"})
  {
    const std::string f = field;
    t["pthread_attr_set" + f] = accesses({updates(0), reads(1)});
    t["pthread_attr_get" + f] = accesses({reads(0), writes(1)});
  }
  // (scalar arguments: reads(1) of a scalar has no targets and is no
  // access)
  t["pthread_attr_getdetachstate"] = accesses({reads(0), writes(1)});
  summaryt detach = accesses({updates(0)});
  detach.sync = static_race_synct::DETACH;
  t["pthread_attr_setdetachstate"] = detach;
  t["pthread_mutexattr_settype"] = accesses({updates(0)});
  t["pthread_mutexattr_gettype"] = accesses({reads(0), writes(1)});
  t["pthread_condattr_setclock"] = accesses({updates(0)});
  t["pthread_condattr_getclock"] = accesses({reads(0), writes(1)});
}

void add_memory(tablet &t)
{
  t["malloc"] = allocation(0, false, 0);
  t["calloc"] = allocation(0, true, 1);
  t["aligned_alloc"] = allocation(1, false, 0);
  summaryt realloc = allocation(1, false, 0);
  realloc.copies_argument = true;
  // (reads the old object and frees it: a write)
  realloc.arguments = {updates(0, extentt::OBJECT)};
  t["realloc"] = realloc;
  t["free"] = accesses({writes(0, extentt::OBJECT)});
  t["posix_memalign"] =
    accesses({writes(0, extentt::POINTEE, 0, contentt::FRESH)});
  summaryt strdup = allocation(0, false, 0);
  strdup.size_argument = 0;
  strdup.arguments = {reads(0, extentt::OBJECT)};
  t["strdup"] = strdup;
  summaryt strndup = allocation(1, false, 0);
  strndup.arguments = {reads(0, extentt::BYTES, 1)};
  t["strndup"] = strndup;
}

void add_strings(tablet &t)
{
  using et = extentt;
  using ct = contentt;
  t["memcpy"] = returning_argument(
    0, {writes(0, et::BYTES, 2, ct::COPY, 1), reads(1, et::BYTES, 2)});
  t["memmove"] = t["memcpy"];
  t["memset"] = returning_argument(0, {writes(0, et::BYTES, 2, ct::FILL, 1)});
  t["memcmp"] = accesses({reads(0, et::BYTES, 2), reads(1, et::BYTES, 2)});
  t["memchr"] = returning_argument(0, {reads(0, et::BYTES, 2)});
  t["strcpy"] = returning_argument(
    0, {writes(0, et::OBJECT, 0, ct::DATA), reads(1, et::OBJECT)});
  t["strncpy"] = returning_argument(
    0, {writes(0, et::BYTES, 2, ct::DATA), reads(1, et::BYTES, 2)});
  t["strcat"] = returning_argument(
    0, {updates(0, et::OBJECT, ct::DATA), reads(1, et::OBJECT)});
  t["strncat"] = returning_argument(
    0, {updates(0, et::OBJECT, ct::DATA), reads(1, et::BYTES, 2)});
  t["strlen"] = accesses({reads(0, et::OBJECT)});
  t["strnlen"] = accesses({reads(0, et::BYTES, 1)});
  for(const char *f : {"strcmp", "strcoll", "strcasecmp", "strspn", "strcspn"})
    t[f] = accesses({reads(0, et::OBJECT), reads(1, et::OBJECT)});
  for(const char *f : {"strncmp", "strncasecmp"})
    t[f] = accesses({reads(0, et::BYTES, 2), reads(1, et::BYTES, 2)});
  for(const char *f : {"strchr", "strrchr"})
    t[f] = returning_argument(0, {reads(0, et::OBJECT)});
  for(const char *f : {"strstr", "strpbrk"})
    t[f] = returning_argument(0, {reads(0, et::OBJECT), reads(1, et::OBJECT)});
}

/// \p s, also reading the C library's global variable \p stream.
summaryt with_stream(summaryt s, const char *stream)
{
  s.reads_globals.push_back(stream);
  return s;
}

void add_stdio(tablet &t)
{
  using et = extentt;
  using ct = contentt;
  // (the functions without a stream argument read the variables stdin,
  // stdout and stderr, which the program may assign)
  t["printf"] = with_stream(printf_like(0), "stdout");
  t["fprintf"] = printf_like(1);
  t["dprintf"] = printf_like(1);
  t["sprintf"] = printf_like(1, {writes(0, et::OBJECT, 0, ct::DATA)});
  t["snprintf"] = printf_like(2, {writes(0, et::BYTES, 1, ct::DATA)});
  t["puts"] = with_stream(accesses({reads(0, et::OBJECT)}), "stdout");
  t["fputs"] = accesses({reads(0, et::OBJECT)});
  t["perror"] = with_stream(accesses({reads(0, et::OBJECT)}), "stderr");
  t["putchar"] = with_stream(accesses({}), "stdout");
  t["getchar"] = with_stream(accesses({}), "stdin");
  for(const char *f : {"fputc", "putc", "fgetc", "getc", "fflush"})
    t[f] = accesses({});
  t["fgets"] = returning_argument(0, {writes(0, et::BYTES, 1, ct::DATA)});
  for(const char *f : {"scanf", "__isoc99_scanf"})
    t[f] = with_stream(scanf_like(0), "stdin");
  for(const char *f : {"fscanf", "__isoc99_fscanf"})
    t[f] = scanf_like(1);
  for(const char *f : {"sscanf", "__isoc99_sscanf"})
    t[f] = scanf_like(1, {reads(0, et::OBJECT)});
}

void add_stdlib(tablet &t)
{
  using st = static_race_synct;
  using et = extentt;
  t["abort"] = control(st::NORETURN);
  t["_Exit"] = control(st::NORETURN);
  t["_exit"] = control(st::NORETURN);
  t["exit"] = control(st::EXIT);
  summaryt assert_fail = control(st::NORETURN);
  assert_fail.arguments = {
    reads(0, et::OBJECT), reads(1, et::OBJECT), reads(3, et::OBJECT)};
  assert_fail.reads_globals.push_back("stderr");
  t["__assert_fail"] = assert_fail;
  for(const char *f : {"abs", "labs", "llabs"})
    t[f] = pure();
  for(const char *f : {"atoi", "atol", "atoll", "atof"})
    t[f] = accesses({reads(0, et::OBJECT)});
  for(const char *f :
      {"strtol",
       "strtoul",
       "strtoll",
       "strtoull",
       "strtod",
       "strtof",
       "strtold"})
  {
    t[f] = accesses(
      {reads(0, et::OBJECT),
       writes(1, et::POINTEE, 0, contentt::POINTER_INTO, 0)});
  }
  t["rand_r"] = accesses({updates(0)});
}

void add_time_and_unistd(tablet &t)
{
  using et = extentt;
  using ct = contentt;
  // (not listed: localtime_r, gmtime_r and mktime, which set the time
  // zone's global variables tzname, timezone and daylight, as tzset does)
  t["time"] = accesses({writes(0)});
  t["nanosleep"] = accesses({reads(0), writes(1)});
  for(const char *f : {"clock", "difftime", "sleep", "usleep", "getpid"})
    t[f] = accesses({});
  t["read"] = accesses({writes(1, et::BYTES, 2, ct::DATA)});
  t["write"] = accesses({reads(1, et::BYTES, 2)});
  t["close"] = accesses({});
}

void add_math(tablet &t)
{
  for(const char *base :
      {"sqrt",  "sin",   "cos",  "tan",      "asin", "acos",  "atan",
       "atan2", "exp",   "exp2", "expm1",    "log",  "log10", "log2",
       "log1p", "pow",   "fabs", "floor",    "ceil", "round", "trunc",
       "fmod",  "fmin",  "fmax", "hypot",    "cbrt", "sinh",  "cosh",
       "tanh",  "ldexp", "rint", "nearbyint"})
  {
    // (they may set errno)
    const std::string b = base;
    for(const std::string &f : {b, b + "f", b + "l"})
    {
      summaryt s;
      t[f] = s;
    }
  }
  for(const char *f : {"frexp", "frexpf", "frexpl", "modf", "modff", "modfl"})
    t[f] = accesses({writes(1)});
}

void add_cprover(tablet &t)
{
  using st = static_race_synct;
  // SV-COMP's functions (__VERIFIER_nondet_* see the lookup); the C front
  // end makes __VERIFIER_atomic_begin/end atomic sections
  t["__VERIFIER_assume"] = pure();
  t["__VERIFIER_error"] = control(st::NORETURN);
  summaryt errno_location = pure();
  errno_location.returns = static_race_returnt::ERRNO;
  t["__errno_location"] = errno_location;
  // fences order nothing that the analysis relies on
  for(const char *f :
      {"__atomic_thread_fence", "__atomic_signal_fence", "__sync_synchronize"})
  {
    t[f] = pure();
  }
  t["__builtin_unreachable"] = control(st::NORETURN);
  t["__builtin_trap"] = control(st::NORETURN);
}

const tablet &table()
{
  static const tablet t = []
  {
    tablet r;
    add_threads(r);
    add_locks(r);
    add_conditions_barriers_semaphores(r);
    add_attributes(r);
    add_memory(r);
    add_strings(r);
    add_stdio(r);
    add_stdlib(r);
    add_time_and_unistd(r);
    add_math(r);
    add_cprover(r);
    return r;
  }();
  return t;
}
} // namespace

const static_race_summaryt *static_race_library_summary(const irep_idt &name)
{
  const std::string &n = id2string(name);
  auto found = table().find(n);
  if(found != table().end())
    return &found->second;
  // SV-COMP's nondeterministic values: no effect, and a pointer result
  // the analysis cannot follow
  if(n.rfind("__VERIFIER_nondet_", 0) == 0)
  {
    static const static_race_summaryt nondet = []
    {
      static_race_summaryt s;
      s.sets_errno = false;
      s.returns = static_race_returnt::UNKNOWN;
      return s;
    }();
    return &nondet;
  }
  return nullptr;
}

std::vector<irep_idt> static_race_library_functions()
{
  std::vector<irep_idt> names;
  for(const auto &entry : table())
    names.push_back(entry.first);
  return names;
}
