/*******************************************************************\

Module: Performance findings: memory facts

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: the facts that the memory-efficiency detectors
/// (L, layout with instance counts; RT, retention with per-request roots;
/// doc/perf-analysis/design/memory-efficiency.md sections 4.2, 4.4 and 7)
/// share. They are computed once per model by perf_memory_factst:
///
/// 1. **Allocator model** (perf_allocated_bytes): the bytes that a request
///    takes from the heap, per allocator family: glibc malloc chunks on
///    64-bit targets (the request plus the 8-byte size field, rounded up
///    to 16 bytes, at least 32: `checked_request2size` in glibc's
///    malloc/malloc.c), talloc (a 96-byte header, `TC_HDR_SIZE` of
///    lib/talloc/talloc.c, before the malloc chunk), APR pools (8-byte
///    rounding, `APR_ALIGN_DEFAULT` in apr_palloc), nginx pools (8-byte
///    alignment for ngx_palloc), PostgreSQL's AllocSet (an 8-byte chunk
///    header and a power of two of at least 8 bytes up to 8 KiB, a
///    dedicated malloc block above that; src/backend/utils/mmgr/aset.c),
///    obstacks (16-byte alignment). GLib's slices are malloc since GLib
///    2.76 (glib/gslice.c).
/// 2. **Layout facts** per struct type (perf_type_layoutt): size, padding
///    holes and tail padding from the padding members that the C front end
///    inserted for the target ABI, the size with the members sorted by
///    alignment, inline character buffers, and the ABI status of the
///    declaring header (installed public header, private, system).
/// 3. **Allocation sites** (perf_allocation_sitet): calls of malloc and
///    relatives, of pool allocators (APR, nginx, talloc, PostgreSQL palloc,
///    obstack), C++ `new`, string duplications, and of the model's
///    allocation wrappers (a fixpoint), with:
///    - the instance evidence: the loops around the site or around a call
///      on the way to it (with the trip count of the size gating), the
///      per-request roots (event loops, callbacks registered with event
///      libraries and server frameworks or stored in handler members,
///      request handlers by name, exported functions that client packages
///      call in loops), other callbacks, exported functions, and whether
///      the site runs only at set-up (X1's init-only rule: names, start-up
///      registrars, command tables, main outside its loops);
///    - P-max evidence: the size or the count depends on RLIMIT_NOFILE,
///      sysconf(_SC_OPEN_MAX), getdtablesize() or a configured value
///      (a global or member named for a maximum, or a member of a
///      configuration structure), in the size, the count or the bound of
///      the loop around the site; with the scope (per thread if a thread
///      start routine reaches it, else per process) and whether the
///      program forks in a loop (a process per connection);
///    - retention: where the object goes (freed, stored into a global or a
///      member, inserted into a container or linked into a list, returned,
///      passed to an unknown function), through callees (summaries) and
///      through the callers of functions that return it, and its lifetime
///      class.
/// 4. **Containers** (perf_containert), by a type-based key (`tag.member`
///    or `global:name`): their insertions with caps (a count compared with
///    a limit before the insertion, in the inserting function or in every
///    caller of it) and eviction (a removal on the same path), the keys of
///    keyed insertions (constant keys: registries of names), their lookups,
///    and their removals (removal functions, unlinking through locals,
///    pops, clearing the head) with the condition that can skip each (none,
///    other, a count, an expiry), marked when they are in a paired close,
///    destroy or cleanup function, with the frequency of a cleanup's
///    registration and of the function's entry (without callers that free
///    the container's owner). A container of a generic list or table type
///    of the model that a function fills through a pointer to it
///    (`list_append(&obj->list, ...)`) is keyed by the member or global
///    that holds it (its instance), and the nodes that functions return
///    from it (`return list->head`, `return node->next`) keep the instance,
///    so that removals of the nodes walked from it are its removals.
/// 5. **Pools and allocators** (RT-pool): the lifetime class of the pool of
///    each pool allocation (perf_pool_classt: request, connection, server,
///    process, configuration, transient subpools), and the APR allocators
///    that the model creates with their free limits
///    (perf_allocator_objectt).
///
/// The insertion and removal facts and the fate of pointer parameters are
/// summarised bottom-up (perf_memory_summaryt, the `memoryOps` member of
/// summary files) so that they are seen across functions and packages.
///
/// The analysis is flow-insensitive within a function and works on the
/// model as goto-cc wrote it (the C library is not linked).

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_MEMORY_FACTS_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_MEMORY_FACTS_H

#include <util/irep.h>
#include <util/mp_arith.h>

#include <goto-programs/goto_program.h>

#include "perf_address_space.h"

#include <iosfwd>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

class goto_modelt;
class messaget;
class namespacet;
class perf_function_pointerst;
class perf_summary_databaset;
class struct_typet;
class symbolt;
struct function_summaryt;
enum class perf_size_categoryt;

// ---------------------------------------------------------------------
// Allocator model
// ---------------------------------------------------------------------

/// Allocator families whose cost per allocated block differs.
enum class perf_allocatort
{
  /// glibc malloc, and every allocator that calls it once per block
  /// (operator new, g_malloc and GLib slices, xmalloc, CRYPTO_malloc).
  GLIBC,
  /// talloc outside talloc pools: a header, then a malloc chunk.
  TALLOC,
  /// APR pools (apr_palloc): 8-byte rounding inside the pool's nodes.
  APR_POOL,
  /// nginx pools (ngx_palloc): 8-byte alignment of each start.
  NGX_POOL,
  /// PostgreSQL's AllocSet memory contexts (palloc).
  PALLOC,
  /// GNU obstacks: 16-byte alignment of each object.
  OBSTACK,
  /// Not known.
  UNKNOWN,
  /// Pools in the style of Apache 1.3's alloc.c, `palloc(pool *, size_t)`
  /// and `pcalloc` (ProFTPD's src/pool.c): requests rounded up to 8 bytes
  /// (CLICK_SZ, `sizeof(union align)`) inside the pool's blocks.
  POOL,
  /// PostgreSQL's Generation, Slab and Bump memory contexts: MAXALIGN of
  /// the request plus an 8-byte chunk header, no power-of-two classes
  /// (src/backend/utils/mmgr/generation.c, slab.c, bump.c).
  PALLOC_GENERATION
};

/// \return `glibc`, `talloc`, `apr-pool`, `ngx-pool`, `palloc`, `obstack`,
///   `unknown`, `pool` or `palloc-generation`
std::string as_string(perf_allocatort allocator);

/// The size of a glibc malloc header (SIZE_SZ) on 64-bit targets.
static const std::size_t perf_glibc_size_field = 8;
/// glibc's MALLOC_ALIGNMENT on 64-bit targets.
static const std::size_t perf_glibc_alignment = 16;
/// glibc's MINSIZE on 64-bit targets.
static const std::size_t perf_glibc_min_chunk = 32;
/// talloc's TC_HDR_SIZE on 64-bit targets: sizeof(struct talloc_chunk),
/// 4 + 4 bytes of flags and padding and ten pointers, rounded up to 16.
static const std::size_t perf_talloc_header = 96;
/// PostgreSQL's ALLOC_CHUNKHDRSZ (sizeof(MemoryChunk), one uint64) and
/// ALLOC_BLOCKHDRSZ (five pointers), and the largest request served from
/// the freelists of a default AllocSet (ALLOC_CHUNK_LIMIT, 8 KiB).
static const std::size_t perf_palloc_chunk_header = 8;
static const std::size_t perf_palloc_block_header = 40;
static const std::size_t perf_palloc_chunk_limit = 8192;

/// \return the bytes that an allocation of \p request bytes takes from the
///   heap with \p allocator on a 64-bit target (LP64): for GLIBC the chunk
///   size; for TALLOC the chunk of the header and the request; for
///   APR_POOL and NGX_POOL the request rounded up to 8 bytes; for PALLOC
///   the chunk header and the power of two of at least 8 bytes that holds
///   the request, or the malloc chunk of a dedicated block above 8 KiB; for
///   OBSTACK the request rounded up to 16 bytes; for UNKNOWN the request;
///   for POOL the request rounded up to 8 bytes; for PALLOC_GENERATION the
///   request rounded up to 8 bytes and the 8-byte chunk header
mp_integer
perf_allocated_bytes(perf_allocatort allocator, const mp_integer &request);

/// \return the family of the allocation function \p name of the table
///   (malloc, calloc, realloc, the GLib, xmalloc, talloc, APR, nginx,
///   PostgreSQL and obstack allocators, operator new), or nothing
std::optional<perf_allocatort> perf_allocator_family(const std::string &name);

// ---------------------------------------------------------------------
// Layout facts
// ---------------------------------------------------------------------

/// A padding member of a struct.
struct perf_holet
{
  mp_integer offset;
  mp_integer bytes;
  /// The member before the hole (empty for leading padding).
  irep_idt after;
};

/// An inline character array member (`char name[N]`, also nested arrays of
/// characters).
struct perf_inline_buffert
{
  irep_idt member;
  mp_integer offset;
  mp_integer bytes;
};

/// Whether a struct type is part of a library's public interface.
enum class perf_abi_statust
{
  /// Declared in a header that the package installs (the list of
  /// installed headers given to the analysis).
  INSTALLED,
  /// Declared in a header that the package does not install.
  NOT_INSTALLED,
  /// Declared in a source file (not a header): private.
  SOURCE,
  /// Declared under /usr/include or /usr/lib of the build environment: a
  /// type of another package's public interface.
  SYSTEM,
  /// Declared in a header of the package, and no list of installed
  /// headers was given.
  UNKNOWN
};

/// \return `installed`, `not-installed`, `source`, `system` or `unknown`
std::string as_string(perf_abi_statust status);

/// The headers that a package installs (under /usr/include).
class perf_installed_headerst
{
public:
  /// Read the installed headers from \p path: a directory (every file
  /// under it, by its path relative to \p path, e.g. a tree's
  /// `usr/include`), or a file with one header path or name per line.
  /// \return false if \p path cannot be read
  bool load(const std::string &path);
  bool empty() const
  {
    return base_names.empty();
  }
  /// \return true if the header \p file (a path as the model records it)
  ///   is installed: a listed path ends with its last two path components,
  ///   or, for a list of base names, the base names agree
  bool contains(const std::string &file) const;

private:
  std::set<std::string> paths;
  std::set<std::string> base_names;
};

/// The layout of a complete struct type of the model.
struct perf_type_layoutt
{
  irep_idt tag;
  /// The tag without `tag-` and `$link<n>`, or the typedef name of an
  /// anonymous struct.
  std::string name;
  /// Where the members are declared (the first member's location; the
  /// tag's location can be a forward declaration in another header), and
  /// the tag's location if it differs.
  std::string file;
  std::string line;
  std::string tag_file;
  mp_integer size = 0;
  mp_integer align = 0;
  /// All padding bytes, and those after the last member.
  mp_integer padding = 0;
  mp_integer tail_padding = 0;
  std::vector<perf_holet> holes;
  /// The size with the members in the order of perf_member_order (each
  /// member at its own alignment, holes filled), if that is smaller;
  /// equal to size for bit-fields, packed structs and flexible array
  /// members.
  mp_integer best = 0;
  /// The members in the order that gives `best` (perf_member_order), if
  /// it is smaller than size.
  std::vector<irep_idt> best_order;
  std::vector<perf_inline_buffert> buffers;
  mp_integer buffer_bytes = 0;
  bool bitfields = false;
  bool packed = false;
  bool flexible = false;
  /// Aligned to 64 bytes or more: probably deliberate (cache lines).
  bool cache_aligned = false;
  perf_abi_statust abi = perf_abi_statust::UNKNOWN;
  /// The number of elements of static arrays of the type.
  mp_integer static_instances = 0;
};

/// \return the layout of the struct type \p symbol (a type symbol of a
///   complete struct with members), or nothing
/// \param symbol: the type symbol
/// \param ns: the namespace
/// \param installed: the installed headers (may be empty)
/// \param name: the name to report (the tag's display name or typedef)
std::optional<perf_type_layoutt> perf_type_layout(
  const symbolt &symbol,
  const namespacet &ns,
  const perf_installed_headerst &installed,
  const std::string &name);

/// A proposed order of the members of a struct and the size it gives.
struct perf_member_ordert
{
  /// The indices of the struct's components (padding members excluded) in
  /// the proposed order.
  std::vector<std::size_t> components;
  /// The size of the struct with its members in that order.
  mp_integer size = 0;
};

/// The order of the members of a struct that removes padding: the first
/// \p fixed members stay in place and together (a base struct as the
/// first member, a common initial sequence), the others are taken by
/// decreasing alignment
/// (stably) and each is placed at the lowest offset where it fits with its
/// own alignment, in a hole that an earlier member left (an aligned scalar
/// typedef such as `typedef float VMfloat __attribute__((aligned(16)))`
/// leaves 12 bytes after it) or else at the end; the size is the end
/// rounded up to \p align, the struct's alignment. Never larger than the
/// size of sorting by alignment alone.
/// \param st: the struct
/// \param align: the struct's alignment
/// \param ns: the namespace
/// \param fixed: the number of leading members that keep their offsets
/// \return the order and its size, or nothing for bit-fields, flexible
///   array members and members whose size is not known
std::optional<perf_member_ordert> perf_member_order(
  const struct_typet &st,
  const mp_integer &align,
  const namespacet &ns,
  std::size_t fixed = 0);

// ---------------------------------------------------------------------
// Summaries
// ---------------------------------------------------------------------

/// What a function does with the object that a pointer parameter points
/// to, or with a container.
struct perf_memory_fatet
{
  enum class kindt
  {
    /// Freed (free and relatives, or a release function without a body
    /// named free, destroy, unref, release or delete).
    FREE,
    /// Stored into a member (`key` is `tag.member`), a global
    /// (`global:name`), or the location a parameter points to (empty key,
    /// `root` the parameter: an out-parameter).
    STORE,
    /// Inserted into a container or linked into a list (`key` as for
    /// STORE; empty with `root` if the container is the parameter's
    /// object).
    INSERT,
    /// Returned to the caller.
    RETURN,
    /// Passed to a function whose effect is not known (`key` names it).
    ESCAPE
  };
  kindt kind = kindt::ESCAPE;
  std::string key;
  /// The parameter whose object the key is reached from.
  std::optional<std::size_t> root;
  /// Where: function and line, for reports.
  std::string where;

  bool operator<(const perf_memory_fatet &other) const;
  bool operator==(const perf_memory_fatet &other) const;
};

/// \return `free`, `store`, `insert`, `return` or `escape`
std::string as_string(perf_memory_fatet::kindt kind);

/// An insertion into or a removal from a container, as summarised.
struct perf_container_effectt
{
  /// The container: `tag.member`, `global:name`, or empty if it is the
  /// object of parameter `root`.
  std::string key;
  std::optional<std::size_t> root;
  /// For insertions: the style (`glib-hash`, `linked-list`, `array`, ...);
  /// for removals: how (`remove`, `unlink`, `pop`, `clear`, `destroy`).
  std::string how;
  std::string where;
  /// For insertions: a cap (a count compared with a limit) guards them;
  /// a removal from the same container is on the same path (eviction).
  bool capped = false;
  bool evicts = false;
  /// For removals: what the strongest condition that can skip the removal
  /// tests (perf_removal_guardt as text: `expiry`, `count`, `other`, or
  /// empty if nothing but null tests guards it).
  std::string guard;
  /// For insertions into a container of a generic list type (an embedded
  /// list head, `iv_list_add(&e->list, &cache->list)`): the member of the
  /// element that is linked (`dns_entry.list`), whose removals
  /// (`iv_list_del(&e->list)`) are removals from this container.
  std::string element;

  bool operator<(const perf_container_effectt &other) const;
};

/// What the conditions that can skip a removal test, strongest first.
enum class perf_removal_guardt
{
  /// Nothing but null tests of pointers.
  NONE,
  /// Another condition (an error, a match of a key, a state).
  OTHER,
  /// A count of the container compared with a limit (a cap that evicts).
  COUNT,
  /// A time, an expiry or a lifetime (expired entries are removed).
  EXPIRY
};

/// \return ``, `other`, `count` or `expiry`
std::string as_string(perf_removal_guardt guard);

/// \return the guard named \p text (as_string), NONE for anything else
perf_removal_guardt perf_removal_guard_of(const std::string &text);

/// The memory facts of a function's summary (function_summaryt::memory_ops,
/// `memoryOps` in summary files).
struct perf_memory_summaryt
{
  /// For each pointer parameter: what happens to its object.
  std::map<std::size_t, std::set<perf_memory_fatet>> parameter_fates;
  /// Containers that the function inserts into and removes from (in its
  /// own code or its callees').
  std::set<perf_container_effectt> inserts;
  std::set<perf_container_effectt> removes;
  /// The function returns a fresh allocation: where it is made (function
  /// and line), with its size and type if known.
  std::vector<std::string> fresh_sites;
  std::string fresh_tag;
  std::string fresh_size;
  /// Parameters through which the function returns a fresh allocation
  /// (`*out = malloc(...)`).
  std::set<std::size_t> fresh_out;
  /// The function returns a pointer loaded from a location reached from a
  /// parameter (`return list->head`, `return node->next`): the location's
  /// key and the parameter. A caller's result points into the container
  /// that the argument reaches, so that removals of the nodes it walks are
  /// removals from that container.
  std::set<std::pair<std::string, std::size_t>> returned_loads;

  bool empty() const
  {
    return parameter_fates.empty() && inserts.empty() && removes.empty() &&
           fresh_sites.empty() && fresh_out.empty() && returned_loads.empty();
  }
  bool operator==(const perf_memory_summaryt &other) const;
};

// ---------------------------------------------------------------------
// Allocation sites and containers
// ---------------------------------------------------------------------

/// The kinds of instance evidence, weakest first.
enum class perf_instance_kindt
{
  /// Nothing found.
  NONE,
  /// Only set-up paths reach the site: one instance (or a few).
  ONE_OFF,
  /// An exported function of a library (clients unknown).
  EXPORTED,
  /// A callback that is not a request handler.
  CALLBACK,
  /// An exported function that client packages call in loops.
  CLIENT_LOOP,
  /// A per-request root: a callback registered with an event library or
  /// server framework, a function stored in a handler member, a request
  /// handler by name.
  PER_REQUEST,
  /// A loop that iterates.
  LOOP,
  /// A loop that also waits for events.
  EVENT_LOOP
};

/// \return `none`, `one-off`, `exported`, `callback`, `client-loop`,
///   `per-request`, `loop`, `event-loop`
std::string as_string(perf_instance_kindt kind);

/// One piece of instance evidence of an allocation site.
struct perf_instance_evidencet
{
  perf_instance_kindt kind = perf_instance_kindt::NONE;
  /// Calls from the evidence's function down to the site's function.
  std::size_t depth = 0;
  irep_idt function;
  /// e.g. "in the loop of f at x.c:12", "callback g (passed to
  /// event_new)".
  std::string text;
  /// For loops: the trip count category of the size gating, if computed,
  /// and its text.
  std::optional<perf_size_categoryt> trip;
  std::string trip_text;
  /// For CLIENT_LOOP: the number of client packages.
  std::size_t clients = 0;
  /// For PER_REQUEST: the registrar the function's address is passed to
  /// (`ap_hook_handler`, `event_new`, ...), if any.
  std::string registrar;
  /// For loops: the loop is in a function that runs only at set-up (X1's
  /// init-only rule: initialisation and configuration names, start-up
  /// registrars, command and directive tables, main outside its loops):
  /// its trip count is bounded by the input or configuration read then.
  bool setup = false;
};

/// P-max evidence: the size of an allocation depends on a maximum.
struct perf_pmaxt
{
  /// `RLIMIT_NOFILE`, `_SC_OPEN_MAX`, `getdtablesize`, `configured-max`
  /// (a variable named for a maximum or limit) or `configured` (a member
  /// of a configuration structure, or a variable set from a parsed value
  /// in set-up code).
  std::string source;
  /// Where it enters: `size`, `count` (of an array allocation) or
  /// `loop-bound` (the bound of a loop around the allocation).
  std::string in;
  /// The variable or call, as text.
  std::string via;
  /// For `configured-max` and `configured`: the variable whose value is the
  /// maximum, as `global:name` or `tag.member` (not written to the facts'
  /// JSON lines).
  std::string key;
  /// For `configured-max` and `configured`: how the program sets the
  /// variable apart from a constant default, if found: `table` (its address
  /// is in an option or configuration table: a static initialiser, or an
  /// assignment in set-up code), `option` (its address is passed to an
  /// option or configuration function, or it is assigned a value read from
  /// the command line or the environment: `optarg`, `argv`, `getenv`);
  /// empty if neither (not written to the facts' JSON lines).
  std::string set_by;
  /// The constant that the maximum is multiplied by on its way to the
  /// count (sprai's `colsize = MaxFragSize * (1 + MaxIns)` with `MaxIns =
  /// 31`: 32); 1 if none (not written to the facts' JSON lines).
  mp_integer factor = 1;
};

/// The lifetime class of an allocated object.
enum class perf_lifetimet
{
  /// Not known (nothing seen).
  UNKNOWN,
  /// Freed where it is held and stored nowhere else.
  TRANSIENT,
  /// Passed to functions whose effect is not known.
  ESCAPES,
  /// Returned to callers beyond the search.
  RETURNED,
  /// Stored into a member of another fresh object (its lifetime follows
  /// that object's).
  OWNED,
  /// Stored into an object reached from a parameter (whose lifetime is
  /// the caller's).
  PARAMETER,
  /// Stored into an object reached from a parameter of a per-request
  /// root (a long-lived per-connection object), or into a container in
  /// one.
  LONG_LIVED,
  /// Stored into a global or into a container or object reached from one.
  GLOBAL
};

/// \return `unknown`, `transient`, `escapes`, `returned`, `owned`,
///   `parameter`, `long-lived`, `global`
std::string as_string(perf_lifetimet lifetime);

/// The lifetime of the pool or memory context that a pool allocation is
/// made from, shortest first. Classified by the type of the object whose
/// member the pool is (`request_rec`, `conn_rec`, `server_rec`,
/// `process_rec`, `cmd_parms`; nginx's `ngx_http_request_t`,
/// `ngx_connection_t`, `ngx_cycle_t`, `ngx_conf_t`; by the words of the
/// type's name otherwise), by a global (process), or by a pool created in
/// the function (a subpool, transient if it is destroyed or cleared there).
enum class perf_pool_classt
{
  /// Not known (a parameter whose callers are not known, a call result).
  UNKNOWN,
  /// A subpool created and destroyed or cleared in the function.
  TRANSIENT,
  /// The pool of a request (freed when the request ends).
  REQUEST,
  /// The pool of a connection (freed when the connection closes).
  CONNECTION,
  /// The pool of a server or virtual host (lives as long as the process).
  SERVER,
  /// A process-wide or global pool.
  PROCESS,
  /// A configuration pool (directive handlers, configuration parsing).
  CONFIGURATION
};

/// \return `unknown`, `transient`, `request`, `connection`, `server`,
///   `process`, `configuration`
std::string as_string(perf_pool_classt pool);

/// Where an allocated object goes.
struct perf_storet
{
  perf_memory_fatet::kindt kind = perf_memory_fatet::kindt::ESCAPE;
  /// `tag.member`, `global:name`, or empty.
  std::string key;
  /// `global`, `parameter <k> of <f>`, `request-root <f>`, `object of
  /// site <n>`, `local`; empty for FREE and ESCAPE.
  std::string root;
  /// Function and line.
  std::string where;
  /// The calls through which it was found (callee summaries, callers of a
  /// function that returns the object).
  std::string via;
};

/// An allocation site with its facts.
struct perf_allocation_sitet
{
  std::size_t id = 0;
  irep_idt function;
  goto_programt::const_targett at;
  std::string location;
  /// The allocation function (`malloc`, a wrapper's name, `new`).
  std::string allocator;
  perf_allocatort family = perf_allocatort::GLIBC;
  /// The allocator is a pool or arena (no malloc chunk per allocation).
  bool pool = false;
  /// The allocator is a wrapper of the model (found by the fixpoint).
  bool wrapper = false;
  /// The site is in an allocation wrapper (its callers are sites too).
  std::string in_wrapper;
  /// A string duplication (strdup and relatives; size not known).
  bool copy = false;
  /// realloc and relatives: the old block is replaced.
  bool resize = false;
  std::optional<mp_integer> size;
  std::string size_text;
  /// The bytes the allocator takes for `size`, if the size is constant.
  std::optional<mp_integer> bytes;
  std::optional<irep_idt> tag;
  /// A count times the size of the type, with a count that is not
  /// constant.
  bool array = false;
  std::string count_text;
  /// The size expression (the product of the allocator's size arguments;
  /// nil if not known) and the count of an array allocation, as in the
  /// site's function.
  exprt size_expr;
  std::optional<exprt> count_expr;

  /// Instance evidence, strongest first (at most four).
  std::vector<perf_instance_evidencet> evidence;
  /// Only set-up paths reach the site.
  bool one_off = false;
  /// The object is an element of a container (inserted, linked into a
  /// list, stored into an array element).
  bool per_element = false;
  std::vector<perf_pmaxt> pmax;
  /// `thread` if a thread start routine reaches the site, else `process`.
  std::string scope;

  std::vector<perf_storet> stores;
  perf_lifetimet lifetime = perf_lifetimet::UNKNOWN;

  /// The allocation is stored into a member or global that a condition
  /// before it tests for null in the same function (`if(x == NULL) x =
  /// alloc(...)`): a lazy initialisation, made once per object.
  bool lazy = false;

  /// For talloc allocations (talloc objects are freed one by one, with
  /// their children): where the site's function frees the object
  /// (`talloc_free(tmp)`), if it does, and whether a free follows the
  /// allocation on every path to the function's end (a null test of the
  /// object skips its failure branch); and where objects of the site's
  /// struct type are freed through a parameter in a function that runs
  /// repeatedly (`TALLOC_FREE(subreq)` in a tevent callback), with that
  /// function's frequency.
  std::string own_free;
  bool own_free_every_path = false;
  std::string type_free;

  /// For pool allocators (APR, nginx, talloc): the class of the pool or
  /// context argument (perf_pool_classt), with the expression it was found
  /// from; for a pool passed as a parameter, the shortest-lived class that
  /// the callers pass (up to 3 calls up).
  perf_pool_classt pool_class = perf_pool_classt::UNKNOWN;
  std::string pool_text;

  /// \return the strongest instance kind of the evidence that is not on a
  ///   set-up path, else ONE_OFF or NONE
  perf_instance_kindt instance_kind() const
  {
    if(!evidence.empty() && !evidence.front().setup)
      return evidence.front().kind;
    return one_off ? perf_instance_kindt::ONE_OFF : perf_instance_kindt::NONE;
  }
};

/// An insertion into or removal from a container, with its frequency.
struct perf_container_opt
{
  irep_idt function;
  std::string where;
  /// The instruction's source location.
  source_locationt location;
  /// The text of the strongest instance evidence (not on a set-up path).
  std::string evidence;
  /// All instance evidence not on a set-up path (at most four), strongest
  /// first: a detector may weigh request roots above loops.
  std::vector<perf_instance_evidencet> evidence_list;
  /// As perf_container_effectt::how.
  std::string how;
  /// The callee through which it happens, if not in the function itself.
  std::string via;
  /// The function's name says it closes, destroys, frees or cleans up
  /// (a removal paired with an object's end), or it is registered as a
  /// cleanup or destructor.
  bool paired = false;
  /// The strongest instance evidence of the instruction (a loop around it
  /// in its function first).
  perf_instance_kindt frequency = perf_instance_kindt::NONE;
  bool one_off = false;
  /// The strongest instance evidence of the function's entry (its callers,
  /// callbacks, request roots), without the loops of the function itself:
  /// how often a function that walks the container (to clear it, or to
  /// remove expired entries) runs.
  perf_instance_kindt entry = perf_instance_kindt::NONE;
  std::string entry_evidence;
  /// For insertions: the cap and eviction.
  std::string cap;
  bool evicts = false;
  /// For removals: the strongest condition that can skip the removal, in
  /// its function or (for removals through callees) in the callee.
  perf_removal_guardt guard = perf_removal_guardt::NONE;
  /// For removals in a function registered as a cleanup or destructor
  /// (`apr_pool_cleanup_register`, talloc destructors, `atexit`): where it
  /// is registered; the frequency is then that of the registration.
  std::string registration;
  /// For insertions into keyed tables (GLib and APR hash tables and
  /// trees): the key as source text, and whether it is constant (a string
  /// literal or a constant, also through locals that only get constants): a
  /// registry keyed by name, bounded by the names.
  std::string key_text;
  bool constant_key = false;
  /// For insertions seen in a function that callers call: the callers
  /// whose call of it is guarded by a cap, and those whose call is not (a
  /// cap found in a caller, `perf_memory_factst` sets `cap` if every caller
  /// is capped).
  std::vector<std::string> capped_callers;
  std::size_t uncapped_callers = 0;
  /// The container is reached from a parameter of the function whose type
  /// points to a request object (a struct named for a request, a stream or
  /// a transaction: httpd's request_rec, nginx's ngx_http_request_t): its
  /// name, else empty.
  std::string request_parameter;
};

/// A container, by its type-based key.
struct perf_containert
{
  /// `tag.member` or `global:name`.
  std::string key;
  /// `global` if it is a global or reached from one, `long-lived` if it is
  /// reached from a parameter of a per-request root, `parameter`, `local`
  /// or `unknown` (the strongest seen at an insertion).
  std::string root;
  /// For lists: the node type.
  std::string node;
  std::string style;
  /// For a container of a generic list or table type of the model (curl's
  /// `Curl_llist`) that is held in a member or global and filled through
  /// the type's functions: the type-based key of those functions' own
  /// facts (`Curl_llist._head`); `key` is then the member or global that
  /// holds this container (`CookieInfo.cookielist`), so that different
  /// containers of the same generic type are told apart.
  std::string generic;
  std::vector<perf_container_opt> inserts;
  std::vector<perf_container_opt> removals;
  /// Lookups by key (g_hash_table_lookup, apr_hash_get, tfind, ...): a
  /// container that is searched before it is filled is a cache.
  std::vector<perf_container_opt> lookups;
};

/// An APR allocator (`apr_allocator_create`) with its free limit: the
/// bytes of freed blocks that it keeps for reuse instead of returning them
/// to malloc (`apr_allocator_max_free_set`; APR's default is
/// APR_ALLOCATOR_MAX_FREE_UNLIMITED, which keeps everything,
/// memory/unix/apr_pools.c `apr_allocator_create`). The pools created with
/// it (`apr_pool_create_ex` with the allocator) keep the peak of the work
/// done in them up to that limit after they are cleared.
struct perf_allocator_objectt
{
  std::size_t id = 0;
  irep_idt function;
  goto_programt::const_targett at;
  std::string location;
  /// Instance evidence of the creation, strongest first.
  std::vector<perf_instance_evidencet> evidence;
  bool one_off = false;
  /// `unlimited` (no apr_allocator_max_free_set in the creating function:
  /// APR's default), `constant`, `configured` (a global or member assigned
  /// constants in set-up code, or by a directive handler), `unknown`.
  std::string limit_source;
  /// The free limit in bytes, rounded up to APR's 4 KiB boundary
  /// (`APR_ALIGN(size, BOUNDARY_SIZE)` in apr_allocator_max_free_set), if
  /// known: the constant, or the largest constant assigned in set-up code.
  std::optional<mp_integer> limit;
  /// The argument of apr_allocator_max_free_set and where its value comes
  /// from, as text.
  std::string limit_text;
  /// The pools created with the allocator (`ptrans`), as text.
  std::vector<std::string> pools;

  /// \return the strongest instance kind of the evidence not on a set-up
  ///   path, else ONE_OFF or NONE
  perf_instance_kindt instance_kind() const
  {
    if(!evidence.empty() && !evidence.front().setup)
      return evidence.front().kind;
    return one_off ? perf_instance_kindt::ONE_OFF : perf_instance_kindt::NONE;
  }
};

/// Options of the memory facts.
struct perf_memory_facts_optionst
{
  /// Compute the trip counts of the loops of the sites' first loop
  /// evidence (the size gating's loop bound analysis) for all sites;
  /// otherwise compute_trip_count computes them for the sites a detector
  /// asks for. They cost about a second per loop on average.
  bool loop_bounds = false;
  /// The time budget (seconds) of the trip counts of one model; once it is
  /// used up, the trip counts of further loops are not computed.
  double trip_count_seconds = 30;
  /// A file with the client packages that call each function in a loop
  /// (`function<TAB>count<TAB>package,...`, as for the census and X1).
  std::string client_loops_file;
  /// The headers the package installs (perf_installed_headerst::load).
  std::string installed_headers;
};

class perf_memory_analysist;

/// The memory facts of one model.
class perf_memory_factst
{
public:
  /// Compute the facts of \p goto_model.
  /// \param goto_model: the model
  /// \param ns: its namespace
  /// \param function_pointers: the candidates of calls through pointers
  /// \param database: the summaries read from summary files
  /// \param exported: the functions the ELF file exports, if known
  /// \param options: the options
  /// \param log: for status messages
  perf_memory_factst(
    const goto_modelt &goto_model,
    const namespacet &ns,
    const perf_function_pointerst &function_pointers,
    const perf_summary_databaset &database,
    const std::optional<std::set<irep_idt>> &exported,
    const perf_memory_facts_optionst &options,
    messaget &log);
  ~perf_memory_factst();

  /// The allocation sites, in the order of the model's functions.
  const std::vector<perf_allocation_sitet> &sites() const;
  /// The allocation sites of the struct \p tag.
  std::vector<const perf_allocation_sitet *>
  sites_of(const irep_idt &tag) const;
  /// The layouts of the complete struct types of the model, by tag.
  const std::map<irep_idt, perf_type_layoutt> &layouts() const;
  /// \return the layout of \p tag, if it is a complete struct
  const perf_type_layoutt *layout(const irep_idt &tag) const;
  /// The containers, by key.
  const std::map<std::string, perf_containert> &containers() const;
  /// \return the container \p key, if known
  const perf_containert *container(const std::string &key) const;
  /// \return true if the model is a program (it has a body of main)
  bool program() const;
  /// \return true if the program calls fork in a loop (a process per
  ///   connection: per-process allocations are per connection)
  bool forks_per_connection() const;
  /// \return true if the model has a loop that waits for events (an event
  ///   loop: a long-lived daemon) or a per-request root
  bool long_running() const;
  /// The APR allocators that the model creates.
  const std::vector<perf_allocator_objectt> &allocators() const;
  /// \return the location of the first instruction of \p function, if it
  ///   has a body
  std::optional<source_locationt>
  function_location(const irep_idt &function) const;

  /// Compute the trip count of the first loop evidence of the site with
  /// identifier \p site (perf_allocation_sitet::id), if it was not
  /// computed (perf_memory_facts_optionst::loop_bounds) and the time
  /// budget is not used up.
  void compute_trip_count(std::size_t site);

  /// Write the facts as JSON lines to \p out: one line per allocation
  /// site (`"fact":"site"`), per struct type with padding, inline buffers
  /// or allocation sites (`"fact":"type"`), per container
  /// (`"fact":"container"`), and a last line `"fact":"model"`.
  void output(std::ostream &out) const;

private:
  std::unique_ptr<perf_memory_analysist> analysis;
};

/// Compute the memory summaries (perf_memory_summaryt) of every function of
/// \p goto_model with a body and store them in \p summaries (which must
/// have an entry for the function, otherwise one is not created).
/// Functions without a body take the facts of their summary in
/// \p database.
/// \param goto_model: the model
/// \param ns: its namespace
/// \param function_pointers: the candidates of calls through pointers
/// \param database: the summaries read from summary files
/// \param [in,out] summaries: the summaries of the model
void perf_memory_summaries(
  const goto_modelt &goto_model,
  const namespacet &ns,
  const perf_function_pointerst &function_pointers,
  const perf_summary_databaset &database,
  std::map<irep_idt, function_summaryt> &summaries);

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_MEMORY_FACTS_H
