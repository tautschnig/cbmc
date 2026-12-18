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
///    a limit before the insertion) and eviction (a removal on the same
///    path), and their removals (removal functions, unlinking through
///    locals, pops, clearing the head), marked when they are in a paired
///    close, destroy or cleanup function.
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
  UNKNOWN
};

/// \return `glibc`, `talloc`, `apr-pool`, `ngx-pool`, `palloc`, `obstack`
///   or `unknown`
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
///   OBSTACK the request rounded up to 16 bytes; for UNKNOWN the request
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
  /// The size with the members sorted by decreasing alignment (equal to
  /// size for bit-fields, packed structs and flexible array members).
  mp_integer best = 0;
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

  bool operator<(const perf_container_effectt &other) const;
};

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

  bool empty() const
  {
    return parameter_fates.empty() && inserts.empty() && removes.empty() &&
           fresh_sites.empty() && fresh_out.empty();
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
  /// As perf_container_effectt::how.
  std::string how;
  /// The callee through which it happens, if not in the function itself.
  std::string via;
  /// The function's name says it closes, destroys, frees or cleans up
  /// (a removal paired with an object's end), or it is registered as a
  /// cleanup or destructor.
  bool paired = false;
  /// The strongest instance evidence of the function.
  perf_instance_kindt frequency = perf_instance_kindt::NONE;
  bool one_off = false;
  /// For insertions: the cap and eviction.
  std::string cap;
  bool evicts = false;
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
  std::vector<perf_container_opt> inserts;
  std::vector<perf_container_opt> removals;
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
