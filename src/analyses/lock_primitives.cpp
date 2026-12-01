/*******************************************************************\

Module: Lock primitives

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Lock primitives

#include "lock_primitives.h"

#include <util/invariant.h>

#include <unordered_map>

std::string as_string(lock_operationt operation)
{
  switch(operation)
  {
  case lock_operationt::NONE:
    return "none";
  case lock_operationt::ACQUIRE:
    return "acquire";
  case lock_operationt::ACQUIRE_READ:
    return "acquire-read";
  case lock_operationt::TRY_ACQUIRE:
    return "try-acquire";
  case lock_operationt::TRY_ACQUIRE_READ:
    return "try-acquire-read";
  case lock_operationt::RELEASE:
    return "release";
  case lock_operationt::WAIT:
    return "wait";
  case lock_operationt::HAND_OFF:
    return "hand-off";
  case lock_operationt::WAIT_RELEASE:
    return "wait-release";
  }
  UNREACHABLE;
}

bool is_acquire(lock_operationt operation)
{
  return operation == lock_operationt::ACQUIRE ||
         operation == lock_operationt::ACQUIRE_READ ||
         is_try_acquire(operation);
}

bool is_try_acquire(lock_operationt operation)
{
  return operation == lock_operationt::TRY_ACQUIRE ||
         operation == lock_operationt::TRY_ACQUIRE_READ;
}

bool is_shared_acquire(lock_operationt operation)
{
  return operation == lock_operationt::ACQUIRE_READ ||
         operation == lock_operationt::TRY_ACQUIRE_READ;
}

std::string as_string(lock_kindt kind)
{
  switch(kind)
  {
  case lock_kindt::MUTEX:
    return "mutex";
  case lock_kindt::RWLOCK:
    return "rwlock";
  case lock_kindt::SPINLOCK:
    return "spinlock";
  case lock_kindt::SEMAPHORE:
    return "semaphore";
  case lock_kindt::BIT_LOCK:
    return "bit-lock";
  case lock_kindt::FILE_LOCK:
    return "file-lock";
  case lock_kindt::RCU:
    return "rcu";
  }
  UNREACHABLE;
}

namespace
{
/// Builds the entries of the table.
struct entryt
{
  lock_primitivet primitive;

  entryt(
    lock_operationt operation,
    lock_kindt kind,
    const char *domain,
    std::optional<std::size_t> argument = 0)
  {
    primitive.operation = operation;
    primitive.kind = kind;
    primitive.domain = domain;
    primitive.lock_argument = argument;
    primitive.may_sleep =
      kind != lock_kindt::SPINLOCK && kind != lock_kindt::RCU;
  }

  /// The call returns \p value if it acquired the lock.
  entryt &succeeds_with(const mp_integer &value)
  {
    primitive.success = value;
    return *this;
  }

  entryt &spins()
  {
    primitive.may_sleep = false;
    return *this;
  }

  entryt &without_body()
  {
    primitive.only_without_body = true;
    return *this;
  }
};

using tablet = std::unordered_map<irep_idt, lock_primitivet>;

void add(tablet &table, const char *name, const entryt &entry)
{
  table.emplace(name, entry.primitive);
}

void add_posix(tablet &table)
{
  using opt = lock_operationt;
  using kind = lock_kindt;
  const char *d = "POSIX";
  add(
    table,
    "pthread_mutex_lock",
    entryt{opt::ACQUIRE, kind::MUTEX, d}.succeeds_with(0));
  for(const char *name :
      {"pthread_mutex_trylock",
       "pthread_mutex_timedlock",
       "pthread_mutex_clocklock"})
  {
    add(table, name, entryt{opt::TRY_ACQUIRE, kind::MUTEX, d}.succeeds_with(0));
  }
  add(table, "pthread_mutex_unlock", {opt::RELEASE, kind::MUTEX, d});
  add(
    table,
    "pthread_rwlock_rdlock",
    entryt{opt::ACQUIRE_READ, kind::RWLOCK, d}.succeeds_with(0));
  for(const char *name :
      {"pthread_rwlock_tryrdlock",
       "pthread_rwlock_timedrdlock",
       "pthread_rwlock_clockrdlock"})
  {
    add(
      table,
      name,
      entryt{opt::TRY_ACQUIRE_READ, kind::RWLOCK, d}.succeeds_with(0));
  }
  add(
    table,
    "pthread_rwlock_wrlock",
    entryt{opt::ACQUIRE, kind::RWLOCK, d}.succeeds_with(0));
  for(const char *name :
      {"pthread_rwlock_trywrlock",
       "pthread_rwlock_timedwrlock",
       "pthread_rwlock_clockwrlock"})
  {
    add(
      table, name, entryt{opt::TRY_ACQUIRE, kind::RWLOCK, d}.succeeds_with(0));
  }
  add(table, "pthread_rwlock_unlock", {opt::RELEASE, kind::RWLOCK, d});
  add(
    table,
    "pthread_spin_lock",
    entryt{opt::ACQUIRE, kind::SPINLOCK, d}.succeeds_with(0));
  add(
    table,
    "pthread_spin_trylock",
    entryt{opt::TRY_ACQUIRE, kind::SPINLOCK, d}.succeeds_with(0));
  add(table, "pthread_spin_unlock", {opt::RELEASE, kind::SPINLOCK, d});
  for(const char *name :
      {"pthread_cond_wait", "pthread_cond_timedwait", "pthread_cond_clockwait"})
  {
    add(table, name, {opt::WAIT, kind::MUTEX, d, 1});
  }
  add(table, "sem_wait", entryt{opt::ACQUIRE, kind::SEMAPHORE, d});
  for(const char *name : {"sem_trywait", "sem_timedwait", "sem_clockwait"})
  {
    add(
      table,
      name,
      entryt{opt::TRY_ACQUIRE, kind::SEMAPHORE, d}.succeeds_with(0));
  }
  add(table, "sem_post", {opt::RELEASE, kind::SEMAPHORE, d});
  add(table, "flockfile", {opt::ACQUIRE, kind::FILE_LOCK, d});
  add(
    table,
    "ftrylockfile",
    entryt{opt::TRY_ACQUIRE, kind::FILE_LOCK, d}.succeeds_with(0));
  add(table, "funlockfile", {opt::RELEASE, kind::FILE_LOCK, d});
}

void add_c11(tablet &table)
{
  using opt = lock_operationt;
  using kind = lock_kindt;
  const char *d = "C11";
  // thrd_success is 0 in glibc and musl
  add(table, "mtx_lock", entryt{opt::ACQUIRE, kind::MUTEX, d}.succeeds_with(0));
  add(
    table,
    "mtx_trylock",
    entryt{opt::TRY_ACQUIRE, kind::MUTEX, d}.succeeds_with(0));
  add(
    table,
    "mtx_timedlock",
    entryt{opt::TRY_ACQUIRE, kind::MUTEX, d}.succeeds_with(0));
  add(table, "mtx_unlock", {opt::RELEASE, kind::MUTEX, d});
  add(table, "cnd_wait", {opt::WAIT, kind::MUTEX, d, 1});
  add(table, "cnd_timedwait", {opt::WAIT, kind::MUTEX, d, 1});
}

void add_glib(tablet &table)
{
  using opt = lock_operationt;
  using kind = lock_kindt;
  const char *d = "GLib";
  // the try variants return TRUE if they acquired the lock
  for(const char *prefix : {"g_mutex", "g_rec_mutex", "g_static_mutex"})
  {
    const std::string p{prefix};
    add(table, (p + "_lock").c_str(), {opt::ACQUIRE, kind::MUTEX, d});
    add(
      table,
      (p + "_trylock").c_str(),
      entryt{opt::TRY_ACQUIRE, kind::MUTEX, d}.succeeds_with(1));
    add(table, (p + "_unlock").c_str(), {opt::RELEASE, kind::MUTEX, d});
  }
  add(table, "g_rw_lock_writer_lock", {opt::ACQUIRE, kind::RWLOCK, d});
  add(
    table,
    "g_rw_lock_writer_trylock",
    entryt{opt::TRY_ACQUIRE, kind::RWLOCK, d}.succeeds_with(1));
  add(table, "g_rw_lock_writer_unlock", {opt::RELEASE, kind::RWLOCK, d});
  add(table, "g_rw_lock_reader_lock", {opt::ACQUIRE_READ, kind::RWLOCK, d});
  add(
    table,
    "g_rw_lock_reader_trylock",
    entryt{opt::TRY_ACQUIRE_READ, kind::RWLOCK, d}.succeeds_with(1));
  add(table, "g_rw_lock_reader_unlock", {opt::RELEASE, kind::RWLOCK, d});
  add(table, "g_cond_wait", {opt::WAIT, kind::MUTEX, d, 1});
  add(table, "g_cond_wait_until", {opt::WAIT, kind::MUTEX, d, 1});
  for(const char *prefix : {"g_bit", "g_pointer_bit"})
  {
    const std::string p{prefix};
    add(table, (p + "_lock").c_str(), {opt::ACQUIRE, kind::BIT_LOCK, d});
    add(
      table,
      (p + "_trylock").c_str(),
      entryt{opt::TRY_ACQUIRE, kind::BIT_LOCK, d}.succeeds_with(1));
    add(table, (p + "_unlock").c_str(), {opt::RELEASE, kind::BIT_LOCK, d});
  }
}

void add_libraries(tablet &table)
{
  using opt = lock_operationt;
  using kind = lock_kindt;
  // OpenSSL: CRYPTO_THREAD_*_lock return 1 on success
  add(
    table,
    "CRYPTO_THREAD_write_lock",
    entryt{opt::ACQUIRE, kind::RWLOCK, "OpenSSL"}.succeeds_with(1));
  add(
    table,
    "CRYPTO_THREAD_read_lock",
    entryt{opt::ACQUIRE_READ, kind::RWLOCK, "OpenSSL"}.succeeds_with(1));
  add(table, "CRYPTO_THREAD_unlock", {opt::RELEASE, kind::RWLOCK, "OpenSSL"});
  // SQLite: these dispatch through the configured mutex methods
  add(table, "sqlite3_mutex_enter", {opt::ACQUIRE, kind::MUTEX, "SQLite"});
  add(
    table,
    "sqlite3_mutex_try",
    entryt{opt::TRY_ACQUIRE, kind::MUTEX, "SQLite"}.succeeds_with(0));
  add(table, "sqlite3_mutex_leave", {opt::RELEASE, kind::MUTEX, "SQLite"});
  // PostgreSQL's lightweight locks (shared memory, between processes);
  // the mode argument (LW_SHARED or LW_EXCLUSIVE) is not looked at
  add(table, "LWLockAcquire", {opt::ACQUIRE, kind::RWLOCK, "PostgreSQL"});
  add(
    table,
    "LWLockConditionalAcquire",
    entryt{opt::TRY_ACQUIRE, kind::RWLOCK, "PostgreSQL"}.succeeds_with(1));
  add(
    table,
    "LWLockAcquireOrWait",
    entryt{opt::TRY_ACQUIRE, kind::RWLOCK, "PostgreSQL"}.succeeds_with(1));
  add(table, "LWLockRelease", {opt::RELEASE, kind::RWLOCK, "PostgreSQL"});
  // Apache Portable Runtime: APR_SUCCESS is 0
  for(const char *prefix :
      {"apr_thread_mutex", "apr_proc_mutex", "apr_global_mutex"})
  {
    const std::string p{prefix};
    add(
      table,
      (p + "_lock").c_str(),
      entryt{opt::ACQUIRE, kind::MUTEX, "APR"}.succeeds_with(0));
    add(
      table,
      (p + "_trylock").c_str(),
      entryt{opt::TRY_ACQUIRE, kind::MUTEX, "APR"}.succeeds_with(0));
    add(table, (p + "_unlock").c_str(), {opt::RELEASE, kind::MUTEX, "APR"});
  }
  add(
    table,
    "apr_thread_rwlock_rdlock",
    entryt{opt::ACQUIRE_READ, kind::RWLOCK, "APR"}.succeeds_with(0));
  add(
    table,
    "apr_thread_rwlock_wrlock",
    entryt{opt::ACQUIRE, kind::RWLOCK, "APR"}.succeeds_with(0));
  add(table, "apr_thread_rwlock_unlock", {opt::RELEASE, kind::RWLOCK, "APR"});
  add(table, "apr_thread_cond_wait", {opt::WAIT, kind::MUTEX, "APR", 1});
  add(table, "apr_thread_cond_timedwait", {opt::WAIT, kind::MUTEX, "APR", 1});
  // libuv: uv_mutex_trylock returns 0 on success
  add(table, "uv_mutex_lock", {opt::ACQUIRE, kind::MUTEX, "libuv"});
  add(
    table,
    "uv_mutex_trylock",
    entryt{opt::TRY_ACQUIRE, kind::MUTEX, "libuv"}.succeeds_with(0));
  add(table, "uv_mutex_unlock", {opt::RELEASE, kind::MUTEX, "libuv"});
  add(table, "uv_rwlock_rdlock", {opt::ACQUIRE_READ, kind::RWLOCK, "libuv"});
  add(table, "uv_rwlock_wrlock", {opt::ACQUIRE, kind::RWLOCK, "libuv"});
  add(table, "uv_rwlock_rdunlock", {opt::RELEASE, kind::RWLOCK, "libuv"});
  add(table, "uv_rwlock_wrunlock", {opt::RELEASE, kind::RWLOCK, "libuv"});
  add(table, "uv_cond_wait", {opt::WAIT, kind::MUTEX, "libuv", 1});
  // Berkeley DB: mutexes are numbers (db_mutex_t, argument 1) in the
  // environment's mutex region; the try variants return 0 on success
  for(const char *prefix : {"__db_pthread_mutex", "__db_tas_mutex"})
  {
    const std::string p{prefix};
    const char *d = "Berkeley DB";
    add(
      table,
      (p + "_lock").c_str(),
      entryt{opt::ACQUIRE, kind::MUTEX, d, 1}.succeeds_with(0));
    add(
      table,
      (p + "_readlock").c_str(),
      entryt{opt::ACQUIRE_READ, kind::RWLOCK, d, 1}.succeeds_with(0));
    add(
      table,
      (p + "_trylock").c_str(),
      entryt{opt::TRY_ACQUIRE, kind::MUTEX, d, 1}.succeeds_with(0));
    add(
      table,
      (p + "_tryreadlock").c_str(),
      entryt{opt::TRY_ACQUIRE_READ, kind::RWLOCK, d, 1}.succeeds_with(0));
    add(table, (p + "_unlock").c_str(), {opt::RELEASE, kind::MUTEX, d, 1});
  }
  // curl's share interface: the lock is identified by the kind of data
  // (argument 1), and taken by a callback of the application
  add(table, "Curl_share_lock", {opt::ACQUIRE, kind::MUTEX, "curl", 1});
  add(table, "Curl_share_unlock", {opt::RELEASE, kind::MUTEX, "curl", 1});
}

void add_linux(tablet &table)
{
  using opt = lock_operationt;
  using kind = lock_kindt;
  const char *d = "Linux";
  // spin locks: spin_lock() and friends are inline wrappers of the
  // out-of-line _raw_ functions (unless CONFIG_INLINE_SPIN_*); the
  // trylocks return 1 on success
  for(const char *prefix : {"", "_raw_", "raw_"})
  {
    const std::string p{prefix};
    for(const char *lock : {"spin", "write"})
    {
      const std::string l = p + lock;
      for(const char *suffix :
          {"_lock",
           "_lock_bh",
           "_lock_irq",
           "_lock_irqsave",
           "_lock_nested",
           "_lock_irqsave_nested"})
      {
        add(
          table,
          (l + suffix).c_str(),
          entryt{
            opt::ACQUIRE,
            std::string{lock} == "spin" ? kind::SPINLOCK : kind::RWLOCK,
            d}
            .spins());
      }
      for(const char *suffix :
          {"_trylock", "_trylock_bh", "_trylock_irq", "_trylock_irqsave"})
      {
        add(
          table,
          (l + suffix).c_str(),
          entryt{
            opt::TRY_ACQUIRE,
            std::string{lock} == "spin" ? kind::SPINLOCK : kind::RWLOCK,
            d}
            .succeeds_with(1)
            .spins());
      }
      for(const char *suffix :
          {"_unlock", "_unlock_bh", "_unlock_irq", "_unlock_irqrestore"})
      {
        add(
          table,
          (l + suffix).c_str(),
          entryt{
            opt::RELEASE,
            std::string{lock} == "spin" ? kind::SPINLOCK : kind::RWLOCK,
            d}
            .spins());
      }
    }
    for(const char *suffix :
        {"read_lock", "read_lock_bh", "read_lock_irq", "read_lock_irqsave"})
    {
      add(
        table,
        (p + suffix).c_str(),
        entryt{opt::ACQUIRE_READ, kind::RWLOCK, d}.spins());
    }
    for(const char *suffix : {"read_trylock"})
    {
      add(
        table,
        (p + suffix).c_str(),
        entryt{opt::TRY_ACQUIRE_READ, kind::RWLOCK, d}
          .succeeds_with(1)
          .spins());
    }
    for(const char *suffix :
        {"read_unlock",
         "read_unlock_bh",
         "read_unlock_irq",
         "read_unlock_irqrestore"})
    {
      add(
        table,
        (p + suffix).c_str(),
        entryt{opt::RELEASE, kind::RWLOCK, d}.spins());
    }
  }
  // sleeping locks
  for(const char *name : {"mutex_lock", "mutex_lock_nested", "mutex_lock_io"})
    add(table, name, {opt::ACQUIRE, kind::MUTEX, d});
  for(const char *name :
      {"mutex_lock_interruptible",
       "mutex_lock_killable",
       "mutex_lock_interruptible_nested",
       "mutex_lock_killable_nested"})
  {
    add(table, name, entryt{opt::TRY_ACQUIRE, kind::MUTEX, d}.succeeds_with(0));
  }
  add(
    table,
    "mutex_trylock",
    entryt{opt::TRY_ACQUIRE, kind::MUTEX, d}.succeeds_with(1));
  add(table, "mutex_unlock", {opt::RELEASE, kind::MUTEX, d});
  add(table, "down", entryt{opt::ACQUIRE, kind::SEMAPHORE, d}.without_body());
  for(const char *name :
      {"down_interruptible", "down_killable", "down_trylock", "down_timeout"})
  {
    add(
      table,
      name,
      entryt{opt::TRY_ACQUIRE, kind::SEMAPHORE, d}.succeeds_with(0));
  }
  add(table, "up", entryt{opt::RELEASE, kind::SEMAPHORE, d}.without_body());
  for(const char *name : {"down_read", "down_read_nested"})
    add(table, name, {opt::ACQUIRE_READ, kind::RWLOCK, d});
  add(
    table,
    "down_read_trylock",
    entryt{opt::TRY_ACQUIRE_READ, kind::RWLOCK, d}.succeeds_with(1));
  for(const char *name : {"down_read_killable", "down_read_interruptible"})
  {
    add(
      table,
      name,
      entryt{opt::TRY_ACQUIRE_READ, kind::RWLOCK, d}.succeeds_with(0));
  }
  for(const char *name : {"down_write", "down_write_nested"})
    add(table, name, {opt::ACQUIRE, kind::RWLOCK, d});
  add(
    table,
    "down_write_trylock",
    entryt{opt::TRY_ACQUIRE, kind::RWLOCK, d}.succeeds_with(1));
  add(
    table,
    "down_write_killable",
    entryt{opt::TRY_ACQUIRE, kind::RWLOCK, d}.succeeds_with(0));
  add(table, "up_read", {opt::RELEASE, kind::RWLOCK, d});
  add(table, "up_write", {opt::RELEASE, kind::RWLOCK, d});
  // the buffer and folio locks (bit locks in the object)
  for(const char *name :
      {"lock_buffer",
       "__lock_buffer",
       "folio_lock",
       "__folio_lock",
       "lock_page",
       "lock_sock",
       "lock_sock_nested"})
  {
    add(table, name, {opt::ACQUIRE, kind::BIT_LOCK, d});
  }
  for(const char *name : {"trylock_buffer", "folio_trylock", "trylock_page"})
  {
    add(
      table,
      name,
      entryt{opt::TRY_ACQUIRE, kind::BIT_LOCK, d}.succeeds_with(1));
  }
  for(const char *name :
      {"unlock_buffer", "folio_unlock", "unlock_page", "release_sock"})
  {
    add(table, name, {opt::RELEASE, kind::BIT_LOCK, d});
  }
  // a locked buffer or folio passed to I/O: the completion unlocks it
  // (bh_end_read -> end_buffer_read_sync -> unlock_buffer); the lock stays
  // held until then, and wait_on_buffer() waits for that
  for(const char *name :
      {"bh_submit", "__bh_submit", "block_read_full_folio", "mpage_read_folio"})
  {
    add(table, name, {opt::HAND_OFF, kind::BIT_LOCK, d});
  }
  // (before Linux 7.4: submit_bh(opf, bh))
  for(const char *name : {"submit_bh", "submit_bh_wbc"})
    add(table, name, {opt::HAND_OFF, kind::BIT_LOCK, d, 1});
  for(const char *name :
      {"wait_on_buffer",
       "__wait_on_buffer",
       "folio_wait_locked",
       "folio_wait_locked_killable",
       "wait_on_page_locked",
       "wait_on_page_locked_killable"})
  {
    add(table, name, {opt::WAIT_RELEASE, kind::BIT_LOCK, d});
  }
  // bit_spin_lock(bitnum, addr): the lock is the word at addr
  add(
    table, "bit_spin_lock", entryt{opt::ACQUIRE, kind::BIT_LOCK, d, 1}.spins());
  add(
    table,
    "bit_spin_trylock",
    entryt{opt::TRY_ACQUIRE, kind::BIT_LOCK, d, 1}.succeeds_with(1).spins());
  add(
    table,
    "bit_spin_unlock",
    entryt{opt::RELEASE, kind::BIT_LOCK, d, 1}.spins());
  // RCU read-side sections: one implicit lock
  for(const char *name :
      {"rcu_read_lock",
       "rcu_read_lock_bh",
       "rcu_read_lock_sched",
       "__rcu_read_lock"})
  {
    add(table, name, {opt::ACQUIRE_READ, kind::RCU, d, std::nullopt});
  }
  for(const char *name :
      {"rcu_read_unlock",
       "rcu_read_unlock_bh",
       "rcu_read_unlock_sched",
       "__rcu_read_unlock"})
  {
    add(table, name, {opt::RELEASE, kind::RCU, d, std::nullopt});
  }
}

const tablet &table()
{
  static const tablet result = []
  {
    tablet t;
    add_posix(t);
    add_c11(t);
    add_glib(t);
    add_libraries(t);
    add_linux(t);
    return t;
  }();
  return result;
}
} // namespace

irep_idt lock_primitive_base_name(const irep_idt &function)
{
  const std::string &name = id2string(function);
  std::size_t begin = 0;
  // goto-cc names functions with a section attribute .section$$name
  if(!name.empty() && name[0] == '.')
  {
    const std::size_t separator = name.find("$$");
    if(separator != std::string::npos)
      begin = separator + 2;
  }
  // goto-cc's linker renames clashing definitions to name$linkN
  const std::size_t link = name.find("$link", begin);
  if(begin == 0 && link == std::string::npos)
    return function;
  return name.substr(
    begin, link == std::string::npos ? std::string::npos : link - begin);
}

std::string function_section(const irep_idt &function)
{
  const std::string &name = id2string(function);
  if(name.empty() || name[0] != '.')
    return {};
  const std::size_t separator = name.find("$$");
  return separator == std::string::npos ? std::string{}
                                        : name.substr(0, separator);
}

const lock_primitivet *lock_primitive(const irep_idt &function)
{
  const auto &t = table();
  auto entry = t.find(function);
  if(entry == t.end())
    entry = t.find(lock_primitive_base_name(function));
  return entry == t.end() ? nullptr : &entry->second;
}
