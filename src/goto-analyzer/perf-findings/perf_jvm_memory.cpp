/*******************************************************************\

Module: Performance findings: memory overhead per item in JVM collections

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: memory overhead per item in JVM collections (see
/// perf_jvm_memory.h).

#include "perf_jvm_memory.h"

#include <util/arith_tools.h>
#include <util/expr_iterator.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/prefix.h>
#include <util/std_expr.h>
#include <util/symbol_table_base.h>

#include <goto-programs/goto_model.h>

#include <analyses/natural_loops.h>

#include "perf_jvm.h"
#include "perf_path.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <iomanip>
#include <memory>
#include <optional>
#include <sstream>
#include <string>

namespace
{
/// The cost model: bytes on OpenJDK 21 (64-bit, compressed references and
/// class pointers, 8-byte alignment), measured with JOL 0.17's GraphLayout
/// over one million items (payload objects shared, so that they count once).
const char *const cost_model =
  "OpenJDK 21, 64-bit, compressed references and class pointers, 8-byte "
  "alignment; bytes measured with JOL 0.17";

/// \return \p n rounded up to a multiple of 8 (the object alignment)
std::size_t align8(std::size_t n)
{
  return (n + 7) / 8 * 8;
}

/// \return the bytes of an object array of \p n elements (16 bytes of
///   header and length, 4 per reference)
std::size_t array_bytes(std::size_t n)
{
  return align8(16 + 4 * n);
}

/// \return the bytes of an object with \p n reference or int fields
std::size_t object_bytes(std::size_t n)
{
  return align8(12 + 4 * n);
}

/// A method of a Java function identifier `java::p.C.m:(I)V`.
struct jm_methodt
{
  std::string class_name;
  std::string name;
  /// The parameter part of the descriptor, `(I)`.
  std::string parameters;
};

/// \return the class, name and parameters of the Java method \p identifier
///   (also with the `perf_jvm::opaque::` prefix of perf_jvm_lower), if it is
///   one
std::optional<jm_methodt> split_method(std::string identifier)
{
  const std::string opaque = "perf_jvm::opaque::";
  if(identifier.compare(0, opaque.size(), opaque) == 0)
    identifier = identifier.substr(opaque.size());
  if(identifier.compare(0, 6, "java::") != 0)
    return {};
  const std::size_t colon = identifier.find(':', 6);
  if(colon == std::string::npos)
    return {};
  const std::size_t dot = identifier.rfind('.', colon);
  const std::size_t close = identifier.find(')', colon);
  if(dot == std::string::npos || dot < 6 || close == std::string::npos)
    return {};
  jm_methodt method;
  method.class_name = identifier.substr(6, dot - 6);
  method.name = identifier.substr(dot + 1, colon - dot - 1);
  method.parameters = identifier.substr(colon + 1, close - colon);
  return method;
}

/// \return the identifier of the function that \p call calls
irep_idt callee_of(const goto_programt::instructiont &call)
{
  const exprt &function = call.call_function();
  if(function.id() == ID_symbol)
    return to_symbol_expr(function).identifier();
  return function.get(ID_identifier);
}

/// \return the object that \p member, a chain of base-class members
///   (`(*p).@B.@java.lang.Object`), is part of: the dereference `*p`, if
///   it is one
const exprt *base_object(const exprt &member)
{
  const exprt *e = &member;
  while(e->id() == ID_member &&
        id2string(to_member_expr(*e).get_component_name()).compare(0, 1, "@") ==
          0)
  {
    e = &to_member_expr(*e).compound();
  }
  return e != &member && e->id() == ID_dereference ? e : nullptr;
}

/// Strip typecasts and upcasts to a base class (`&p->@java.lang.Object`,
/// also over several classes, `&(*p).@B.@java.lang.Object`).
const exprt &strip(const exprt &expr)
{
  const exprt *e = &expr;
  while(true)
  {
    if(e->id() == ID_typecast)
      e = &to_typecast_expr(*e).op();
    else if(
      e->id() == ID_address_of &&
      base_object(to_address_of_expr(*e).object()) != nullptr)
    {
      e = &to_dereference_expr(*base_object(to_address_of_expr(*e).object()))
             .pointer();
    }
    else
      return *e;
  }
}

/// \return \p word with an indefinite article ("an ArrayList")
std::string article(const std::string &word)
{
  return (!word.empty() && std::strchr("AEIOUaeiou", word.front()) != nullptr
            ? "an "
            : "a ") +
         word;
}

/// \return the class (without `java::`) that \p type points to, if any
std::string pointed_class(const typet &type)
{
  if(type.id() != ID_pointer)
    return {};
  const typet &base = to_pointer_type(type).base_type();
  if(base.id() != ID_struct_tag)
    return {};
  const std::string tag = id2string(to_struct_tag_type(base).get_identifier());
  return tag.compare(0, 6, "java::") == 0 ? tag.substr(6) : std::string{};
}

/// \return true if \p expr (typecasts stripped) is the address of a string
///   literal (`&java::java.lang.String.Literal.<text>`, as the Java front
///   end creates them)
bool string_literal(const exprt &expr)
{
  const exprt &e = strip(expr);
  return e.id() == ID_address_of &&
         to_address_of_expr(e).object().id() == ID_symbol &&
         has_prefix(
           id2string(
             to_symbol_expr(to_address_of_expr(e).object()).identifier()),
           "java::java.lang.String.Literal.");
}

/// A call of a function of the JVM table (perf_jvm_lower):
/// `perf_jvm::HashMap.put:(Ljava/lang/Object;Ljava/lang/Object;)`.
struct table_callt
{
  /// The kind of the receiver as the table names it (ArrayList, LinkedList,
  /// List, ArrayDeque, PriorityQueue, HashSet, HashMap, Collection, ...).
  std::string kind;
  std::string method;
  std::string parameters;
  perf_rust_operationt operation;
};

/// \return the table operation that \p call calls, if it calls a function
///   of the JVM table
std::optional<table_callt>
table_call(const goto_programt::instructiont &call, const namespacet &ns)
{
  if(!call.is_function_call())
    return {};
  const irep_idt callee = callee_of(call);
  const std::string &name = id2string(callee);
  const std::string prefix = "perf_jvm::";
  if(name.compare(0, prefix.size(), prefix) != 0)
    return {};
  const auto operation = perf_jvm_operation(callee, ns);
  if(!operation.has_value())
    return {};
  const std::size_t colon = name.find(':', prefix.size());
  const std::size_t dot = name.rfind('.', colon);
  if(colon == std::string::npos || dot == std::string::npos)
    return {};
  table_callt result;
  result.kind = name.substr(prefix.size(), dot - prefix.size());
  const std::size_t assumed = result.kind.find('(');
  if(assumed != std::string::npos)
    result.kind = result.kind.substr(0, assumed);
  result.method = name.substr(dot + 1, colon - dot - 1);
  result.parameters = name.substr(colon + 1);
  result.operation = *operation;
  return result;
}

/// The collection classes of the JDK whose allocation the rules recognise.
bool collection_class(const std::string &c)
{
  static const std::set<std::string> classes = {
    "java.util.ArrayList",
    "java.util.LinkedList",
    "java.util.Vector",
    "java.util.ArrayDeque",
    "java.util.HashSet",
    "java.util.LinkedHashSet",
    "java.util.TreeSet",
    "java.util.HashMap",
    "java.util.LinkedHashMap",
    "java.util.TreeMap",
    "java.util.Hashtable",
    "java.util.IdentityHashMap",
    "java.util.concurrent.ConcurrentHashMap",
    "java.util.concurrent.CopyOnWriteArrayList"};
  return classes.count(c) != 0;
}

/// \return the short name of a class (`java.util.HashMap` -> `HashMap`)
std::string short_name(const std::string &c)
{
  const std::size_t dot = c.rfind('.');
  return dot == std::string::npos ? c : c.substr(dot + 1);
}

/// The bytes of a collection of class \p c (short name) holding \p k items
/// (k at most 10), payload not counted: the per-object cost of `new C()`
/// (measured with JOL 0.17 on OpenJDK 21.0.13 and 25.0.5, the same for both,
/// with 0, 1, 3 and 4 items).
std::size_t collection_bytes(const std::string &c, std::size_t k)
{
  // HashMap: 48 bytes, the table of 16 slots (80 bytes) at the first put,
  // 32 per entry (measured: 48, 160 with 1 entry, 224 with 3)
  if(c == "HashMap")
    return k == 0 ? 48 : 48 + 80 + 32 * k;
  // Hashtable: a table of 11 slots from the start (measured: 112, 144 with 1
  // entry, 208 with 3)
  if(c == "Hashtable")
    return 112 + 32 * k;
  // IdentityHashMap: a table of 64 slots from the start, no entry objects
  // (measured: 312 with up to 4 entries)
  if(c == "IdentityHashMap")
    return 312;
  if(c == "ConcurrentHashMap")
    return k == 0 ? 64 : 64 + 80 + 32 * k;
  // LinkedHashMap: 64 bytes, entries of 40
  if(c == "LinkedHashMap")
    return k == 0 ? 64 : 64 + 80 + 40 * k;
  // HashSet: 16 bytes and a HashMap (measured: 64, 176 with 1 element)
  if(c == "HashSet")
    return k == 0 ? 64 : 64 + 80 + 32 * k;
  if(c == "LinkedHashSet")
    return k == 0 ? 80 : 80 + 80 + 40 * k;
  // TreeMap: 48 bytes, entries of 40; TreeSet: 16 more
  if(c == "TreeMap")
    return 48 + 40 * k;
  if(c == "TreeSet")
    return 64 + 40 * k;
  // ArrayList: 24 bytes, an array of 10 slots (56 bytes) at the first add
  // (measured: 24 without the shared empty array, 80 with 1 to 3 items)
  if(c == "ArrayList")
    return k == 0 ? 24 : 24 + array_bytes(10);
  // CopyOnWriteArrayList: 24 bytes, its lock (16) and an exact array
  // (measured: 56, 64 with 1 item, 72 with 3)
  if(c == "CopyOnWriteArrayList")
    return 40 + array_bytes(k);
  // Vector: 32 bytes and an array of 10 slots from the start
  if(c == "Vector")
    return 32 + array_bytes(10);
  // LinkedList: 32 bytes, nodes of 24 (measured: 32)
  if(c == "LinkedList")
    return 32 + 24 * k;
  // ArrayDeque: 24 bytes and an array of 17 slots from the start
  if(c == "ArrayDeque")
    return 24 + array_bytes(17);
  return 0;
}

/// \return true for map classes
bool map_class(const std::string &c)
{
  return c.find("Map") != std::string::npos || c == "Hashtable";
}

/// The bytes of the smallest replacement of a collection with \p k items:
/// nothing (allocated when first needed) for k = 0, else an exact array of
/// the items (two slots per entry of a map).
std::size_t compact_bytes(const std::string &c, std::size_t k)
{
  if(k == 0)
    return 0;
  return array_bytes(map_class(c) ? 2 * k : k);
}

/// The items per inner collection for which the nested rule states its
/// saving (application S of Mitchell and Sevitsky, OOPSLA 2007: 4 to 5).
const std::size_t nested_items = 4;

/// The saving per value of replacing inner collections of class \p c with
/// nested_items items by exact arrays (measured with HashSet: 82.1 bytes per
/// value against 22.1 with arrays, the outer map included in both).
double nested_saving(const std::string &c)
{
  const std::size_t inner = collection_bytes(c, nested_items);
  const std::size_t compact = compact_bytes(c, nested_items);
  return inner > compact ? static_cast<double>(inner - compact) / nested_items
                         : 0;
}

/// \return the bytes of the boxed object of class \p c (short name)
std::size_t box_bytes(const std::string &c)
{
  return c == "Long" || c == "Double" ? 24 : 16;
}

/// What a value comes from, through the locals of one function.
struct origint
{
  enum class kindt
  {
    /// `new C` (a `new_tmp` local): `name` is the class, `symbol` the local.
    ALLOCATION,
    /// `new T[n]`: `symbol` is the `newarray_tmp` local.
    ARRAY,
    /// The result of a call.
    CALL,
    /// A field of an object.
    FIELD,
    /// A static field: `name` is the symbol.
    STATIC,
    PARAMETER,
    NULL_VALUE,
    /// A primitive constant or a string literal.
    CONSTANT,
    OTHER
  };
  kindt kind = kindt::OTHER;
  std::string name;
  irep_idt symbol;
  goto_programt::const_targett call;
  perf_fieldt field;
};

/// One use of a collection or object (perf_jvm_memoryt::uses).
enum class uset
{
  /// The first argument of a call: the call's receiver.
  RECEIVER,
  /// Another argument of a call that may keep it.
  ARGUMENT,
  /// Copied into a local.
  COPY,
  /// Stored into a field, an array or a static field.
  STORE,
  RETURN,
  /// Read without passing it on: its size, a null test, a class test.
  READ
};

struct use_recordt
{
  uset kind;
  goto_programt::const_targett at;
  /// COPY: the local; RECEIVER and ARGUMENT: the callee.
  irep_idt name;
  /// RECEIVER and ARGUMENT: the index of the argument.
  std::size_t argument = 0;
};

/// How a collection outlives the function that fills it
/// (jm_analysist::retention).
struct retentiont
{
  /// How it outlives the function, if it does: "the field C.f", "a local
  /// collection stored by ...".
  std::optional<std::string> kept;
  /// Otherwise, for a local that is returned or passed on: how, and why that
  /// does not keep it ("returned by f (C.java:10); no caller in the model
  /// stores it"); empty for a local that is neither.
  std::string passed;
};

/// The facts of one function that the rules need.
struct functiont
{
  irep_idt id;
  const goto_programt *body = nullptr;
  std::map<irep_idt, std::vector<goto_programt::const_targett>> definitions;
  std::unique_ptr<natural_loopst> loops;
  /// The innermost loop header of each instruction in a loop.
  std::map<
    goto_programt::const_targett,
    goto_programt::const_targett,
    goto_programt::target_less_than>
    innermost;
};

/// The J-M rules on one lowered JVM model (perf_jvm_memory_candidates).
class jm_analysist
{
public:
  /// \param goto_model: the lowered model
  /// \param exported: its public and protected methods
  /// \param recall: also report the candidates of low confidence
  jm_analysist(
    const goto_modelt &goto_model,
    const std::set<irep_idt> &exported,
    bool recall)
    : goto_model(goto_model),
      ns(goto_model.symbol_table),
      exported(exported),
      recall(recall)
  {
  }

  /// \return the candidates of the model, by function
  std::map<irep_idt, std::vector<perf_jm_candidatet>> operator()();

private:
  const goto_modelt &goto_model;
  const namespacet ns;
  const std::set<irep_idt> &exported;
  const bool recall;
  std::map<irep_idt, functiont> functions;
  std::map<irep_idt, std::vector<perf_jm_candidatet>> result;

  /// A table call and where it is.
  struct sitet
  {
    functiont *function;
    goto_programt::const_targett at;
    table_callt call;
    std::vector<origint> receiver;
  };
  std::vector<sitet> sites;
  /// The indices into `sites` of the sites of each function.
  std::map<const functiont *, std::vector<std::size_t>> function_sites;
  /// The classes stored into each field (allocations; `?` for anything
  /// else that is not null).
  std::map<perf_fieldt, std::set<std::string>> field_stores;
  /// Collections allocated with their default capacity in a constructor and
  /// stored into a field of the object: field -> (class, constructor site).
  std::map<perf_fieldt, std::pair<std::string, goto_programt::const_targett>>
    constructor_fields;
  /// The classes whose constructors allocate such fields.
  std::map<std::string, std::set<perf_fieldt>> per_object_classes;

  /// \return the facts of the function \p id (computed on first use)
  functiont &function(const irep_idt &id);
  /// Compute the loops of \p f and the innermost loop of each instruction
  /// (loops whose back edge is never taken are not loops).
  void compute_loops(functiont &f);
  /// \return true if \p t is in a loop of \p f
  bool in_loop(functiont &f, goto_programt::const_targett t);
  /// \return the header of the innermost loop of \p f that contains \p t
  std::optional<goto_programt::const_targett>
  innermost(functiont &f, goto_programt::const_targett t);
  /// Add to \p out what \p expr may come from in \p f, following the
  /// definitions of locals up to a depth of 6.
  void origins(
    const functiont &f,
    const exprt &expr,
    std::size_t depth,
    std::vector<origint> &out) const;
  /// \return the origin of \p expr if it has one other than null
  std::optional<origint>
  single_origin(const functiont &f, const exprt &expr) const;
  /// \return true if every value that \p expr may come from in \p f is a
  ///   constant: a primitive constant, a string literal, null, a box of a
  ///   constant (`Integer.valueOf(65)`, `new Integer(65)`) or a constant
  ///   formatted as text (`String.valueOf(8211)`); \p depth bounds the
  ///   nesting of calls followed
  bool
  constant_item(const functiont &f, const exprt &expr, std::size_t depth) const;
  /// \return true if the box \p o (an origin of rule box) is provably one of
  ///   the cached boxes of `Integer.valueOf`, `Short.valueOf` or
  ///   `Long.valueOf` (-128 to 127): its value is a constant in that range,
  ///   a byte or a boolean, or bounded above (cached_bound) on every path to
  ///   the call in \p f
  bool cached(const functiont &f, const origint &o) const;
  /// \return \p expr with typecasts stripped, as a key for comparisons:
  ///   a field of an object (`(*p).version`) and the result of a call of a
  ///   getter of the model that returns that field (`p.version()`, a
  ///   record's accessor) give the same key
  exprt value_key(const functiont &f, const exprt &expr) const;
  /// \return true if \p condition implies that \p value (a value_key) is
  ///   at most a constant below 128 or the Java release of the runtime
  ///   (`Runtime.version().feature()`, `major()`, or a method named
  ///   `...RuntimeMajorVersion`, as Tomcat's JreCompat has)
  bool cached_bound(
    const functiont &f,
    const exprt &condition,
    const exprt &value) const;
  /// The uses of the values for which \p is_root holds in \p f, following
  /// copies into locals.
  std::vector<use_recordt> uses(
    const functiont &f,
    const std::function<bool(const exprt &)> &is_root) const;
  /// Add a READ use at \p at to \p out for each subexpression of \p expr
  /// for which \p is_root holds.
  void walk_uses(
    const exprt &expr,
    const std::function<bool(const exprt &)> &is_root,
    goto_programt::const_targett at,
    std::vector<use_recordt> &out) const;
  /// The uses of the fields \p fields in all functions, following copies
  /// into locals.
  std::map<perf_fieldt, std::vector<std::pair<const functiont *, use_recordt>>>
  field_uses(const std::set<perf_fieldt> &fields) const;
  /// \return a description of how the uses \p records pass the value out
  ///   of the code that is analysed, if they do
  std::optional<std::string>
  escape(const functiont &f, const std::vector<use_recordt> &records) const;
  /// \return how the collection with \p receiver origins outlives the
  ///   function, if it does: a field, a static field, a parameter, a call's
  ///   result, a local stored into a field, an array or another collection,
  ///   or a local that is returned to a caller that stores it or passed to
  ///   a callee that stores it (one call away); else how the local is
  ///   returned or passed on, if it is
  retentiont
  retention(const functiont &f, const std::vector<origint> &receiver) const;
  /// \return how the uses \p records of a value in \p f store it into a
  ///   field, an array, a static field or a collection, if one does
  ///   ("stored by f (C.java:10)"; with \p callee, "which stores it
  ///   (C.java:10)")
  std::optional<std::string> stored(
    const functiont &f,
    const std::vector<use_recordt> &records,
    bool callee = false) const;
  /// \return how a caller in the model stores the value that \p callee
  ///   returns, if one does
  std::optional<std::string> stored_by_caller(const irep_idt &callee) const;
  /// \return how the callee of \p record (a RECEIVER or ARGUMENT use of a
  ///   call that is not a table operation) stores its argument, if it has a
  ///   body in the model and does
  std::optional<std::string> stored_by_callee(const use_recordt &record) const;
  /// Record the calls of each function (callers).
  void scan_calls();
  /// The calls of each function of the model: callee -> (caller, call).
  std::map<
    irep_idt,
    std::vector<std::pair<const functiont *, goto_programt::const_targett>>>
    callers;

  /// Record the classes stored into fields (field_stores) and the
  /// collections that constructors allocate into fields of their object
  /// (constructor_fields, per_object_classes).
  void scan_stores();
  /// Record the calls of table operations and their receivers (sites).
  void scan_sites();
  /// The rules box, nested, tuple and number-text at \p site.
  void item_rules(sitet &site);
  /// The rule linked-list.
  void linked_lists();
  /// The rule per-object.
  void per_object();
  /// A bound on the items of a loop that the input format sets.
  struct input_boundt
  {
    /// The largest trip count: 65,535 or 255.
    std::size_t items;
    /// The read, `readUnsignedShort at C.java:10`.
    std::string read;
  };
  /// \return the bound of the innermost loop of \p site in \p f, if an
  ///   exit condition of the loop compares with a local or a field whose
  ///   values in \p f all come from `readUnsignedShort` (at most 65,535) or
  ///   `readUnsignedByte` (255) calls
  std::optional<input_boundt>
  input_bound(functiont &f, goto_programt::const_targett site);
  /// \return the bound of \p read, a value read by `readUnsignedShort`
  ///   or `readUnsignedByte` in \p f, if it is one
  std::optional<input_boundt>
  unsigned_read(const functiont &f, const exprt &read) const;
  /// \return how a holder keeps one object per iteration of the innermost
  ///   loop of \p allocation in \p f, the allocation of the local
  ///   \p object, if one does: in that loop, the object (or a copy) is
  ///   inserted into a collection, stored into an array, stored into a field
  ///   of an object allocated in the same loop, passed to a method that
  ///   may keep it, or receives a call of a method of the model (its
  ///   constructor included) that passes it on (passes_on_this); not if it
  ///   is only assigned to locals, stored into fields
  ///   of other objects or static fields (overwritten in each iteration),
  ///   returned or used otherwise
  std::optional<std::string> per_iteration_holder(
    functiont &f,
    goto_programt::const_targett allocation,
    const irep_idt &object);
  /// \return how the method \p method of the model passes its object
  ///   (`this`) on, if it does: stores it into a field, an array or a
  ///   collection, or passes it to a method other than a table operation or
  ///   a constructor (`parent.addStep(this)`; a constructor that receives
  ///   it builds a part of the object, `new Helper(this)`); returning it
  ///   does not count
  std::optional<std::string> passes_on_this(const irep_idt &method) const;

  /// \return a candidate of rule \p rule at \p at in \p f, for a
  ///   collection with origins \p receiver, with \p bytes per item against
  ///   \p alternative for the replacement; \p structure and
  ///   \p alternative_text describe both
  perf_jm_candidatet make_candidate(
    functiont &f,
    goto_programt::const_targett at,
    const std::string &rule,
    const std::vector<origint> &receiver,
    double bytes,
    double alternative,
    const std::string &structure,
    const std::string &alternative_text);
  /// Add \p candidate of \p f to the result, unless \p f is a static
  /// initialiser.
  void add(functiont &f, perf_jm_candidatet candidate);
  /// Add \p candidate of \p f to the result (add), unless a candidate of
  /// the same rule, function, collection (\p receiver, receiver_key) and
  /// innermost loop (or none) is there: then count its site there.
  void add_grouped(
    functiont &f,
    perf_jm_candidatet candidate,
    const std::string &receiver);
  /// \return a text that identifies the collection with origins
  ///   \p receiver within one function
  std::string receiver_key(const std::vector<origint> &receiver) const;
  /// Add the number and the locations of their sites to the candidates of
  /// add_grouped that stand for more than one site.
  void finish_groups();
  /// A candidate of add_grouped: its index in `result` and the locations of
  /// the sites it stands for.
  struct groupt
  {
    std::size_t index;
    std::vector<std::string> sites;
  };
  /// The candidates of add_grouped by function and key (rule, collection,
  /// loop).
  std::map<std::pair<irep_idt, std::string>, groupt> groups;
  /// \return the file and line of \p t
  std::string location_text(goto_programt::const_targett t) const;
  /// \return the pretty name of the function \p id
  std::string pretty(const irep_idt &id) const;
  /// \return \p field as `Class.member`
  std::string field_text(const perf_fieldt &field) const;
};

functiont &jm_analysist::function(const irep_idt &id)
{
  auto entry = functions.find(id);
  if(entry != functions.end())
    return entry->second;
  functiont &f = functions[id];
  f.id = id;
  f.body = &goto_model.goto_functions.function_map.at(id).body;
  forall_goto_program_instructions(it, *f.body)
  {
    if(it->is_assign() && it->assign_lhs().id() == ID_symbol)
      f.definitions[to_symbol_expr(it->assign_lhs()).identifier()].push_back(
        it);
    else if(it->is_function_call() && it->call_lhs().id() == ID_symbol)
      f.definitions[to_symbol_expr(it->call_lhs()).identifier()].push_back(it);
  }
  return f;
}

void jm_analysist::compute_loops(functiont &f)
{
  if(f.loops != nullptr)
    return;
  f.loops = std::make_unique<natural_loopst>();
  (*f.loops)(*f.body);
  for(const auto &loop : f.loops->loop_map)
  {
    // a loop whose back edge is never taken (`do { } while(false)`) is not a
    // loop
    bool iterates = false;
    for(const auto &t : loop.second)
    {
      iterates |= t->is_goto() && t->get_target() == loop.first &&
                  !t->condition().is_false();
    }
    if(!iterates)
      continue;
    for(const auto &t : loop.second)
    {
      auto entry = f.innermost.find(t);
      if(
        entry == f.innermost.end() ||
        f.loops->loop_map.at(entry->second).size() > loop.second.size())
      {
        f.innermost[t] = loop.first;
      }
    }
  }
}

bool jm_analysist::in_loop(functiont &f, goto_programt::const_targett t)
{
  compute_loops(f);
  return f.innermost.count(t) != 0;
}

std::optional<goto_programt::const_targett>
jm_analysist::innermost(functiont &f, goto_programt::const_targett t)
{
  compute_loops(f);
  const auto entry = f.innermost.find(t);
  if(entry == f.innermost.end())
    return {};
  return entry->second;
}

void jm_analysist::origins(
  const functiont &f,
  const exprt &expr,
  std::size_t depth,
  std::vector<origint> &out) const
{
  const exprt &e = strip(expr);
  origint o;
  if(e.is_constant() && e.type().id() == ID_pointer)
  {
    o.kind = origint::kindt::NULL_VALUE;
    out.push_back(o);
    return;
  }
  if(e.is_constant() || string_literal(e))
  {
    o.kind = origint::kindt::CONSTANT;
    out.push_back(o);
    return;
  }
  if(e.id() == ID_member)
  {
    const auto field = perf_member_field(e, ns);
    if(field.has_value())
    {
      o.kind = origint::kindt::FIELD;
      o.field = *field;
    }
    out.push_back(o);
    return;
  }
  if(e.id() != ID_symbol)
  {
    out.push_back(o);
    return;
  }
  const irep_idt &id = to_symbol_expr(e).identifier();
  const std::string &name = id2string(id);
  const symbolt *symbol = goto_model.symbol_table.lookup(id);
  if(name.find("::new_tmp") != std::string::npos)
  {
    o.kind = origint::kindt::ALLOCATION;
    o.name = pointed_class(e.type());
    o.symbol = id;
    out.push_back(o);
    return;
  }
  if(name.find("::newarray_tmp") != std::string::npos)
  {
    o.kind = origint::kindt::ARRAY;
    o.symbol = id;
    out.push_back(o);
    return;
  }
  if(symbol != nullptr && symbol->is_parameter)
  {
    o.kind = origint::kindt::PARAMETER;
    o.symbol = id;
    out.push_back(o);
    return;
  }
  if(symbol != nullptr && symbol->is_static_lifetime)
  {
    o.kind = origint::kindt::STATIC;
    o.symbol = id;
    o.name = name;
    out.push_back(o);
    return;
  }
  const auto d = f.definitions.find(id);
  if(d == f.definitions.end() || depth > 6)
  {
    out.push_back(o);
    return;
  }
  for(const auto &definition : d->second)
  {
    if(definition->is_assign())
      origins(f, definition->assign_rhs(), depth + 1, out);
    else
    {
      origint call;
      call.kind = origint::kindt::CALL;
      call.call = definition;
      out.push_back(call);
    }
  }
}

std::optional<origint>
jm_analysist::single_origin(const functiont &f, const exprt &expr) const
{
  std::vector<origint> all;
  origins(f, expr, 0, all);
  std::optional<origint> result;
  for(const auto &o : all)
  {
    if(o.kind == origint::kindt::NULL_VALUE)
      continue;
    if(result.has_value())
      return {};
    result = o;
  }
  return result;
}

void jm_analysist::walk_uses(
  const exprt &expr,
  const std::function<bool(const exprt &)> &is_root,
  goto_programt::const_targett at,
  std::vector<use_recordt> &out) const
{
  if(is_root(strip(expr)))
  {
    out.push_back({uset::READ, at, irep_idt{}});
    return;
  }
  for(const auto &operand : expr.operands())
    walk_uses(operand, is_root, at, out);
}

std::vector<use_recordt> jm_analysist::uses(
  const functiont &f,
  const std::function<bool(const exprt &)> &is_root) const
{
  std::vector<use_recordt> out;
  std::set<irep_idt> copies;
  std::function<bool(const exprt &)> root_or_copy = [&](const exprt &e)
  {
    return is_root(e) || (e.id() == ID_symbol &&
                          copies.count(to_symbol_expr(e).identifier()) != 0);
  };
  // two rounds: the copies found in the first are roots in the second
  for(std::size_t round = 0; round < 2; ++round)
  {
    out.clear();
    forall_goto_program_instructions(it, *f.body)
    {
      if(it->is_function_call())
      {
        const auto &arguments = it->call_arguments();
        for(std::size_t i = 0; i < arguments.size(); ++i)
        {
          if(root_or_copy(strip(arguments[i])))
          {
            out.push_back(
              {i == 0 ? uset::RECEIVER : uset::ARGUMENT,
               it,
               callee_of(*it),
               i});
          }
          else
            walk_uses(arguments[i], root_or_copy, it, out);
        }
        if(it->call_lhs().is_not_nil() && it->call_lhs().id() != ID_symbol)
          walk_uses(it->call_lhs(), root_or_copy, it, out);
      }
      else if(it->is_assign())
      {
        const exprt &lhs = it->assign_lhs();
        const exprt &rhs = strip(it->assign_rhs());
        if(root_or_copy(rhs))
        {
          if(lhs.id() == ID_symbol)
          {
            const symbolt *s =
              goto_model.symbol_table.lookup(to_symbol_expr(lhs).identifier());
            if(s != nullptr && !s->is_static_lifetime)
            {
              copies.insert(to_symbol_expr(lhs).identifier());
              out.push_back({uset::COPY, it, to_symbol_expr(lhs).identifier()});
              continue;
            }
          }
          out.push_back({uset::STORE, it, irep_idt{}});
          continue;
        }
        walk_uses(it->assign_rhs(), root_or_copy, it, out);
        if(lhs.id() != ID_symbol)
          walk_uses(lhs, root_or_copy, it, out);
      }
      else if(it->is_set_return_value())
      {
        if(root_or_copy(strip(it->return_value())))
          out.push_back({uset::RETURN, it, irep_idt{}});
      }
      else if(it->has_condition())
        walk_uses(it->condition(), root_or_copy, it, out);
    }
  }
  return out;
}

std::map<perf_fieldt, std::vector<std::pair<const functiont *, use_recordt>>>
jm_analysist::field_uses(const std::set<perf_fieldt> &fields) const
{
  std::map<perf_fieldt, std::vector<std::pair<const functiont *, use_recordt>>>
    result;
  if(fields.empty())
    return result;
  for(const auto &entry : functions)
  {
    const functiont &f = entry.second;
    // the fields that the function mentions
    std::set<perf_fieldt> mentioned;
    forall_goto_program_instructions(it, *f.body)
    {
      it->apply(
        [&](const exprt &top)
        {
          for(auto e = top.depth_cbegin(); e != top.depth_cend(); ++e)
          {
            if(e->id() != ID_member)
              continue;
            const auto field = perf_member_field(*e, ns);
            if(field.has_value() && fields.count(*field) != 0)
              mentioned.insert(*field);
          }
        });
    }
    for(const auto &field : mentioned)
    {
      const auto records = uses(
        f,
        [&](const exprt &e)
        {
          if(e.id() != ID_member)
            return false;
          const auto g = perf_member_field(e, ns);
          return g.has_value() && *g == field;
        });
      for(const auto &record : records)
        result[field].emplace_back(&f, record);
    }
  }
  return result;
}

std::optional<std::string> jm_analysist::escape(
  const functiont &f,
  const std::vector<use_recordt> &records) const
{
  for(const auto &record : records)
  {
    switch(record.kind)
    {
    case uset::RECEIVER:
    case uset::COPY:
    case uset::READ:
      break;
    case uset::RETURN:
      return "returned by " + pretty(f.id) + " (" + location_text(record.at) +
             ")";
    case uset::STORE:
      return "stored by " + pretty(f.id) + " (" + location_text(record.at) +
             ")";
    case uset::ARGUMENT:
    {
      // operations of the table that read the argument (addAll, containsAll,
      // removeAll) and JDK constructors that copy a collection do not keep it
      if(const auto call = table_call(*record.at, ns))
      {
        if(
          call->operation.kind != perf_rust_opt::PUSH &&
          call->operation.kind != perf_rust_opt::INSERT)
        {
          break;
        }
        return "stored into " + article(call->kind) + " (" + call->method +
               ", " + location_text(record.at) + ")";
      }
      const auto method = split_method(id2string(record.name));
      if(
        method.has_value() && method->name == "<init>" &&
        method->parameters == "(Ljava/util/Collection;)" &&
        collection_class(method->class_name))
      {
        break;
      }
      return "passed to " + pretty(record.name) + " (" +
             location_text(record.at) + ")";
    }
    }
  }
  return {};
}

std::optional<std::string> jm_analysist::stored(
  const functiont &f,
  const std::vector<use_recordt> &records,
  bool callee) const
{
  for(const auto &record : records)
  {
    if(record.kind == uset::STORE)
    {
      return (callee ? std::string{"which stores it"}
                     : "stored by " + pretty(f.id)) +
             " (" + location_text(record.at) + ")";
    }
    if(record.kind != uset::ARGUMENT)
      continue;
    const auto call = table_call(*record.at, ns);
    if(
      call.has_value() && (call->operation.kind == perf_rust_opt::PUSH ||
                           call->operation.kind == perf_rust_opt::INSERT))
    {
      return std::string{callee ? "which stores it into " : "stored into "} +
             article(call->kind) + " (" + call->method + ", " +
             location_text(record.at) + ")";
    }
  }
  return {};
}

std::optional<std::string>
jm_analysist::stored_by_caller(const irep_idt &callee) const
{
  const auto calls = callers.find(callee);
  if(calls == callers.end())
    return {};
  for(const auto &call : calls->second)
  {
    const exprt &lhs = call.second->call_lhs();
    if(lhs.is_nil())
      continue;
    if(lhs.id() != ID_symbol)
    {
      return "stored by " + pretty(call.first->id) + " (" +
             location_text(call.second) + ")";
    }
    const irep_idt result = to_symbol_expr(lhs).identifier();
    const auto records = uses(
      *call.first,
      [&result](const exprt &e) {
        return e.id() == ID_symbol && to_symbol_expr(e).identifier() == result;
      });
    if(const auto how = stored(*call.first, records))
      return how;
  }
  return {};
}

std::optional<std::string>
jm_analysist::stored_by_callee(const use_recordt &record) const
{
  const auto callee = functions.find(record.name);
  const auto body = goto_model.goto_functions.function_map.find(record.name);
  if(
    callee == functions.end() ||
    body == goto_model.goto_functions.function_map.end() ||
    record.argument >= body->second.parameter_identifiers.size())
  {
    return {};
  }
  const irep_idt parameter =
    body->second.parameter_identifiers[record.argument];
  const auto records = uses(
    callee->second,
    [&parameter](const exprt &e) {
      return e.id() == ID_symbol && to_symbol_expr(e).identifier() == parameter;
    });
  return stored(callee->second, records, true);
}

void jm_analysist::scan_calls()
{
  for(const auto &entry : functions)
  {
    forall_goto_program_instructions(it, *entry.second.body)
    {
      if(it->is_function_call())
        callers[callee_of(*it)].emplace_back(&entry.second, it);
    }
  }
}

retentiont jm_analysist::retention(
  const functiont &f,
  const std::vector<origint> &receiver) const
{
  retentiont result;
  if(receiver.size() != 1)
  {
    result.kept = "of unknown origin";
    return result;
  }
  const origint &o = receiver.front();
  switch(o.kind)
  {
  case origint::kindt::FIELD:
    result.kept = "the field " + field_text(o.field);
    return result;
  case origint::kindt::STATIC:
    result.kept = "the static field " + o.name;
    return result;
  case origint::kindt::PARAMETER:
    result.kept = "passed in by the caller";
    return result;
  case origint::kindt::CALL:
    result.kept = "returned by a call";
    return result;
  case origint::kindt::ALLOCATION:
  {
    const irep_idt symbol = o.symbol;
    const auto records = uses(
      f,
      [&symbol](const exprt &e) {
        return e.id() == ID_symbol && to_symbol_expr(e).identifier() == symbol;
      });
    if(const auto how = stored(f, records))
    {
      result.kept = "a local collection " + *how;
      return result;
    }
    // returned or passed on: kept if the caller or the callee stores it
    for(const auto &record : records)
    {
      const std::string where = " (" + location_text(record.at) + ")";
      if(record.kind == uset::RETURN)
      {
        if(const auto how = stored_by_caller(f.id))
        {
          result.kept = "a local collection returned by " + pretty(f.id) +
                        where + " and " + *how;
          return result;
        }
        if(result.passed.empty())
        {
          result.passed = "returned by " + pretty(f.id) + where +
                          "; no caller in the model stores it";
        }
      }
      else if(
        (record.kind == uset::ARGUMENT || record.kind == uset::RECEIVER) &&
        !table_call(*record.at, ns).has_value())
      {
        if(const auto how = stored_by_callee(record))
        {
          result.kept = "a local collection passed to " + pretty(record.name) +
                        where + ", " + *how;
          return result;
        }
        const auto method = split_method(id2string(record.name));
        const bool copied = method.has_value() && method->name == "<init>" &&
                            method->parameters == "(Ljava/util/Collection;)" &&
                            collection_class(method->class_name);
        if(record.kind == uset::ARGUMENT && !copied && result.passed.empty())
        {
          result.passed = "passed to " + pretty(record.name) + where +
                          ", which does not store it in the model";
        }
      }
    }
    return result;
  }
  case origint::kindt::ARRAY:
  case origint::kindt::NULL_VALUE:
  case origint::kindt::CONSTANT:
  case origint::kindt::OTHER:
    break;
  }
  result.kept = "of unknown origin";
  return result;
}

std::string jm_analysist::location_text(goto_programt::const_targett t) const
{
  const source_locationt &l = t->source_location();
  std::string text = id2string(l.get_file());
  if(!l.get_line().empty())
    text += ":" + id2string(l.get_line());
  return text.empty() ? "unknown location" : text;
}

std::string jm_analysist::pretty(const irep_idt &id) const
{
  const symbolt *symbol = goto_model.symbol_table.lookup(id);
  return symbol != nullptr && !symbol->pretty_name.empty()
           ? id2string(symbol->pretty_name)
           : id2string(id);
}

std::string jm_analysist::field_text(const perf_fieldt &field) const
{
  std::string tag = id2string(field.tag);
  if(tag.compare(0, 6, "java::") == 0)
    tag = tag.substr(6);
  return tag + "." + id2string(field.member);
}

void jm_analysist::scan_stores()
{
  for(const auto &entry : goto_model.goto_functions.function_map)
  {
    if(!entry.second.body_available())
      continue;
    const symbolt *symbol = goto_model.symbol_table.lookup(entry.first);
    if(symbol == nullptr || symbol->mode != ID_java)
      continue;
    functiont &f = function(entry.first);
    const auto method = split_method(id2string(entry.first));
    const bool constructor = method.has_value() && method->name == "<init>";
    forall_goto_program_instructions(it, *f.body)
    {
      if(!it->is_assign() || it->assign_lhs().id() != ID_member)
        continue;
      const exprt &lhs = it->assign_lhs();
      if(lhs.type().id() != ID_pointer)
        continue;
      const auto field = perf_member_field(lhs, ns);
      if(!field.has_value())
        continue;
      const auto o = single_origin(f, it->assign_rhs());
      if(o.has_value() && o->kind == origint::kindt::NULL_VALUE)
        continue;
      std::vector<origint> all;
      origins(f, it->assign_rhs(), 0, all);
      bool any = false;
      for(const auto &value : all)
      {
        if(value.kind == origint::kindt::NULL_VALUE)
          continue;
        any = true;
        field_stores[*field].insert(
          value.kind == origint::kindt::ALLOCATION ? value.name : "?");
      }
      if(!any)
        continue;
      // a collection with its default capacity, stored into a field of the
      // object that the constructor initialises
      const exprt &object = to_member_expr(lhs).compound();
      const bool of_this =
        object.id() == ID_dereference &&
        strip(to_dereference_expr(object).pointer()).id() == ID_symbol &&
        id2string(to_symbol_expr(strip(to_dereference_expr(object).pointer()))
                    .identifier())
            .find("::this") != std::string::npos;
      if(
        !constructor || !of_this || !o.has_value() ||
        o->kind != origint::kindt::ALLOCATION || !collection_class(o->name))
      {
        continue;
      }
      // the constructor of the collection: the default one only
      bool default_capacity = false;
      forall_goto_program_instructions(call, *f.body)
      {
        if(
          call->is_function_call() && !call->call_arguments().empty() &&
          strip(call->call_arguments().front()).id() == ID_symbol &&
          to_symbol_expr(strip(call->call_arguments().front())).identifier() ==
            o->symbol)
        {
          const auto init = split_method(id2string(callee_of(*call)));
          default_capacity = init.has_value() && init->name == "<init>" &&
                             init->parameters == "()";
          break;
        }
      }
      if(!default_capacity)
        continue;
      constructor_fields[*field] = {o->name, it};
      per_object_classes[method->class_name].insert(*field);
    }
  }
}

void jm_analysist::scan_sites()
{
  for(auto &entry : functions)
  {
    functiont &f = entry.second;
    forall_goto_program_instructions(it, *f.body)
    {
      auto call = table_call(*it, ns);
      if(!call.has_value() || it->call_arguments().empty())
        continue;
      sitet site{&f, it, *call, {}};
      origins(f, it->call_arguments().front(), 0, site.receiver);
      site.receiver.erase(
        std::remove_if(
          site.receiver.begin(),
          site.receiver.end(),
          [](const origint &o)
          { return o.kind == origint::kindt::NULL_VALUE; }),
        site.receiver.end());
      function_sites[&f].push_back(sites.size());
      sites.push_back(std::move(site));
    }
  }
}

perf_jm_candidatet jm_analysist::make_candidate(
  functiont &f,
  goto_programt::const_targett at,
  const std::string &rule,
  const std::vector<origint> &receiver,
  double bytes,
  double alternative,
  const std::string &structure,
  const std::string &alternative_text)
{
  perf_jm_candidatet c;
  c.function = f.id;
  c.site = at;
  c.in_loop = in_loop(f, at);
  c.exported = exported.count(f.id) != 0;
  c.field =
    receiver.size() == 1 && (receiver.front().kind == origint::kindt::FIELD ||
                             receiver.front().kind == origint::kindt::STATIC);
  perf_findingt &record = c.record;
  record.finding_class = "J-M";
  record.pattern = rule;
  record.function = f.id;
  record.site_location = at->source_location();
  record.loop_location = at->source_location();
  record.work.kind = perf_workt::kindt::MEMORY;
  record.evidence = perf_evidencet::PROVEN;
  const retentiont retained = retention(f, receiver);
  json_objectt details;
  details["rule"] = json_stringt{rule};
  details["structure"] = json_stringt{structure};
  details["alternative"] = json_stringt{alternative_text};
  auto number = [](double value)
  {
    std::ostringstream text;
    text << std::fixed << std::setprecision(1) << value;
    return json_numbert{text.str()};
  };
  details["bytesPerItem"] = number(bytes);
  details["alternativeBytesPerItem"] = number(alternative);
  details["savingPerItem"] = number(bytes - alternative);
  details["retained"] =
    retained.kept.has_value() ? json_stringt{*retained.kept} : json_stringt{""};
  details["costModel"] = json_stringt{cost_model};
  record.details = std::move(details);
  if(!retained.kept.has_value())
  {
    record.notes.push_back(
      retained.passed.empty()
        ? "the collection is a local that does not outlive " + pretty(f.id) +
            ": the bytes are held only while it runs"
        : "the collection is a local " + retained.passed +
            ": the bytes are held only while the call runs");
    // only a collection that a field holds keeps its items beyond the call
    // that stores them
    record.not_large =
      "the collection is a local of " + pretty(f.id) +
      " that no field holds (directly or one call away): its items are those "
      "of one call";
  }
  else
    record.notes.push_back("the collection is " + *retained.kept);
  // a count of a binary format bounds the items of the loop
  if(const auto bound = c.in_loop ? input_bound(f, at) : std::nullopt)
  {
    const double saved =
      static_cast<double>(bound->items) * (bytes - alternative);
    std::ostringstream text;
    text << "the loop runs at most " << bound->items
         << " times: its trip count is an unsigned value read from the "
            "input ("
         << bound->read << "), so the structure holds at most " << bound->items
         << " items of this site, " << std::fixed << std::setprecision(1)
         << (saved >= 1e6 ? saved / 1e6 : saved / 1e3)
         << (saved >= 1e6 ? " MB" : " KB") << " saved at most";
    record.notes.push_back(text.str());
    json_objectt &d = to_json_object(record.details);
    d["maxItems"] = json_numbert{std::to_string(bound->items)};
    d["maxBytesSaved"] = number(saved);
  }
  return c;
}

void jm_analysist::add(functiont &f, perf_jm_candidatet candidate)
{
  // a static initialiser runs once: its loops fill constant tables (the
  // values of an enumeration), not items of the input
  const auto method = split_method(id2string(f.id));
  if(
    method.has_value() &&
    (method->name == "<clinit>" || method->name == "<clinit_wrapper>"))
  {
    return;
  }
  result[f.id].push_back(std::move(candidate));
}

void jm_analysist::add_grouped(
  functiont &f,
  perf_jm_candidatet candidate,
  const std::string &receiver)
{
  const auto loop = innermost(f, candidate.site);
  const std::string key =
    candidate.record.pattern + "|" + receiver + "|" +
    (loop.has_value() ? std::to_string((*loop)->location_number)
                      : std::string{"-"});
  const std::string site = location_text(candidate.site);
  const auto entry = groups.find({f.id, key});
  if(entry != groups.end())
  {
    entry->second.sites.push_back(site);
    return;
  }
  const auto existing = result.find(f.id);
  const std::size_t before =
    existing == result.end() ? 0 : existing->second.size();
  add(f, std::move(candidate));
  const auto added = result.find(f.id);
  if(added != result.end() && added->second.size() > before)
    groups.emplace(std::make_pair(f.id, key), groupt{before, {site}});
}

std::string
jm_analysist::receiver_key(const std::vector<origint> &receiver) const
{
  std::string key;
  for(const auto &o : receiver)
  {
    key += std::to_string(static_cast<int>(o.kind)) + ":";
    if(o.kind == origint::kindt::FIELD)
      key += field_text(o.field);
    else if(o.kind == origint::kindt::CALL)
      key += std::to_string(o.call->location_number);
    else
      key += id2string(o.symbol) + o.name;
    key += ";";
  }
  return key;
}

void jm_analysist::finish_groups()
{
  // the locations listed in a note
  const std::size_t listed = 10;
  for(const auto &entry : groups)
  {
    const groupt &group = entry.second;
    if(group.sites.size() < 2)
      continue;
    perf_jm_candidatet &candidate = result.at(entry.first.first)[group.index];
    std::string list;
    for(std::size_t i = 0; i < group.sites.size() && i < listed; ++i)
      list += (i == 0 ? "" : ", ") + group.sites[i];
    if(group.sites.size() > listed)
      list += ", ...";
    candidate.record.notes.push_back(
      std::to_string(group.sites.size()) + " sites of " +
      pretty(entry.first.first) + " store such items into this collection" +
      (candidate.in_loop ? " in this loop" : "") + ", reported once: " + list);
    to_json_object(candidate.record.details)["sites"] =
      json_numbert{std::to_string(group.sites.size())};
  }
}

/// \return the arguments of \p call that it stores as items, with their
///   role (element, key, value)
std::vector<std::pair<std::size_t, std::string>>
stored_arguments(const table_callt &call, std::size_t arguments)
{
  std::vector<std::pair<std::size_t, std::string>> result;
  const bool push = call.operation.kind == perf_rust_opt::PUSH ||
                    call.operation.kind == perf_rust_opt::INSERT;
  if(!push)
    return result;
  if(call.kind == "HashMap")
  {
    if(
      (call.method == "put" || call.method == "putIfAbsent" ||
       call.method == "merge") &&
      arguments >= 3)
    {
      result.emplace_back(1, "key");
      result.emplace_back(2, "value");
    }
    else if(
      (call.method == "computeIfAbsent" || call.method == "compute") &&
      arguments >= 2)
    {
      result.emplace_back(1, "key");
    }
    return result;
  }
  if(call.parameters == "(Ljava/lang/Object;)" && arguments >= 2)
    result.emplace_back(1, "element");
  else if(call.parameters == "(ILjava/lang/Object;)" && arguments >= 3)
    result.emplace_back(2, "element");
  // Vector.insertElementAt(item, index)
  else if(call.parameters == "(Ljava/lang/Object;I)" && arguments >= 3)
    result.emplace_back(1, "element");
  return result;
}

/// \return the class (short name) of the boxed number that \p o is, if it
///   is one: `Integer.valueOf(int)`, `Long.valueOf(String)`, `new Long(l)`
std::optional<std::string> boxed(const origint &o)
{
  static const std::set<std::string> boxes = {
    "java.lang.Integer",
    "java.lang.Long",
    "java.lang.Short",
    "java.lang.Float",
    "java.lang.Double"};
  if(o.kind == origint::kindt::ALLOCATION && boxes.count(o.name) != 0)
    return short_name(o.name);
  if(o.kind != origint::kindt::CALL)
    return {};
  const auto method = split_method(id2string(callee_of(*o.call)));
  if(
    method.has_value() && boxes.count(method->class_name) != 0 &&
    method->name == "valueOf" &&
    (method->parameters.size() == 3 ||
     method->parameters == "(Ljava/lang/String;)"))
  {
    return short_name(method->class_name);
  }
  return {};
}

/// \return a description of the number formatting that \p o is, if it is
///   one, and the bytes of the text and of the number it replaces
std::optional<std::pair<std::string, std::pair<double, double>>>
number_text(const origint &o)
{
  if(o.kind != origint::kindt::CALL)
    return {};
  const auto method = split_method(id2string(callee_of(*o.call)));
  if(!method.has_value())
    return {};
  const std::string &c = method->class_name;
  const std::string &n = method->name;
  const std::string &p = method->parameters;
  // 48 bytes for up to 8 characters (a String of 24 and a byte array of 24),
  // 56 for 9 to 16, against 16 for an Integer and 24 for a Long; a UUID's 36
  // characters take 80 bytes against 32 for the UUID
  const bool int_like = p == "(I)" || p == "(S)" || p == "(B)" || p == "(II)";
  const bool long_like = p == "(J)" || p == "(JI)";
  if(c == "java.lang.String" && n == "valueOf" && (int_like || long_like))
  {
    return std::make_pair(
      "String.valueOf" + p,
      std::make_pair(long_like ? 56 : 48, long_like ? 24 : 16));
  }
  if(
    (c == "java.lang.Integer" || c == "java.lang.Long" ||
     c == "java.lang.Short") &&
    (n == "toString" || n == "toHexString" || n == "toOctalString" ||
     n == "toBinaryString" || n == "toUnsignedString") &&
    (int_like || long_like || p == "()"))
  {
    const bool wide = long_like || (p == "()" && c == "java.lang.Long");
    return std::make_pair(
      short_name(c) + "." + n + p,
      std::make_pair(wide ? 56 : 48, wide ? 24 : 16));
  }
  if(
    (c == "java.lang.Double" || c == "java.lang.Float") && n == "toString" &&
    (p == "(D)" || p == "(F)" || p == "()"))
  {
    return std::make_pair(
      short_name(c) + "." + n + p,
      std::make_pair(56, c == "java.lang.Double" ? 24 : 16));
  }
  if(c == "java.util.UUID" && n == "toString" && p == "()")
    return std::make_pair(
      std::string{"UUID.toString()"}, std::make_pair(80, 32));
  if(
    c == "java.lang.invoke.StringConcatFactory" &&
    n.compare(0, 10, "makeConcat") == 0 &&
    (p == "(I)" || p == "(J)" || p == "(S)" || p == "(B)"))
  {
    return std::make_pair(
      std::string{"a concatenation of one number"},
      std::make_pair(p == "(J)" ? 56 : 48, p == "(J)" ? 24 : 16));
  }
  return {};
}

/// \return true for the box classes of the JDK
bool box_class(const std::string &c)
{
  static const std::set<std::string> classes = {
    "java.lang.Integer",
    "java.lang.Long",
    "java.lang.Short",
    "java.lang.Byte",
    "java.lang.Character",
    "java.lang.Boolean",
    "java.lang.Float",
    "java.lang.Double"};
  return classes.count(c) != 0;
}

bool jm_analysist::constant_item(
  const functiont &f,
  const exprt &expr,
  std::size_t depth) const
{
  if(depth > 3)
    return false;
  std::vector<origint> all;
  origins(f, expr, 0, all);
  for(const auto &o : all)
  {
    if(
      o.kind == origint::kindt::NULL_VALUE ||
      o.kind == origint::kindt::CONSTANT)
    {
      continue;
    }
    if(o.kind == origint::kindt::ALLOCATION && box_class(o.name))
    {
      // `new Integer(65)`: the arguments of its constructor are constants
      bool constructed = false;
      forall_goto_program_instructions(it, *f.body)
      {
        if(!it->is_function_call() || it->call_arguments().empty())
          continue;
        const exprt &object = strip(it->call_arguments().front());
        const auto init = split_method(id2string(callee_of(*it)));
        if(
          object.id() != ID_symbol ||
          to_symbol_expr(object).identifier() != o.symbol ||
          !init.has_value() || init->name != "<init>")
        {
          continue;
        }
        for(std::size_t i = 1; i < it->call_arguments().size(); ++i)
        {
          if(!constant_item(f, it->call_arguments()[i], depth + 1))
            return false;
        }
        constructed = true;
      }
      if(!constructed)
        return false;
      continue;
    }
    if(o.kind != origint::kindt::CALL)
      return false;
    // `Integer.valueOf(65)`, `String.valueOf(8211)`: the arguments (and the
    // receiver) are constants
    const auto method = split_method(id2string(callee_of(*o.call)));
    if(
      !method.has_value() ||
      !((box_class(method->class_name) && method->name == "valueOf") ||
        number_text(o).has_value()) ||
      o.call->call_arguments().empty())
    {
      return false;
    }
    for(const auto &argument : o.call->call_arguments())
    {
      if(!constant_item(f, argument, depth + 1))
        return false;
    }
  }
  return !all.empty();
}

exprt jm_analysist::value_key(const functiont &f, const exprt &expr) const
{
  const exprt &e = strip(expr);
  // the key of a field of an object: the object and the field's name
  auto field_key = [](const exprt &object, const irep_idt &member)
  {
    exprt key{"perf_jvm_memory_field"};
    key.add_to_operands(strip(object));
    key.set(ID_component_name, member);
    return key;
  };
  if(e.id() == ID_member && to_member_expr(e).compound().id() == ID_dereference)
  {
    return field_key(
      to_dereference_expr(to_member_expr(e).compound()).pointer(),
      to_member_expr(e).get_component_name());
  }
  if(e.id() != ID_symbol)
    return e;
  const auto o = single_origin(f, e);
  if(
    !o.has_value() || o->kind != origint::kindt::CALL ||
    o->call->call_arguments().size() != 1)
  {
    return e;
  }
  // a getter: its only result is a field of its object
  const auto getter =
    goto_model.goto_functions.function_map.find(callee_of(*o->call));
  if(
    getter == goto_model.goto_functions.function_map.end() ||
    !getter->second.body_available() ||
    getter->second.parameter_identifiers.size() != 1)
  {
    return e;
  }
  const irep_idt self = getter->second.parameter_identifiers.front();
  std::optional<irep_idt> member;
  forall_goto_program_instructions(it, getter->second.body)
  {
    if(!it->is_set_return_value())
      continue;
    const exprt &r = strip(it->return_value());
    if(
      r.id() != ID_member ||
      to_member_expr(r).compound().id() != ID_dereference ||
      strip(to_dereference_expr(to_member_expr(r).compound()).pointer()).id() !=
        ID_symbol ||
      to_symbol_expr(
        strip(to_dereference_expr(to_member_expr(r).compound()).pointer()))
          .identifier() != self ||
      (member.has_value() && *member != to_member_expr(r).get_component_name()))
    {
      return e;
    }
    member = to_member_expr(r).get_component_name();
  }
  if(!member.has_value())
    return e;
  return field_key(o->call->call_arguments().front(), *member);
}

bool jm_analysist::cached_bound(
  const functiont &f,
  const exprt &condition,
  const exprt &value) const
{
  if(condition.id() == ID_and)
  {
    for(const auto &operand : condition.operands())
    {
      if(cached_bound(f, operand, value))
        return true;
    }
    return false;
  }
  irep_idt relation = condition.id();
  const exprt *relation_expr = &condition;
  if(condition.id() == ID_not)
  {
    // the negation of a comparison is the opposite comparison
    relation_expr = &to_not_expr(condition).op();
    const irep_idt &negated = relation_expr->id();
    relation = negated == ID_gt   ? ID_le
               : negated == ID_ge ? ID_lt
               : negated == ID_lt ? ID_ge
               : negated == ID_le ? ID_gt
                                  : irep_idt{};
  }
  if(
    (relation != ID_le && relation != ID_lt && relation != ID_ge &&
     relation != ID_gt) ||
    relation_expr->operands().size() != 2)
  {
    return false;
  }
  const exprt lhs = value_key(f, relation_expr->operands()[0]);
  const exprt rhs = value_key(f, relation_expr->operands()[1]);
  const exprt *bound = nullptr;
  bool strict = false;
  if(lhs == value && (relation == ID_le || relation == ID_lt))
  {
    bound = &rhs;
    strict = relation == ID_lt;
  }
  else if(rhs == value && (relation == ID_ge || relation == ID_gt))
  {
    bound = &lhs;
    strict = relation == ID_gt;
  }
  if(bound == nullptr)
    return false;
  if(bound->is_constant())
  {
    const auto n = numeric_cast<mp_integer>(to_constant_expr(*bound));
    return n.has_value() && (strict ? *n - 1 : *n) <= 127;
  }
  // the Java release of the runtime (at most 26 in 2026)
  const auto o = single_origin(f, *bound);
  if(!o.has_value() || o->kind != origint::kindt::CALL)
    return false;
  const auto method = split_method(id2string(callee_of(*o->call)));
  return method.has_value() &&
         ((method->class_name == "java.lang.Runtime$Version" &&
           (method->name == "feature" || method->name == "major")) ||
          (method->name.size() >= 19 &&
           method->name.compare(
             method->name.size() - 19, 19, "RuntimeMajorVersion") == 0));
}

bool jm_analysist::cached(const functiont &f, const origint &o) const
{
  if(o.kind != origint::kindt::CALL || o.call->call_arguments().size() != 1)
    return false;
  const auto method = split_method(id2string(callee_of(*o.call)));
  if(
    !method.has_value() || method->name != "valueOf" ||
    (method->class_name != "java.lang.Integer" &&
     method->class_name != "java.lang.Short" &&
     method->class_name != "java.lang.Long") ||
    method->parameters == "(Ljava/lang/String;)")
  {
    return false;
  }
  const exprt &argument = strip(o.call->call_arguments().front());
  if(argument.is_constant())
  {
    const auto n = numeric_cast<mp_integer>(to_constant_expr(argument));
    return n.has_value() && *n >= -128 && *n <= 127;
  }
  // a byte or a boolean
  if(
    argument.type().id() == ID_bool || argument.type().id() == ID_c_bool ||
    (argument.type().id() == ID_signedbv &&
     to_signedbv_type(argument.type()).get_width() <= 8))
  {
    return true;
  }
  const exprt value = value_key(f, argument);
  // a guard that bounds the value on every path to the call: a forward
  // must-analysis over the edges of the function, where an edge whose
  // condition implies the bound establishes it and an assignment to a
  // symbol of the value removes it
  std::set<irep_idt> symbols;
  for(auto e = value.depth_cbegin(); e != value.depth_cend(); ++e)
  {
    if(e->id() == ID_symbol)
      symbols.insert(to_symbol_expr(*e).identifier());
  }
  bool guarded = false;
  forall_goto_program_instructions(it, *f.body)
  {
    guarded |= it->is_goto() && !it->condition().is_true() &&
               (cached_bound(f, it->condition(), value) ||
                cached_bound(f, not_exprt{it->condition()}, value));
  }
  if(!guarded)
    return false;
  std::vector<goto_programt::const_targett> order;
  std::map<
    goto_programt::const_targett,
    std::size_t,
    goto_programt::target_less_than>
    index;
  forall_goto_program_instructions(it, *f.body)
  {
    index[it] = order.size();
    order.push_back(it);
  }
  // the predecessors of each instruction, with what the edge establishes
  std::vector<std::vector<std::pair<std::size_t, bool>>> predecessors(
    order.size());
  for(std::size_t i = 0; i < order.size(); ++i)
  {
    const auto t = order[i];
    if(t->is_end_function() || t->is_throw())
      continue;
    const bool next = i + 1 < order.size() &&
                      !(t->is_goto() && t->condition().is_true()) &&
                      !(t->is_assume() && t->condition().is_false());
    if(t->is_goto())
    {
      for(const auto &target : t->targets)
      {
        const auto j = index.find(target);
        if(j == index.end())
          continue;
        // (a jump to the next instruction establishes nothing)
        predecessors[j->second].emplace_back(
          i, j->second != i + 1 && cached_bound(f, t->condition(), value));
      }
      if(next)
      {
        predecessors[i + 1].emplace_back(
          i, cached_bound(f, not_exprt{t->condition()}, value));
      }
    }
    else if(next)
      predecessors[i + 1].emplace_back(i, false);
  }
  auto kills = [&symbols](goto_programt::const_targett t)
  {
    const exprt *lhs = t->is_assign()          ? &t->assign_lhs()
                       : t->is_function_call() ? &t->call_lhs()
                                               : nullptr;
    return lhs != nullptr && lhs->id() == ID_symbol &&
           symbols.count(to_symbol_expr(*lhs).identifier()) != 0;
  };
  // the instructions reachable from the entry along these edges (handlers
  // that exceptions reach are not: a call there is not bounded)
  std::vector<std::vector<std::size_t>> successors(order.size());
  for(std::size_t i = 0; i < order.size(); ++i)
  {
    for(const auto &p : predecessors[i])
      successors[p.first].push_back(i);
  }
  std::vector<char> reachable(order.size(), 0);
  std::vector<std::size_t> work{0};
  reachable[0] = 1;
  while(!work.empty())
  {
    const std::size_t i = work.back();
    work.pop_back();
    for(const std::size_t j : successors[i])
    {
      if(reachable[j] == 0)
      {
        reachable[j] = 1;
        work.push_back(j);
      }
    }
  }
  const auto call = index.find(o.call);
  if(call == index.end() || reachable[call->second] == 0)
    return false;
  // 1: the bound holds on every path from the entry
  std::vector<char> holds(order.size(), 1);
  holds[0] = 0;
  bool changed = true;
  for(std::size_t round = 0; changed && round < 32; ++round)
  {
    changed = false;
    for(std::size_t i = 1; i < order.size(); ++i)
    {
      if(holds[i] == 0 || reachable[i] == 0)
        continue;
      for(const auto &p : predecessors[i])
      {
        const bool out = reachable[p.first] == 0 || p.second ||
                         (holds[p.first] != 0 && !kills(order[p.first]));
        if(!out)
        {
          holds[i] = 0;
          changed = true;
          break;
        }
      }
    }
  }
  return !changed && holds[call->second] != 0;
}

void jm_analysist::item_rules(sitet &site)
{
  functiont &f = *site.function;
  const auto &arguments = site.at->call_arguments();
  const std::string container = site.call.kind + "." + site.call.method;
  const bool map = site.call.kind == "HashMap";
  const bool set = site.call.kind == "HashSet";
  std::vector<std::string> boxed_roles;
  double box_bytes_total = 0;
  double box_alternative = 0;
  // a constant table (every key and value a literal or a box of a constant,
  // as in a character table built once): not items of the input
  const auto stored_items = stored_arguments(site.call, arguments.size());
  bool all_constant = !stored_items.empty();
  for(const auto &stored : stored_items)
    all_constant = all_constant && constant_item(f, arguments[stored.first], 0);
  for(const auto &stored : stored_items)
  {
    // (the value of `s = m.get(k); if(s == null) { s = new HashSet<>();
    // m.put(k, s); }` has two definitions)
    std::vector<origint> all;
    origins(f, arguments[stored.first], 0, all);
    std::optional<std::string> allocated;
    for(const auto &a : all)
    {
      if(a.kind == origint::kindt::ALLOCATION && collection_class(a.name))
        allocated = a.name;
    }
    const auto o = single_origin(f, arguments[stored.first]);
    if(!o.has_value() && !allocated.has_value())
      continue;
    const std::string &role = stored.second;
    if(
      all_constant && o.has_value() &&
      (boxed(*o).has_value() || number_text(*o).has_value()))
    {
      continue;
    }
    // box: a boxed number per item
    if(const auto box = o.has_value() ? boxed(*o) : std::nullopt)
    {
      // a value in the cache is a shared box, not one per item
      if(cached(f, *o))
        continue;
      const double b = static_cast<double>(box_bytes(*box));
      boxed_roles.push_back(
        "a boxed " + *box + " " + role + " (" +
        location_text(o->kind == origint::kindt::CALL ? o->call : site.at) +
        ")");
      if(map && role == "key")
      {
        // HashMap<Integer, V>: 56.4 bytes per entry, 16.8 with int keys in
        // open addressing; HashMap<Long, V>: 64.4 against 25.2
        const bool wide = b > 16;
        box_bytes_total += wide ? 64.4 : 56.4;
        box_alternative += wide ? 25.2 : 16.8;
      }
      else if(set)
      {
        // HashSet<Integer>: 56.4 bytes per element, 8.4 as an open int set;
        // HashSet<Long>: 64.4 against 16.8
        const bool wide = b > 16;
        box_bytes_total += wide ? 64.4 : 56.4;
        box_alternative += wide ? 16.8 : 8.4;
      }
      else
      {
        // a list element or a map value: the box and its reference (4)
        // against the primitive (4 or 8)
        box_bytes_total += b + 4;
        box_alternative += b > 16 ? 8 : 4;
      }
      continue;
    }
    // number-text: a number formatted as text per item
    if(const auto text = o.has_value() ? number_text(*o) : std::nullopt)
    {
      perf_jm_candidatet c = make_candidate(
        f,
        site.at,
        "number-text",
        site.receiver,
        text->second.first,
        text->second.second,
        container + " " + role + " from " + text->first,
        "the number (or UUID) itself");
      perf_findingt &r = c.record;
      r.callee = callee_of(*o->call);
      r.operation = site.call.method + " of " + article(role) +
                    " formatted by " + text->first;
      std::ostringstream cost;
      cost << "each item stores a number as a String (" << text->first
           << ", at " << location_text(o->call) << "): about "
           << text->second.first << " bytes per " << role << " against "
           << text->second.second << " for the boxed number (" << cost_model
           << ")";
      r.size_expression = cost.str();
      r.fix =
        "store the number (a primitive or its box, or the UUID's two "
        "longs) and format it when it is printed";
      add_grouped(f, std::move(c), receiver_key(site.receiver));
      continue;
    }
    // tuple: a collection of fixed arity as a key
    if(o.has_value() && ((map && role == "key") || (set && role == "element")))
    {
      std::optional<std::size_t> arity;
      std::string how;
      double bytes = 0;
      std::size_t boxes = 0;
      if(o->kind == origint::kindt::CALL)
      {
        const auto method = split_method(id2string(callee_of(*o->call)));
        const auto &call_arguments = o->call->call_arguments();
        if(
          method.has_value() && method->class_name == "java.util.Arrays" &&
          method->name == "asList" && call_arguments.size() == 1)
        {
          // the varargs array and its constant length
          const auto array = single_origin(f, call_arguments.front());
          if(array.has_value() && array->kind == origint::kindt::ARRAY)
          {
            forall_goto_program_instructions(it, *f.body)
            {
              if(!it->is_assign() || it->assign_lhs().id() != ID_member)
                continue;
              const exprt &lhs = it->assign_lhs();
              if(to_member_expr(lhs).get_component_name() != "length")
                continue;
              const exprt &object = to_member_expr(lhs).compound();
              if(
                object.id() == ID_dereference &&
                strip(to_dereference_expr(object).pointer()).id() ==
                  ID_symbol &&
                to_symbol_expr(strip(to_dereference_expr(object).pointer()))
                    .identifier() == array->symbol &&
                it->assign_rhs().is_constant())
              {
                const auto n =
                  numeric_cast<std::size_t>(to_constant_expr(it->assign_rhs()));
                if(n.has_value())
                  arity = *n;
              }
              // boxed items stored into the array
            }
            forall_goto_program_instructions(it, *f.body)
            {
              if(!it->is_assign() || it->assign_lhs().id() != ID_dereference)
                continue;
              bool into_array = false;
              const exprt &pointer =
                to_dereference_expr(it->assign_lhs()).pointer();
              for(auto sub = pointer.depth_cbegin();
                  sub != pointer.depth_cend();
                  ++sub)
              {
                into_array |=
                  sub->id() == ID_symbol &&
                  to_symbol_expr(*sub).identifier() == array->symbol;
              }
              if(!into_array)
                continue;
              const auto item = single_origin(f, it->assign_rhs());
              if(item.has_value() && boxed(*item).has_value())
                ++boxes;
            }
            how = "Arrays.asList";
            // Arrays$ArrayList (24 bytes) and the array
            if(arity.has_value())
              bytes = 24 + static_cast<double>(array_bytes(*arity));
          }
        }
        else if(
          method.has_value() && method->class_name == "java.util.List" &&
          method->name == "of" &&
          method->parameters.find('[') == std::string::npos)
        {
          std::size_t n = 0;
          for(std::size_t i = 0;
              (i = method->parameters.find("Ljava/lang/Object;", i)) !=
              std::string::npos;
              ++i)
          {
            ++n;
          }
          // List.of with one or two items is a class with fields (List12, 24
          // bytes); with more, ListN (24 bytes) and an array
          if(n >= 3)
          {
            arity = n;
            how = "List.of";
            bytes = 24 + static_cast<double>(array_bytes(n));
          }
          for(const auto &argument : call_arguments)
          {
            const auto item = single_origin(f, argument);
            if(item.has_value() && boxed(*item).has_value())
              ++boxes;
          }
        }
      }
      else if(
        o->kind == origint::kindt::ALLOCATION &&
        (o->name == "java.util.ArrayList" || o->name == "java.util.LinkedList"))
      {
        // a new list filled with a constant number of appends in the same
        // iteration
        std::size_t adds = 0;
        bool other = false;
        const auto allocation_loop = innermost(
          f,
          f.definitions.count(o->symbol) != 0
            ? f.definitions.at(o->symbol).front()
            : site.at);
        for(const std::size_t index : function_sites[&f])
        {
          const sitet &other_site = sites[index];
          if(other_site.receiver.size() != 1)
            continue;
          const origint &r = other_site.receiver.front();
          if(r.kind != origint::kindt::ALLOCATION || r.symbol != o->symbol)
            continue;
          if(
            other_site.call.method == "add" &&
            other_site.call.parameters == "(Ljava/lang/Object;)" &&
            innermost(f, other_site.at) == allocation_loop)
          {
            ++adds;
            const auto item =
              single_origin(f, other_site.at->call_arguments()[1]);
            if(item.has_value() && boxed(*item).has_value())
              ++boxes;
          }
          else
            other = true;
        }
        if(!other && adds >= 2 && adds <= 8)
        {
          arity = adds;
          how = "a new " + short_name(o->name) + " with " +
                std::to_string(adds) + " adds";
          bytes = o->name == "java.util.ArrayList"
                    ? 24 + static_cast<double>(array_bytes(10))
                    : 32 + 24 * static_cast<double>(adds);
        }
      }
      if(arity.has_value() && *arity >= 2 && *arity <= 16 && bytes > 0)
      {
        // a class with one field per item; a boxed item becomes a primitive
        // field (its box is saved)
        bytes += 16 * static_cast<double>(boxes);
        const double alternative = static_cast<double>(object_bytes(*arity));
        perf_jm_candidatet c = make_candidate(
          f,
          site.at,
          "tuple",
          site.receiver,
          bytes,
          alternative,
          container + " " + role + " of " + how + " of " +
            std::to_string(*arity) + " items",
          "a class with " + std::to_string(*arity) + " fields");
        perf_findingt &r = c.record;
        r.callee = o->kind == origint::kindt::CALL ? callee_of(*o->call)
                                                   : irep_idt{o->name};
        r.operation = site.call.method + " with " + article(role) +
                      " built by " + how + " of " + std::to_string(*arity) +
                      " items";
        std::ostringstream cost;
        cost << "each item's " << role << " is a list of " << *arity
             << " items (" << how << "): " << bytes << " bytes"
             << (boxes != 0 ? " with its boxed items" : "") << " against "
             << alternative << " for a class with " << *arity << " fields ("
             << cost_model << ")";
        r.size_expression = cost.str();
        r.fix =
          "use a small class (or record) with one field per item and "
          "equals/hashCode as the key";
        if(boxes != 0)
        {
          r.notes.push_back(
            boxes == 1 ? std::string{"one item is a boxed number, which "
                                     "becomes a primitive field"}
                       : std::to_string(boxes) +
                           " items are boxed numbers, which become primitive "
                           "fields");
        }
        add(f, std::move(c));
        continue;
      }
    }
    // nested: a new collection put as the value of a map
    if(map && role == "value" && allocated.has_value())
    {
      const std::string inner = short_name(*allocated);
      const double saving = nested_saving(inner);
      if(saving > 0)
      {
        const double bytes =
          static_cast<double>(collection_bytes(inner, nested_items)) /
          nested_items;
        perf_jm_candidatet c = make_candidate(
          f,
          site.at,
          "nested",
          site.receiver,
          bytes,
          bytes - saving,
          container + " value: a new " + inner + " per key",
          "an exact array per key, or one map of composite keys");
        perf_findingt &r = c.record;
        r.callee = "java::" + *allocated;
        r.operation = site.call.method + " of a new " + inner + " per key";
        std::ostringstream cost;
        cost << "a " << inner << " per key of the map: with " << nested_items
             << " values per key, " << bytes << " bytes per value against "
             << bytes - saving << " in an exact array (" << cost_model << ")";
        r.size_expression = cost.str();
        r.fix =
          "keep the values of a key in an array or a trimmed "
          "ArrayList, or use one map keyed by (key, value)";
        r.not_large =
          "the saving per value assumes that the inner collections stay "
          "small, which the analysis does not see";
        r.notes.push_back(
          "a collection's fixed cost is paid per key; Mitchell and Sevitsky "
          "(OOPSLA 2007, Table 9) measured an index of HashSets of 4 to 5 "
          "edges at 6% data");
        add(f, std::move(c));
      }
    }
  }
  if(!boxed_roles.empty())
  {
    perf_jm_candidatet c = make_candidate(
      f,
      site.at,
      "box",
      site.receiver,
      box_bytes_total,
      box_alternative,
      container + " with boxed items",
      map || set ? "a collection with primitive keys or elements "
                   "(open addressing)"
                 : "a primitive array or list");
    perf_findingt &r = c.record;
    std::string roles;
    for(const auto &role : boxed_roles)
      roles += (roles.empty() ? "" : ", ") + role;
    r.operation = site.call.method + " of " + roles;
    std::ostringstream cost;
    cost << "each item stores " << roles << " in " << article(site.call.kind)
         << ": " << box_bytes_total << " bytes per item against "
         << box_alternative << " with primitives (" << cost_model << ")";
    r.size_expression = cost.str();
    r.fix = map || set
              ? "use a map or set with primitive keys (fastutil's "
                "Long2ObjectOpenHashMap or IntOpenHashSet, Eclipse "
                "Collections, or sorted primitive arrays)"
              : "use a primitive array or a primitive list (fastutil's "
                "IntArrayList, Eclipse Collections' IntArrayList)";
    r.notes.push_back(
      "valueOf returns cached objects for -128 to 127 (Integer's cache can "
      "be raised with -XX:AutoBoxCacheMax; JDK 21 Integer.java and "
      "Long.java): other values are a new object each");
    add_grouped(f, std::move(c), receiver_key(site.receiver));
  }
  // nested: computeIfAbsent(k, ...) whose result receives items
  if(
    map && site.call.method == "computeIfAbsent" &&
    site.at->call_lhs().id() == ID_symbol)
  {
    std::optional<std::string> inner;
    for(const std::size_t index : function_sites[&f])
    {
      const sitet &other = sites[index];
      if(other.receiver.size() != 1)
        continue;
      const origint &r = other.receiver.front();
      if(r.kind != origint::kindt::CALL || r.call != site.at)
        continue;
      if(
        other.call.operation.kind == perf_rust_opt::PUSH ||
        other.call.operation.kind == perf_rust_opt::INSERT ||
        other.call.operation.kind == perf_rust_opt::APPEND)
      {
        inner = other.call.kind;
        break;
      }
    }
    if(inner.has_value())
    {
      // the table's kinds: a set is taken to be a HashSet, a list an
      // ArrayList, a map a HashMap
      std::string c = *inner;
      if(c == "List" || c == "Collection")
        c = "ArrayList";
      const double saving = nested_saving(c);
      if(saving > 0)
      {
        const double bytes =
          static_cast<double>(collection_bytes(c, nested_items)) / nested_items;
        perf_jm_candidatet candidate = make_candidate(
          f,
          site.at,
          "nested",
          site.receiver,
          bytes,
          bytes - saving,
          container + " value: a " + c + " per key (computeIfAbsent)",
          "an exact array per key, or one map of composite keys");
        perf_findingt &r = candidate.record;
        r.operation = "computeIfAbsent of a " + c + " per key";
        std::ostringstream cost;
        cost << "a " << c << " per key of the map (computeIfAbsent, then an "
             << "insertion into it): with " << nested_items
             << " values per key, " << bytes << " bytes per value against "
             << bytes - saving << " in an exact array (" << cost_model << ")";
        r.size_expression = cost.str();
        r.fix =
          "keep the values of a key in an array or a trimmed "
          "ArrayList, or use one map keyed by (key, value)";
        r.not_large =
          "the saving per value assumes that the inner collections stay "
          "small, which the analysis does not see";
        r.notes.push_back(
          "a collection's fixed cost is paid per key; Mitchell and Sevitsky "
          "(OOPSLA 2007, Table 9) measured an index of HashSets of 4 to 5 "
          "edges at 6% data");
        add(f, std::move(candidate));
      }
    }
  }
}

void jm_analysist::linked_lists()
{
  // The operations of a LinkedList that an ArrayList performs as well or
  // better (appends, iteration, reads, clear).
  static const std::set<std::string> allowed = {
    "add",         "addLast",     "offer",          "offerLast",
    "addAll",      "iterator",    "listIterator",   "descendingIterator",
    "spliterator", "stream",      "parallelStream", "forEach",
    "size",        "isEmpty",     "contains",       "containsAll",
    "indexOf",     "lastIndexOf", "toArray",        "equals",
    "hashCode",    "toString",    "clear",          "get",
    "set",         "getFirst",    "getLast",        "peek",
    "peekFirst",   "peekLast",    "element"};
  // the holders: fields to which only new LinkedLists are stored, and
  // locals that hold one
  std::map<perf_fieldt, std::vector<sitet *>> field_sites;
  std::map<std::pair<functiont *, irep_idt>, std::vector<sitet *>> local_sites;
  for(auto &site : sites)
  {
    if(site.receiver.size() != 1)
      continue;
    const origint &r = site.receiver.front();
    if(r.kind == origint::kindt::FIELD)
    {
      const auto stores = field_stores.find(r.field);
      if(
        stores != field_stores.end() && stores->second.size() == 1 &&
        *stores->second.begin() == "java.util.LinkedList")
      {
        field_sites[r.field].push_back(&site);
      }
    }
    else if(
      r.kind == origint::kindt::ALLOCATION && r.name == "java.util.LinkedList")
    {
      local_sites[{site.function, r.symbol}].push_back(&site);
    }
  }
  // the views (iterators) of a holder must only be iterated
  auto views_iterate = [&](const std::vector<sitet *> &holder_sites)
  {
    for(const sitet *s : holder_sites)
    {
      if(s->call.operation.kind != perf_rust_opt::VIEW)
        continue;
      const goto_programt::const_targett view = s->at;
      const auto records = uses(
        *s->function,
        [&](const exprt &e)
        {
          if(e.id() != ID_symbol)
            return false;
          const auto d =
            s->function->definitions.find(to_symbol_expr(e).identifier());
          return d != s->function->definitions.end() && d->second.size() == 1 &&
                 d->second.front() == view;
        });
      for(const auto &record : records)
      {
        if(record.kind == uset::RECEIVER)
        {
          const auto method = split_method(id2string(record.name));
          if(
            !method.has_value() ||
            (method->name != "hasNext" && method->name != "next" &&
             method->name != "hasPrevious" && method->name != "previous" &&
             method->name != "forEachRemaining" &&
             method->name != "nextIndex" && method->name != "previousIndex"))
          {
            return false;
          }
        }
        else if(record.kind != uset::COPY && record.kind != uset::READ)
          return false;
      }
    }
    return true;
  };
  auto report = [&](
                  const std::vector<sitet *> &holder_sites,
                  const std::string &holder,
                  const std::optional<std::string> &escaped)
  {
    std::set<std::string> operations;
    for(const sitet *s : holder_sites)
    {
      if(allowed.count(s->call.method) == 0)
        return;
      if(
        (s->call.method == "add" &&
         s->call.parameters != "(Ljava/lang/Object;)") ||
        (s->call.method == "addAll" &&
         s->call.parameters != "(Ljava/util/Collection;)") ||
        (s->call.method == "listIterator" && s->call.parameters != "()"))
      {
        return;
      }
      operations.insert(s->call.method);
    }
    if(!views_iterate(holder_sites))
      return;
    if(escaped.has_value() && !recall)
      return;
    std::string list;
    for(const auto &o : operations)
      list += (list.empty() ? "" : ", ") + o;
    for(sitet *s : holder_sites)
    {
      const std::string &m = s->call.method;
      if(
        m != "add" && m != "addLast" && m != "offer" && m != "offerLast" &&
        m != "addAll")
        continue;
      perf_jm_candidatet c = make_candidate(
        *s->function,
        s->at,
        "linked-list",
        s->receiver,
        24,
        4.9,
        "LinkedList: " + holder,
        "an ArrayList");
      perf_findingt &r = c.record;
      r.operation = m +
                    " to a LinkedList that is only appended to and "
                    "iterated";
      r.size_expression =
        "each item is a LinkedList node of 24 bytes, against 4.9 bytes per "
        "item in an ArrayList (a slot of 4 bytes and the spare capacity) (" +
        std::string{cost_model} + ")";
      r.fix = "use an ArrayList (or an ArrayDeque for a queue)";
      r.notes.push_back(
        "the operations on the list (" + holder + ") in the model: " + list +
        "; none inserts or removes at the front or in the middle");
      if(escaped.has_value())
      {
        r.low_confidence = "the list is " + *escaped +
                           ": code outside the model may use it "
                           "otherwise";
      }
      add(*s->function, std::move(c));
    }
  };
  std::set<perf_fieldt> linked_fields;
  for(const auto &entry : field_sites)
    linked_fields.insert(entry.first);
  const auto all_uses = field_uses(linked_fields);
  for(auto &entry : field_sites)
  {
    const perf_fieldt &field = entry.first;
    std::optional<std::string> escaped;
    bool other_operations = false;
    const auto u = all_uses.find(field);
    if(u != all_uses.end())
    {
      for(const auto &use : u->second)
      {
        if(!escaped.has_value())
          escaped = escape(*use.first, {use.second});
        // receivers of calls that are not in the table (sort, subList,
        // removeFirstOccurrence, ...)
        const use_recordt &record = use.second;
        if(record.kind != uset::RECEIVER || table_call(*record.at, ns))
          continue;
        const auto method = split_method(id2string(record.name));
        if(
          !method.has_value() ||
          (allowed.count(method->name) == 0 && method->name != "<init>"))
        {
          other_operations = true;
        }
      }
    }
    if(!other_operations)
      report(entry.second, "the field " + field_text(field), escaped);
  }
  for(auto &entry : local_sites)
  {
    functiont &f = *entry.first.first;
    const irep_idt symbol = entry.first.second;
    const auto records = uses(
      f,
      [&symbol](const exprt &e) {
        return e.id() == ID_symbol && to_symbol_expr(e).identifier() == symbol;
      });
    bool other_operations = false;
    for(const auto &record : records)
    {
      if(record.kind != uset::RECEIVER || table_call(*record.at, ns))
        continue;
      const auto method = split_method(id2string(record.name));
      if(
        !method.has_value() ||
        (allowed.count(method->name) == 0 && method->name != "<init>"))
      {
        other_operations = true;
      }
    }
    if(!other_operations)
      report(entry.second, "allocated in " + pretty(f.id), escape(f, records));
  }
}

void jm_analysist::per_object()
{
  if(per_object_classes.empty())
    return;
  // the fills and the escapes of each field
  std::map<perf_fieldt, std::vector<const sitet *>> fills;
  for(const auto &site : sites)
  {
    if(
      site.receiver.size() != 1 ||
      site.receiver.front().kind != origint::kindt::FIELD)
      continue;
    const auto &field = site.receiver.front().field;
    if(constructor_fields.count(field) == 0)
      continue;
    const auto kind = site.call.operation.kind;
    if(
      kind == perf_rust_opt::PUSH || kind == perf_rust_opt::INSERT ||
      kind == perf_rust_opt::APPEND)
    {
      fills[field].push_back(&site);
    }
  }
  std::map<perf_fieldt, std::string> exclusions;
  for(const auto &entry : constructor_fields)
  {
    const perf_fieldt &field = entry.first;
    const auto stores = field_stores.find(field);
    if(stores != field_stores.end() && stores->second.size() != 1)
    {
      exclusions[field] = "other values are stored into it";
      continue;
    }
    for(const sitet *fill : fills[field])
    {
      const auto method = split_method(id2string(fill->function->id));
      if(
        !method.has_value() || method->name != "<init>" ||
        "java::" + method->class_name != id2string(field.tag))
      {
        exclusions[field] = "filled by " + pretty(fill->function->id);
        break;
      }
      if(
        in_loop(*fill->function, fill->at) ||
        fill->call.operation.kind == perf_rust_opt::APPEND)
      {
        exclusions[field] = "filled in a loop of the constructor";
        break;
      }
    }
  }
  // escapes: one scan over all functions for all candidate fields
  std::set<perf_fieldt> candidates;
  for(const auto &entry : constructor_fields)
  {
    if(exclusions.count(entry.first) == 0)
      candidates.insert(entry.first);
  }
  std::map<perf_fieldt, std::string> escapes;
  for(const auto &entry : field_uses(candidates))
  {
    for(const auto &use : entry.second)
    {
      // a call on the collection that the table does not describe (Vector's
      // setSize, Collections.addAll, a method of a subclass) may fill it;
      // the methods of Object (and the monitor of `synchronized`) do not
      const use_recordt &record = use.second;
      const auto method = split_method(id2string(record.name));
      if(
        record.kind == uset::RECEIVER &&
        !table_call(*record.at, ns).has_value() &&
        (!method.has_value() || (method->name != "<init>" &&
                                 method->class_name != "java.lang.Object")))
      {
        exclusions[entry.first] =
          "receives a call that the collection table does not describe (" +
          pretty(record.name) + ", " + location_text(record.at) + ")";
        break;
      }
      if(const auto how = escape(*use.first, {use.second}))
      {
        escapes[entry.first] = *how;
        break;
      }
    }
  }
  // the allocations of the classes (and their subclasses) in loops
  for(auto &fentry : functions)
  {
    functiont &f = fentry.second;
    forall_goto_program_instructions(it, *f.body)
    {
      if(
        !it->is_assign() || it->assign_lhs().id() != ID_symbol ||
        id2string(to_symbol_expr(it->assign_lhs()).identifier())
            .find("::new_tmp") == std::string::npos ||
        it->assign_rhs().id() != ID_side_effect)
      {
        continue;
      }
      std::string c = pointed_class(it->assign_lhs().type());
      if(c.empty())
        continue;
      // the class and its superclasses in the model
      std::vector<perf_fieldt> fields;
      for(std::size_t depth = 0; depth < 16 && !c.empty(); ++depth)
      {
        const auto p = per_object_classes.find(c);
        if(p != per_object_classes.end())
          fields.insert(fields.end(), p->second.begin(), p->second.end());
        const symbolt *s = goto_model.symbol_table.lookup("java::" + c);
        if(s == nullptr || s->type.id() != ID_struct)
          break;
        const auto &bases = to_struct_type(s->type).bases();
        if(bases.empty())
          break;
        const std::string base =
          id2string(bases.front().type().get_identifier());
        c = base.compare(0, 6, "java::") == 0 ? base.substr(6) : std::string{};
      }
      if(fields.empty() || !in_loop(f, it))
        continue;
      // one object per item only if a holder keeps one per iteration
      const auto holder = per_iteration_holder(
        f, it, to_symbol_expr(it->assign_lhs()).identifier());
      if(!holder.has_value())
        continue;
      double bytes = 0;
      double alternative = 0;
      std::string list;
      std::vector<std::string> notes;
      std::optional<std::string> escaped;
      for(const auto &field : fields)
      {
        if(exclusions.count(field) != 0)
          continue;
        const auto e = escapes.find(field);
        if(e != escapes.end())
        {
          if(!recall)
            continue;
          escaped = field_text(field) + " is " + e->second;
        }
        const std::string inner =
          short_name(constructor_fields.at(field).first);
        const std::size_t k = std::min<std::size_t>(fills[field].size(), 3);
        bytes += static_cast<double>(collection_bytes(inner, k));
        alternative += static_cast<double>(compact_bytes(inner, k));
        list +=
          (list.empty() ? "" : ", ") + field_text(field) + " (" +
          article(inner) + ", " +
          (k == 0 ? std::string{"never filled"}
                  : "filled with " + std::to_string(k) +
                      (k == 1 ? " item" : " items") + " by the constructor") +
          ")";
        notes.push_back(
          field_text(field) + " is allocated at " +
          location_text(constructor_fields.at(field).second));
      }
      if(list.empty() || bytes <= alternative)
        continue;
      const std::string allocated = pointed_class(it->assign_lhs().type());
      perf_jm_candidatet candidate = make_candidate(
        f,
        it,
        "per-object",
        {},
        bytes,
        alternative,
        "new " + allocated + ": " + list,
        "allocate when first needed, or an exact array");
      perf_findingt &r = candidate.record;
      r.operation = "new " + allocated + " with " + list;
      std::ostringstream cost;
      cost << "each " << allocated << " allocates " << list << ": " << bytes
           << " bytes per object against " << alternative
           << " if allocated when first needed or as an exact array ("
           << cost_model << ")";
      r.size_expression = cost.str();
      r.fix =
        "allocate the collection when it is first needed (or use "
        "Collections.emptyList()/Map.of() and a small array for the "
        "few items)";
      r.notes.insert(r.notes.end(), notes.begin(), notes.end());
      if(escaped.has_value())
      {
        r.low_confidence = *escaped + ": code outside the model may fill it";
      }
      json_objectt &details = to_json_object(r.details);
      details["retained"] = json_stringt{"the object is " + *holder};
      r.notes.erase(r.notes.begin());
      r.notes.insert(r.notes.begin(), "the object is " + *holder);
      add(f, std::move(candidate));
    }
  }
}

std::optional<jm_analysist::input_boundt>
jm_analysist::unsigned_read(const functiont &f, const exprt &read) const
{
  std::vector<origint> all;
  if(read.id() == ID_symbol)
    origins(f, read, 0, all);
  else if(read.id() == ID_member)
  {
    // a field: the values that the function stores into it
    forall_goto_program_instructions(it, *f.body)
    {
      if(it->is_assign() && it->assign_lhs() == read)
        origins(f, it->assign_rhs(), 0, all);
    }
  }
  std::optional<input_boundt> result;
  for(const auto &o : all)
  {
    const auto method = o.kind == origint::kindt::CALL
                          ? split_method(id2string(callee_of(*o.call)))
                          : std::nullopt;
    if(
      !method.has_value() || (method->name != "readUnsignedShort" &&
                              method->name != "readUnsignedByte"))
    {
      return {};
    }
    const std::size_t items = method->name == "readUnsignedShort" ? 65535 : 255;
    if(!result.has_value() || result->items < items)
      result =
        input_boundt{items, method->name + " at " + location_text(o.call)};
  }
  return result;
}

std::optional<jm_analysist::input_boundt>
jm_analysist::input_bound(functiont &f, goto_programt::const_targett site)
{
  const auto header = innermost(f, site);
  if(!header.has_value())
    return {};
  const auto &loop = f.loops->loop_map.at(*header);
  for(const auto &t : loop)
  {
    if(!t->is_goto())
      continue;
    // an exit: a jump out of the loop, or a conditional jump whose next
    // instruction is out of the loop
    bool exits = false;
    for(const auto &target : t->targets)
      exits |= !loop.contains(target);
    const auto next = std::next(t);
    exits |= !t->condition().is_true() && next != f.body->instructions.end() &&
             !loop.contains(next);
    if(!exits)
      continue;
    const exprt &condition = t->condition();
    for(auto e = condition.depth_cbegin(); e != condition.depth_cend(); ++e)
    {
      if(e->id() != ID_symbol && e->id() != ID_member)
        continue;
      if(const auto bound = unsigned_read(f, *e))
        return bound;
    }
  }
  return {};
}

std::optional<std::string>
jm_analysist::passes_on_this(const irep_idt &method) const
{
  const auto callee = functions.find(method);
  const auto body = goto_model.goto_functions.function_map.find(method);
  if(
    callee == functions.end() ||
    body == goto_model.goto_functions.function_map.end() ||
    body->second.parameter_identifiers.empty())
  {
    return {};
  }
  const irep_idt self = body->second.parameter_identifiers.front();
  const auto records = uses(
    callee->second,
    [&self](const exprt &e)
    { return e.id() == ID_symbol && to_symbol_expr(e).identifier() == self; });
  if(const auto how = stored(callee->second, records, true))
    return how;
  for(const auto &record : records)
  {
    if(record.kind != uset::ARGUMENT || table_call(*record.at, ns).has_value())
      continue;
    const auto m = split_method(id2string(record.name));
    if(m.has_value() && m->name == "<init>")
      continue;
    return "which passes it to " + pretty(record.name) + " (" +
           location_text(record.at) + ")";
  }
  return {};
}

std::optional<std::string> jm_analysist::per_iteration_holder(
  functiont &f,
  goto_programt::const_targett allocation,
  const irep_idt &object)
{
  const auto header = innermost(f, allocation);
  if(!header.has_value())
    return {};
  const auto &loop = f.loops->loop_map.at(*header);
  const std::string each = " in each iteration";
  const auto records = uses(
    f,
    [&object](const exprt &e) {
      return e.id() == ID_symbol && to_symbol_expr(e).identifier() == object;
    });
  for(const auto &record : records)
  {
    if(!loop.contains(record.at))
      continue;
    const std::string where = " (" + location_text(record.at) + ")";
    // a method of the object (its constructor included) that registers it
    // elsewhere (`parent.addStep(this)`)
    if(record.kind == uset::RECEIVER && !table_call(*record.at, ns).has_value())
    {
      if(const auto how = passes_on_this(record.name))
      {
        return "registered by its method " + pretty(record.name) + where +
               ", " + *how + each;
      }
      continue;
    }
    if(record.kind == uset::ARGUMENT)
    {
      if(const auto call = table_call(*record.at, ns))
      {
        if(
          call->operation.kind == perf_rust_opt::PUSH ||
          call->operation.kind == perf_rust_opt::INSERT)
        {
          return "stored into " + article(call->kind) + " (" + call->method +
                 ", " + location_text(record.at) + ")" + each;
        }
        continue;
      }
      return "passed to " + pretty(record.name) + where + each;
    }
    if(record.kind != uset::STORE)
      continue;
    const exprt &lhs = record.at->assign_lhs();
    if(lhs.id() == ID_dereference || lhs.id() == ID_index)
      return "stored into an array by " + pretty(f.id) + where + each;
    if(
      lhs.id() != ID_member ||
      to_member_expr(lhs).compound().id() != ID_dereference)
    {
      continue;
    }
    // a field of an object allocated in the same loop (a node of a list)
    const auto owner = single_origin(
      f, to_dereference_expr(to_member_expr(lhs).compound()).pointer());
    if(
      owner.has_value() && owner->kind == origint::kindt::ALLOCATION &&
      f.definitions.count(owner->symbol) != 0 &&
      std::all_of(
        f.definitions.at(owner->symbol).begin(),
        f.definitions.at(owner->symbol).end(),
        [&loop](goto_programt::const_targett d) { return loop.contains(d); }))
    {
      return "stored into a field of a new " + short_name(owner->name) + where +
             each;
    }
  }
  return {};
}

std::map<irep_idt, std::vector<perf_jm_candidatet>> jm_analysist::operator()()
{
  scan_stores();
  scan_calls();
  scan_sites();
  for(auto &site : sites)
    item_rules(site);
  finish_groups();
  linked_lists();
  per_object();
  return std::move(result);
}
} // namespace

std::map<irep_idt, std::vector<perf_jm_candidatet>> perf_jvm_memory_candidates(
  const goto_modelt &goto_model,
  const std::set<irep_idt> &exported,
  bool recall)
{
  jm_analysist analysis{goto_model, exported, recall};
  return analysis();
}

void perf_jvm_memory_score(perf_findingt &finding)
{
  if(!finding.details.is_object())
    return;
  json_objectt &details = to_json_object(finding.details);
  const jsont &saving = details["savingPerItem"];
  const double bytes = saving.is_number() ? std::stod(saving.value) : 0;
  double weight = 2;
  std::string evidence = "a loop (no size gating)";
  if(!finding.in_loop)
  {
    weight = 1;
    evidence = "once per call of an exported method";
  }
  else if(finding.size.has_value())
  {
    switch(finding.size->category)
    {
    case perf_size_categoryt::LARGE:
      weight = 3;
      evidence = "a loop whose trip count grows with the input";
      break;
    case perf_size_categoryt::UNKNOWN:
      weight = 2;
      evidence = "a loop of unknown trip count";
      break;
    case perf_size_categoryt::SMALL:
      weight = 0.5;
      evidence = "a loop with a small trip count";
      break;
    }
    // (a finding that is never large for its rule: the gating's category
    // before the rule's limit)
    if(
      finding.not_large.has_value() &&
      finding.size->category == perf_size_categoryt::UNKNOWN &&
      finding.size->reason.find(*finding.not_large) != std::string::npos)
    {
      weight = 3;
      evidence = "a loop whose trip count grows with the input";
    }
  }
  const jsont &retained = details["retained"];
  const bool kept = retained.is_string() && !retained.value.empty();
  if(!kept)
    weight /= 2;
  finding.score = bytes * weight;
  std::ostringstream text;
  text << std::fixed << std::setprecision(1) << weight;
  details["weight"] = json_numbert{text.str()};
  details["itemEvidence"] = json_stringt{evidence};
}
