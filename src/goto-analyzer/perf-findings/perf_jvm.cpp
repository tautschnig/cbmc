/*******************************************************************\

Module: Performance findings: Java collections and strings

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: Java collections and strings (see perf_jvm.h).

#include "perf_jvm.h"

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/expr_util.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/symbol_table_base.h>

#include <goto-programs/class_hierarchy.h>
#include <goto-programs/goto_model.h>
#include <goto-programs/remove_virtual_functions.h>

#include "perf_findings.h"
#include "perf_summary.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

using opt = perf_rust_opt;

namespace
{
/// What the operations of a class cost.
enum class kindt
{
  /// Array-backed lists: ArrayList, Vector, Stack.
  ARRAY_LIST,
  /// LinkedList: positional access walks, operations at the ends are cheap.
  LINKED_LIST,
  /// A List whose implementation is not known: searches walk (they do for
  /// every List of the JDK), positional operations are unknown.
  LIST,
  /// ArrayDeque, Queue, Deque: operations at both ends are cheap.
  DEQUE,
  /// PriorityQueue: logarithmic insertion and removal of the head.
  PRIORITY_QUEUE,
  /// Hash and tree sets: membership is cheap.
  SET,
  /// Hash and tree maps.
  MAP,
  /// Collection, Iterable: only operations whose cost does not depend on
  /// the implementation.
  COLLECTION,
  STRING,
  /// StringBuilder, StringBuffer.
  BUILDER,
  /// Static functions whose first argument is the receiver (Kotlin's
  /// kotlin.collections.CollectionsKt, java.util.Collections).
  KOTLIN_COLLECTIONS,
  KOTLIN_STRINGS
};

const char *kind_name(kindt kind)
{
  switch(kind)
  {
  case kindt::ARRAY_LIST:
    return "ArrayList";
  case kindt::LINKED_LIST:
    return "LinkedList";
  case kindt::LIST:
    return "List";
  case kindt::DEQUE:
    return "ArrayDeque";
  case kindt::PRIORITY_QUEUE:
    return "PriorityQueue";
  case kindt::SET:
    return "HashSet";
  case kindt::MAP:
    return "HashMap";
  case kindt::COLLECTION:
    return "Collection";
  case kindt::STRING:
    return "String";
  case kindt::BUILDER:
    return "StringBuilder";
  case kindt::KOTLIN_COLLECTIONS:
    return "CollectionsKt";
  case kindt::KOTLIN_STRINGS:
    return "StringsKt";
  }
  return "";
}

/// \return the kind of the JDK or Kotlin class \p name (without `java::`)
std::optional<kindt> class_kind(const std::string &name)
{
  static const std::map<std::string, kindt> classes = {
    {"java.util.ArrayList", kindt::ARRAY_LIST},
    {"java.util.Vector", kindt::ARRAY_LIST},
    {"java.util.Stack", kindt::ARRAY_LIST},
    {"java.util.concurrent.CopyOnWriteArrayList", kindt::ARRAY_LIST},
    {"java.util.Arrays$ArrayList", kindt::ARRAY_LIST},
    {"java.util.LinkedList", kindt::LINKED_LIST},
    {"java.util.AbstractSequentialList", kindt::LINKED_LIST},
    {"java.util.List", kindt::LIST},
    {"java.util.AbstractList", kindt::LIST},
    {"java.util.ArrayDeque", kindt::DEQUE},
    {"java.util.Deque", kindt::DEQUE},
    {"java.util.Queue", kindt::DEQUE},
    {"java.util.concurrent.ConcurrentLinkedQueue", kindt::DEQUE},
    {"java.util.concurrent.ConcurrentLinkedDeque", kindt::DEQUE},
    {"java.util.concurrent.LinkedBlockingQueue", kindt::DEQUE},
    {"java.util.concurrent.LinkedBlockingDeque", kindt::DEQUE},
    {"java.util.concurrent.ArrayBlockingQueue", kindt::DEQUE},
    {"java.util.concurrent.BlockingQueue", kindt::DEQUE},
    {"kotlin.collections.ArrayDeque", kindt::DEQUE},
    {"java.util.PriorityQueue", kindt::PRIORITY_QUEUE},
    {"java.util.concurrent.PriorityBlockingQueue", kindt::PRIORITY_QUEUE},
    {"java.util.HashSet", kindt::SET},
    {"java.util.LinkedHashSet", kindt::SET},
    {"java.util.TreeSet", kindt::SET},
    {"java.util.Set", kindt::SET},
    {"java.util.SortedSet", kindt::SET},
    {"java.util.NavigableSet", kindt::SET},
    {"java.util.AbstractSet", kindt::SET},
    {"java.util.EnumSet", kindt::SET},
    {"java.util.concurrent.ConcurrentSkipListSet", kindt::SET},
    {"java.util.HashMap", kindt::MAP},
    {"java.util.LinkedHashMap", kindt::MAP},
    {"java.util.TreeMap", kindt::MAP},
    {"java.util.Map", kindt::MAP},
    {"java.util.SortedMap", kindt::MAP},
    {"java.util.NavigableMap", kindt::MAP},
    {"java.util.AbstractMap", kindt::MAP},
    {"java.util.Hashtable", kindt::MAP},
    {"java.util.IdentityHashMap", kindt::MAP},
    {"java.util.WeakHashMap", kindt::MAP},
    {"java.util.EnumMap", kindt::MAP},
    {"java.util.concurrent.ConcurrentHashMap", kindt::MAP},
    {"java.util.concurrent.ConcurrentMap", kindt::MAP},
    {"java.util.concurrent.ConcurrentSkipListMap", kindt::MAP},
    {"java.util.Collection", kindt::COLLECTION},
    {"java.util.AbstractCollection", kindt::COLLECTION},
    {"java.lang.Iterable", kindt::COLLECTION},
    {"java.lang.String", kindt::STRING},
    {"java.lang.StringBuilder", kindt::BUILDER},
    {"java.lang.StringBuffer", kindt::BUILDER},
    {"java.lang.AbstractStringBuilder", kindt::BUILDER},
    {"kotlin.collections.CollectionsKt", kindt::KOTLIN_COLLECTIONS},
    {"kotlin.collections.CollectionsKt___CollectionsKt",
     kindt::KOTLIN_COLLECTIONS},
    {"kotlin.collections.CollectionsKt__MutableCollectionsKt",
     kindt::KOTLIN_COLLECTIONS},
    {"kotlin.collections.CollectionsKt___CollectionsJvmKt",
     kindt::KOTLIN_COLLECTIONS},
    {"kotlin.text.StringsKt", kindt::KOTLIN_STRINGS},
    {"kotlin.text.StringsKt__StringsKt", kindt::KOTLIN_STRINGS},
  };
  const auto entry = classes.find(name);
  if(entry == classes.end())
    return {};
  return entry->second;
}

/// True for kinds whose positional and search operations have known cost.
bool concrete(kindt kind)
{
  return kind != kindt::LIST && kind != kindt::COLLECTION;
}

/// A method of a class, from a Java function identifier
/// `java::java.util.List.remove:(I)Ljava/lang/Object;`.
struct methodt
{
  std::string class_name;
  std::string name;
  /// The parameter part of the descriptor, `(I)`.
  std::string parameters;
};

std::optional<methodt> split_method(const std::string &identifier)
{
  if(identifier.compare(0, 6, "java::") != 0)
    return {};
  const std::size_t colon = identifier.find(':', 6);
  if(colon == std::string::npos)
    return {};
  const std::size_t dot = identifier.rfind('.', colon);
  if(dot == std::string::npos || dot < 6)
    return {};
  const std::size_t close = identifier.find(')', colon);
  if(close == std::string::npos)
    return {};
  methodt method;
  method.class_name = identifier.substr(6, dot - 6);
  method.name = identifier.substr(dot + 1, colon - dot - 1);
  method.parameters = identifier.substr(colon + 1, close - colon);
  return method;
}

/// A row of the table, before the receiver is known.
struct rowt
{
  opt kind;
  std::optional<std::size_t> position;
  bool deque = false;
  /// A view: the iterator or key set of the receiver.
  bool view = false;
  /// Growth by a variable number of items (addAll, append(String)).
  bool variable = false;
  /// Removal at the front without a position argument (`removeFirst()` of
  /// an ArrayList, Kotlin's `MutableList.removeFirst()`): rewritten into
  /// `remove(0)`.
  bool front = false;
};

rowt row(opt kind)
{
  rowt r;
  r.kind = kind;
  return r;
}

rowt positional(opt kind, std::size_t position)
{
  rowt r = row(kind);
  r.position = position;
  return r;
}

rowt view()
{
  rowt r = row(opt::VIEW);
  r.view = true;
  return r;
}

rowt variable(opt kind)
{
  rowt r = row(kind);
  r.variable = true;
  return r;
}

rowt deque(opt kind)
{
  rowt r = row(kind);
  r.deque = true;
  return r;
}

/// Operations every collection kind has.
std::optional<rowt>
collection_row(const std::string &method, const std::string &parameters)
{
  if(method == "size" && parameters == "()")
    return row(opt::LEN);
  if(method == "isEmpty" && parameters == "()")
    return row(opt::IS_EMPTY);
  if(
    (method == "iterator" || method == "listIterator" ||
     method == "descendingIterator" || method == "spliterator" ||
     method == "stream") &&
    parameters == "()")
  {
    return view();
  }
  if(method == "add" && parameters == "(Ljava/lang/Object;)")
    return row(opt::PUSH);
  if(method == "addAll" && parameters == "(Ljava/util/Collection;)")
    return variable(opt::APPEND);
  if(method == "clear" && parameters == "()")
    return row(opt::CLEAR);
  return {};
}

/// The methods that Vector (and Stack) keep from JDK 1.0 beside the List
/// methods: the same operations under other names, and Stack's.
std::optional<rowt>
legacy_vector_row(const std::string &method, const std::string &parameters)
{
  const bool object = parameters == "(Ljava/lang/Object;)";
  if(method == "addElement" && object)
    return row(opt::PUSH);
  // insertElementAt(item, index): the position is the second argument
  if(method == "insertElementAt" && parameters == "(Ljava/lang/Object;I)")
    return positional(opt::INSERT, 2);
  if(method == "removeElementAt" && parameters == "(I)")
    return positional(opt::REMOVE, 1);
  // a search and a removal, as remove(Object)
  if(method == "removeElement" && object)
    return row(opt::REMOVE);
  if(method == "removeAllElements" && parameters == "()")
    return row(opt::CLEAR);
  if(
    (method == "elementAt" && parameters == "(I)") ||
    (method == "setElementAt" && parameters == "(Ljava/lang/Object;I)") ||
    ((method == "firstElement" || method == "lastElement") &&
     parameters == "()"))
  {
    return row(opt::CONSTANT);
  }
  if(method == "elements" && parameters == "()")
    return view();
  if(method == "copyInto" && parameters == "([Ljava/lang/Object;)")
    return row(opt::WALK);
  if(
    (method == "indexOf" || method == "lastIndexOf") &&
    parameters == "(Ljava/lang/Object;I)")
  {
    return row(opt::WALK);
  }
  // Stack
  if(method == "pop" && parameters == "()")
    return row(opt::POP);
  if(method == "empty" && parameters == "()")
    return row(opt::IS_EMPTY);
  if(method == "search" && object)
    return row(opt::WALK);
  return {};
}

/// \return the row of \p method with \p parameters for \p kind
std::optional<rowt>
table_row(kindt kind, const std::string &method, const std::string &parameters)
{
  const bool object = parameters == "(Ljava/lang/Object;)";
  const bool collection = parameters == "(Ljava/util/Collection;)";
  switch(kind)
  {
  case kindt::ARRAY_LIST:
  case kindt::LINKED_LIST:
  case kindt::LIST:
  {
    if(auto r = collection_row(method, parameters))
      return r;
    if(method == "contains" && object)
      return row(opt::WALK);
    if((method == "indexOf" || method == "lastIndexOf") && object)
      return row(opt::WALK);
    if(method == "containsAll" && collection)
      return row(opt::WALK);
    if(method == "remove" && object)
      return row(opt::REMOVE);
    if((method == "removeAll" || method == "retainAll") && collection)
      return row(opt::REMOVE);
    if(method == "removeIf" && parameters == "(Ljava/util/function/Predicate;)")
      return row(opt::REMOVE);
    if(
      (method == "equals" && object) ||
      ((method == "hashCode" || method == "toString" || method == "toArray") &&
       parameters == "()"))
    {
      return row(opt::WALK);
    }
    if(method == "listIterator" && parameters == "(I)")
      return view();
    if(kind == kindt::LIST)
      return {};
    const bool linked = kind == kindt::LINKED_LIST;
    if(
      (method == "get" && parameters == "(I)") ||
      (method == "set" && parameters == "(ILjava/lang/Object;)"))
    {
      return linked ? row(opt::WALK) : row(opt::CONSTANT);
    }
    if(method == "add" && parameters == "(ILjava/lang/Object;)")
    {
      rowt r = positional(opt::INSERT, 1);
      r.deque = linked;
      return r;
    }
    if(method == "addAll" && parameters == "(ILjava/util/Collection;)")
    {
      rowt r = positional(opt::INSERT, 1);
      r.variable = true;
      r.deque = linked;
      return r;
    }
    if(method == "remove" && parameters == "(I)")
    {
      rowt r = positional(opt::REMOVE, 1);
      r.deque = linked;
      return r;
    }
    if(
      linked &&
      (method == "addFirst" || method == "addLast" || method == "offer" ||
       method == "offerFirst" || method == "offerLast" || method == "push") &&
      object)
    {
      return deque(opt::PUSH);
    }
    // Stack.push and Java 21's addLast append; the other deque insertions
    // are not methods of the array-backed lists (no row, as for any method
    // that the table does not describe)
    if(!linked && (method == "push" || method == "addLast") && object)
      return row(opt::PUSH);
    if(kind == kindt::ARRAY_LIST)
    {
      if(auto r = legacy_vector_row(method, parameters))
        return r;
    }
    if(
      linked && parameters == "()" &&
      (method == "removeFirst" || method == "removeLast" || method == "poll" ||
       method == "pollFirst" || method == "pollLast" || method == "pop" ||
       method == "remove"))
    {
      return deque(opt::POP);
    }
    if(
      parameters == "()" &&
      (method == "getFirst" || method == "getLast" || method == "peek" ||
       method == "peekFirst" || method == "peekLast" || method == "element"))
    {
      return row(opt::CONSTANT);
    }
    // the remove(0) of Kotlin and Java 21's SequencedCollection
    if(!linked && method == "removeFirst" && parameters == "()")
    {
      rowt r = positional(opt::REMOVE, 1);
      r.front = true;
      return r;
    }
    if(!linked && method == "removeLast" && parameters == "()")
      return row(opt::POP);
    return {};
  }
  case kindt::DEQUE:
  case kindt::PRIORITY_QUEUE:
  {
    if(auto r = collection_row(method, parameters))
    {
      r->deque = true;
      return r;
    }
    if((method == "contains" || method == "remove") && object)
      return deque(method == "contains" ? opt::WALK : opt::REMOVE);
    if(
      (method == "addFirst" || method == "addLast" || method == "offer" ||
       method == "offerFirst" || method == "offerLast" || method == "push") &&
      object)
    {
      return deque(opt::PUSH);
    }
    if(
      parameters == "()" &&
      (method == "removeFirst" || method == "removeLast" || method == "poll" ||
       method == "pollFirst" || method == "pollLast" || method == "pop" ||
       method == "remove"))
    {
      return deque(opt::POP);
    }
    if(
      parameters == "()" &&
      (method == "getFirst" || method == "getLast" || method == "peek" ||
       method == "peekFirst" || method == "peekLast" || method == "element"))
    {
      return deque(opt::CONSTANT);
    }
    return {};
  }
  case kindt::SET:
  {
    if(auto r = collection_row(method, parameters))
      return r;
    if(method == "contains" && object)
      return row(opt::CONSTANT);
    if(method == "remove" && object)
      return row(opt::POP);
    return {};
  }
  case kindt::MAP:
  {
    if(method == "size" && parameters == "()")
      return row(opt::LEN);
    if(method == "isEmpty" && parameters == "()")
      return row(opt::IS_EMPTY);
    if(
      (method == "keySet" || method == "values" || method == "entrySet" ||
       method == "navigableKeySet" || method == "descendingKeySet") &&
      parameters == "()")
    {
      return view();
    }
    if(
      (method == "get" || method == "containsKey" ||
       method == "getOrDefault") &&
      parameters.compare(0, 19, "(Ljava/lang/Object;") == 0)
    {
      return row(opt::CONSTANT);
    }
    if(
      method == "put" || method == "putIfAbsent" ||
      method == "computeIfAbsent" || method == "merge" || method == "compute")
    {
      return row(opt::PUSH);
    }
    if(method == "remove" && object)
      return row(opt::POP);
    if(method == "containsValue" && object)
      return row(opt::WALK);
    // Hashtable's (and ConcurrentHashMap's) contains is containsValue;
    // elements() and keys() enumerate the values and the keys
    if(method == "contains" && object)
      return row(opt::WALK);
    if((method == "elements" || method == "keys") && parameters == "()")
      return view();
    if(method == "clear" && parameters == "()")
      return row(opt::CLEAR);
    return {};
  }
  case kindt::COLLECTION:
    return collection_row(method, parameters);
  case kindt::STRING:
  {
    if(method == "length" && parameters == "()")
      return row(opt::LEN);
    if(method == "isEmpty" && parameters == "()")
      return row(opt::IS_EMPTY);
    if(
      method == "indexOf" || method == "lastIndexOf" ||
      (method == "contains" && parameters == "(Ljava/lang/CharSequence;)") ||
      method == "split" || method == "toCharArray" || method == "replace" ||
      method == "replaceAll" || method == "matches" ||
      ((method == "toLowerCase" || method == "toUpperCase" ||
        method == "trim" || method == "strip" || method == "getBytes") &&
       parameters == "()"))
    {
      return row(opt::WALK);
    }
    if(method == "charAt" && parameters == "(I)")
      return row(opt::CONSTANT);
    return {};
  }
  case kindt::BUILDER:
  {
    if(method == "length" && parameters == "()")
      return row(opt::LEN);
    if(method == "append")
    {
      // a char or a number: at least one character; other values: a
      // variable number (possibly none)
      if(
        parameters == "(C)" || parameters == "(I)" || parameters == "(J)" ||
        parameters == "(Z)" || parameters == "(D)" || parameters == "(F)")
      {
        return row(opt::PUSH);
      }
      return variable(opt::APPEND);
    }
    if(method == "insert" && parameters.compare(0, 2, "(I") == 0)
    {
      rowt r = positional(opt::INSERT, 1);
      r.variable = parameters != "(IC)";
      return r;
    }
    if(method == "deleteCharAt" && parameters == "(I)")
      return positional(opt::REMOVE, 1);
    if(method == "delete" && parameters == "(II)")
      return positional(opt::REMOVE, 1);
    // moves the rest of the buffer, even for a replacement of the same
    // length
    if(method == "replace" && parameters == "(IILjava/lang/String;)")
      return positional(opt::REMOVE, 1);
    if(method == "setLength" && parameters == "(I)")
      return row(opt::CLEAR);
    if((method == "toString" || method == "reverse") && parameters == "()")
    {
      return row(opt::WALK);
    }
    if(method == "indexOf" || method == "lastIndexOf")
      return row(opt::WALK);
    if(method == "charAt" && parameters == "(I)")
      return row(opt::CONSTANT);
    if(method == "setCharAt" && parameters == "(IC)")
      return row(opt::CONSTANT);
    return {};
  }
  case kindt::KOTLIN_COLLECTIONS:
  {
    // the receiver is the first argument
    if(
      (method == "contains" || method == "indexOf" ||
       method == "lastIndexOf") &&
      (parameters == "(Ljava/lang/Iterable;Ljava/lang/Object;)" ||
       parameters == "(Ljava/util/List;Ljava/lang/Object;)"))
    {
      return row(opt::WALK);
    }
    if(
      (method == "distinct" || method == "toList" ||
       method == "toMutableList" || method == "toSet" ||
       method == "toHashSet" || method == "reversed" || method == "sorted") &&
      parameters == "(Ljava/lang/Iterable;)")
    {
      return row(opt::WALK);
    }
    if(method == "removeFirst" && parameters == "(Ljava/util/List;)")
    {
      rowt r = positional(opt::REMOVE, 1);
      r.front = true;
      return r;
    }
    if(method == "removeLast" && parameters == "(Ljava/util/List;)")
      return row(opt::POP);
    if(
      (method == "first" || method == "last" || method == "firstOrNull" ||
       method == "lastOrNull") &&
      parameters == "(Ljava/util/List;)")
    {
      return row(opt::CONSTANT);
    }
    return {};
  }
  case kindt::KOTLIN_STRINGS:
  {
    if(
      method == "contains$default" || method == "indexOf$default" ||
      method == "lastIndexOf$default" || method == "split$default" ||
      method == "contains" || method == "indexOf" || method == "lastIndexOf")
    {
      return row(opt::WALK);
    }
    return {};
  }
  }
  return {};
}

/// Appended to the kind of table functions for receivers whose
/// implementation is assumed.
const char *const assumed_list_suffix = "(assumed ArrayList)";

/// The synthetic struct type whose member `size` stands for the size of
/// collections and the length of strings.
const irep_idt collection_tag = "java::perf$collection";

perf_patht size_path(std::size_t parameter, bool through_pointer)
{
  perf_patht path;
  path.root = perf_patht::roott::PARAMETER;
  path.parameter = parameter;
  perf_path_stept step;
  step.dereference = through_pointer;
  step.field = perf_fieldt{collection_tag, "size"};
  path.append(step);
  return path;
}

/// The operations of the table functions created, by name.
std::map<irep_idt, perf_rust_operationt> &table_functions()
{
  static std::map<irep_idt, perf_rust_operationt> functions;
  return functions;
}

/// Strip typecasts.
const exprt &strip(const exprt &expr)
{
  const exprt *e = &expr;
  while(e->id() == ID_typecast)
    e = &to_typecast_expr(*e).op();
  return *e;
}

class jvm_lowert
{
public:
  jvm_lowert(
    goto_modelt &goto_model,
    perf_summary_databaset &database,
    perf_jvm_statisticst &statistics,
    bool recall)
    : goto_model(goto_model),
      ns(goto_model.symbol_table),
      database(database),
      statistics(statistics),
      class_hierarchy(goto_model.symbol_table),
      recall(recall)
  {
    add_collection_type();
  }

  void field_kinds();
  /// Compute the kinds of the collections that the functions with a body
  /// return (for the arguments of bulk operations, J1).
  void return_kinds();
  void operator()(const irep_idt &function, goto_programt &body);
  void devirtualise(const irep_idt &function, goto_programt &body);

  /// The calls of bulk operations whose JDK implementation repeats a linear
  /// search (J1), found by operator().
  std::vector<perf_findingt> bulk_calls;

private:
  goto_modelt &goto_model;
  namespacet ns;
  perf_summary_databaset &database;
  perf_jvm_statisticst &statistics;
  class_hierarchyt class_hierarchy;
  /// Assume an ArrayList for Collection and List receivers whose
  /// implementation is not known.
  const bool recall;
  irep_idt function_id;

  /// The kinds of the objects stored in fields, where all assignments of
  /// the model store allocations of one kind (and nothing else but null).
  std::map<perf_fieldt, std::optional<kindt>> fields;
  /// The definitions of the locals of the current function (all
  /// assignments and call results).
  std::map<irep_idt, std::vector<goto_programt::const_targett>> definitions;
  /// Iterators and key sets of the current function: the collection they
  /// view, and the cursor counted against its size.
  struct viewt
  {
    exprt collection;
    std::optional<symbol_exprt> cursor;
  };
  std::map<irep_idt, viewt> views;
  /// The functions that walk and grow the object a variable points to (the
  /// copy per append), by the variable's type.
  std::map<typet, irep_idt> concat_functions;
  /// The kinds of the collections that functions with a body return, where
  /// all their returned values are of one kind (return_kinds).
  std::map<irep_idt, kindt> returns;

  void add_collection_type();
  void compute_definitions(const goto_programt &body);
  std::optional<kindt> allocation_kind(const exprt &expr, std::size_t depth);
  exprt size_of(const exprt &receiver) const;
  symbol_exprt new_local(const std::string &base, const typet &type);
  irep_idt table_function(
    kindt kind,
    const methodt &method,
    const rowt &r,
    const code_typet &type,
    bool assumed = false);
  irep_idt concat_function(const typet &variable_type);
  void summarise(
    const irep_idt &name,
    const perf_rust_operationt &operation,
    bool variable,
    bool through_pointer);
  std::optional<exprt> view_collection(const exprt &expr) const;
  bool concatenation(goto_programt &body, goto_programt::targett call);
  /// \return the kind of the collection \p expr (an argument of a bulk
  ///   operation) points to: from allocations, from the result of a call
  ///   (the method's declared return type, or what its body returns), or
  ///   from its static type
  std::optional<kindt> argument_kind(const exprt &expr, std::size_t depth);
  /// \return the kind of the collection that \p call returns
  std::optional<kindt>
  call_result_kind(const goto_programt::instructiont &call);
  /// J1: record the call \p call of \p method (removeAll, retainAll,
  ///   containsAll) on a receiver of kind \p kind, if the JDK's
  ///   implementation searches a list once per item.
  void bulk_call(
    const goto_programt::instructiont &call,
    const methodt &method,
    kindt kind);
};

void jvm_lowert::add_collection_type()
{
  if(goto_model.symbol_table.has_symbol(collection_tag))
    return;
  struct_typet type{{struct_typet::componentt{"size", signedbv_typet{32}}}};
  type.set_tag(collection_tag);
  symbolt symbol{collection_tag, type, ID_java};
  symbol.is_type = true;
  symbol.base_name = "perf$collection";
  symbol.pretty_name = "perf$collection";
  goto_model.symbol_table.insert(symbol);
}

exprt jvm_lowert::size_of(const exprt &receiver) const
{
  const struct_tag_typet tag{collection_tag};
  const typecast_exprt pointer{receiver, pointer_type(tag)};
  return member_exprt{dereference_exprt{pointer}, "size", signedbv_typet{32}};
}

symbol_exprt jvm_lowert::new_local(const std::string &base, const typet &type)
{
  std::size_t n = 0;
  irep_idt name;
  do
    name = id2string(function_id) + "::perf_jvm::" + base + "$" +
           std::to_string(n++);
  while(goto_model.symbol_table.has_symbol(name));
  symbolt symbol{name, type, ID_java};
  symbol.base_name = base;
  symbol.is_lvalue = true;
  symbol.is_thread_local = true;
  symbol.is_file_local = true;
  symbol.is_auxiliary = true;
  symbol.is_state_var = true;
  goto_model.symbol_table.insert(symbol);
  return symbol.symbol_expr();
}

void jvm_lowert::compute_definitions(const goto_programt &body)
{
  definitions.clear();
  forall_goto_program_instructions(it, body)
  {
    if(it->is_assign() && it->assign_lhs().id() == ID_symbol)
      definitions[to_symbol_expr(it->assign_lhs()).identifier()].push_back(it);
    else if(it->is_function_call() && it->call_lhs().id() == ID_symbol)
      definitions[to_symbol_expr(it->call_lhs()).identifier()].push_back(it);
  }
}

std::optional<kindt>
jvm_lowert::allocation_kind(const exprt &expr, std::size_t depth)
{
  const exprt &e = strip(expr);
  if(depth > 4)
    return {};
  if(e.id() == ID_symbol)
  {
    const irep_idt &id = to_symbol_expr(e).identifier();
    // `new_tmp` locals have the type of the class allocated
    if(e.type().id() == ID_pointer)
    {
      const typet &base = to_pointer_type(e.type()).base_type();
      if(
        base.id() == ID_struct_tag &&
        id2string(id).find("::new_tmp") != std::string::npos)
      {
        const std::string tag =
          id2string(to_struct_tag_type(base).get_identifier());
        if(tag.compare(0, 6, "java::") == 0)
        {
          const auto k = class_kind(tag.substr(6));
          if(k.has_value() && concrete(*k))
            return k;
        }
        return {};
      }
    }
    const auto d = definitions.find(id);
    if(d == definitions.end() || d->second.size() != 1)
      return {};
    const auto &definition = *d->second.front();
    if(definition.is_assign())
      return allocation_kind(definition.assign_rhs(), depth + 1);
    return {};
  }
  if(e.id() == ID_member)
  {
    const auto field = perf_member_field(e, ns);
    if(!field.has_value())
      return {};
    const auto f = fields.find(*field);
    if(f == fields.end())
      return {};
    return f->second;
  }
  return {};
}

void jvm_lowert::field_kinds()
{
  // all assignments of fields, in all functions
  std::map<perf_fieldt, std::set<std::optional<kindt>>> stored;
  for(auto &entry : goto_model.goto_functions.function_map)
  {
    if(!entry.second.body_available())
      continue;
    function_id = entry.first;
    compute_definitions(entry.second.body);
    for(const auto &instruction : entry.second.body.instructions)
    {
      if(!instruction.is_assign() || instruction.assign_lhs().id() != ID_member)
        continue;
      const auto field = perf_member_field(instruction.assign_lhs(), ns);
      if(
        !field.has_value() ||
        instruction.assign_lhs().type().id() != ID_pointer)
        continue;
      const exprt &rhs = strip(instruction.assign_rhs());
      if(rhs.is_constant())
        continue;
      stored[*field].insert(allocation_kind(rhs, 0));
    }
  }
  for(const auto &entry : stored)
  {
    if(entry.second.size() == 1 && entry.second.begin()->has_value())
      fields[entry.first] = *entry.second.begin();
  }
}

void jvm_lowert::summarise(
  const irep_idt &name,
  const perf_rust_operationt &operation,
  bool variable,
  bool through_pointer)
{
  const symbolt &symbol = ns.lookup(name);
  const code_typet &type = to_code_type(symbol.type);
  goto_functiont &goto_function = goto_model.goto_functions.function_map[name];
  goto_function.set_parameter_identifiers(type);
  function_summaryt summary;
  summary.fingerprint = perf_fingerprint(name, goto_function);
  const std::size_t receiver = operation.collection;
  const perf_patht length = size_path(receiver, through_pointer);
  auto writes_receiver = [&]()
  {
    // object-based (through the receiver argument), not field-based: every
    // collection has the member `size` of the synthetic type, so a
    // field-based write of it would interfere with every other collection
    summary.effects.written_arguments.insert(receiver);
    summary.effects.allocates = true;
  };
  auto search = [&]()
  {
    perf_traversed_argumentt traversed;
    traversed.pointer = receiver;
    traversed.path = length.steps;
    traversed.read_fields.insert(perf_fieldt{collection_tag, "size"});
    traversed.reads_untyped = true;
    summary.traversal.arguments.push_back(traversed);
    summary.traversal.comparison = true;
  };
  perf_growth_conditiont unconditional;
  unconditional.kind = perf_growth_conditiont::kindt::UNCONDITIONAL;
  // removeAll, retainAll and removeIf remove many items in one pass
  const bool bulk = symbol.base_name == "removeAll" ||
                    symbol.base_name == "retainAll" ||
                    symbol.base_name == "removeIf";
  auto removal = [&](perf_removal_kindt kind)
  {
    perf_removalt r;
    r.kind = kind;
    r.position = operation.position;
    r.operation = id2string(symbol.pretty_name);
    return r;
  };
  switch(operation.kind)
  {
  case opt::LEN:
  case opt::IS_EMPTY:
  case opt::VIEW:
    break;
  case opt::WALK:
  {
    summary.cost.cost_class = perf_costt::classt::LINEAR;
    summary.cost.paths.insert(length);
    summary.effects.allocates = true;
    // a search that reads the collection (F2 if its arguments are
    // invariant, F6 if only the collection is)
    search();
    break;
  }
  case opt::PUSH:
  case opt::APPEND:
    writes_receiver();
    summary.grown_fields[length] =
      operation.kind == opt::PUSH && !variable ? "1" : "n";
    summary.growth_conditions[length] = unconditional;
    break;
  case opt::INSERT:
    writes_receiver();
    summary.cost.cost_class = perf_costt::classt::LINEAR;
    summary.cost.paths.insert(length);
    summary.grown_fields[length] = variable ? "n" : "1";
    summary.steps[length] = variable ? "n" : "1";
    summary.growth_conditions[length] = unconditional;
    // an insertion at a position moves the items after it (F9c, for the
    // callers of a method that inserts)
    if(operation.position.has_value() && !operation.deque)
      summary.removals[length] = removal(perf_removal_kindt::INSERT);
    break;
  case opt::REMOVE:
    writes_receiver();
    summary.cost.cost_class = perf_costt::classt::LINEAR;
    summary.cost.paths.insert(length);
    summary.shrunk_fields.insert(length);
    // a removal by value searches the collection (F6 when the loop removes
    // one item per iteration: index the items to remove instead)
    if(!operation.position.has_value())
      search();
    // the removal searches or moves the items after it (F9c, for the
    // callers of a method that removes); removeAll, retainAll and removeIf
    // are one pass
    if(!operation.deque && !bulk)
    {
      summary.removals[length] = removal(
        operation.position.has_value() ? perf_removal_kindt::AT_INDEX
                                       : perf_removal_kindt::BY_VALUE);
    }
    break;
  case opt::POP:
    writes_receiver();
    summary.shrunk_fields.insert(length);
    break;
  case opt::CLEAR:
    writes_receiver();
    summary.reset_fields.insert(length);
    break;
  case opt::CONSTANT:
    break;
  }
  database.add(name, summary, perf_summary_sourcet::JVM_TABLE);
  table_functions()[name] = operation;
  ++statistics.table_functions;
}

irep_idt jvm_lowert::table_function(
  kindt kind,
  const methodt &method,
  const rowt &r,
  const code_typet &type,
  bool assumed)
{
  const std::string kind_text =
    assumed ? std::string{kind_name(kind)} + assumed_list_suffix
            : std::string{kind_name(kind)};
  const irep_idt name =
    "perf_jvm::" + kind_text + "." + method.name + ":" + method.parameters;
  if(goto_model.symbol_table.has_symbol(name))
    return name;
  code_typet t{{}, type.return_type()};
  for(std::size_t i = 0; i < type.parameters().size(); ++i)
  {
    const std::string base = "p" + std::to_string(i);
    const irep_idt parameter = id2string(name) + "::" + base;
    code_typet::parametert p{type.parameters()[i].type()};
    p.set_identifier(parameter);
    p.set_base_name(base);
    t.parameters().push_back(p);
    symbolt parameter_symbol{parameter, p.type(), ID_java};
    parameter_symbol.is_parameter = true;
    parameter_symbol.base_name = base;
    goto_model.symbol_table.insert(parameter_symbol);
  }
  symbolt symbol{name, t, ID_java};
  symbol.base_name = method.name;
  symbol.pretty_name =
    (kind == kindt::KOTLIN_COLLECTIONS || kind == kindt::KOTLIN_STRINGS)
      ? method.class_name + "." + method.name
      : kind_text + "." + method.name;
  goto_model.symbol_table.insert(symbol);
  perf_rust_operationt operation;
  operation.kind = r.kind;
  operation.position = r.position;
  operation.deque = r.deque;
  operation.collection = 0;
  summarise(name, operation, r.variable, false);
  return name;
}

irep_idt jvm_lowert::concat_function(const typet &variable_type)
{
  const auto existing = concat_functions.find(variable_type);
  if(existing != concat_functions.end())
    return existing->second;
  const irep_idt name =
    "perf_jvm::concat_into$" + std::to_string(concat_functions.size());
  code_typet type{{}, empty_typet{}};
  const irep_idt parameter = id2string(name) + "::variable";
  code_typet::parametert p{pointer_type(variable_type)};
  p.set_identifier(parameter);
  p.set_base_name("variable");
  type.parameters().push_back(p);
  symbolt parameter_symbol{parameter, p.type(), ID_java};
  parameter_symbol.is_parameter = true;
  parameter_symbol.base_name = "variable";
  goto_model.symbol_table.insert(parameter_symbol);
  symbolt symbol{name, type, ID_java};
  symbol.base_name = "concat_into";
  symbol.pretty_name = "concatenation assigned to its first operand";
  goto_model.symbol_table.insert(symbol);
  // walks the object the variable points to and grows it
  perf_rust_operationt operation;
  operation.kind = opt::INSERT;
  operation.collection = 0;
  summarise(name, operation, false, true);
  concat_functions.emplace(variable_type, name);
  return name;
}

std::optional<exprt> jvm_lowert::view_collection(const exprt &expr) const
{
  const exprt &e = strip(expr);
  if(e.id() != ID_symbol)
    return {};
  const auto v = views.find(to_symbol_expr(e).identifier());
  if(v == views.end())
    return {};
  return v->second.collection;
}

/// Replace the tests of the boolean \p flag in \p expr (`(int)flag != 0`,
/// `(int)flag == 0`, `flag`) by \p condition or its negation.
/// \return true if a test was replaced
bool replace_test(exprt &expr, const symbol_exprt &flag, const exprt &condition)
{
  if(
    (expr.id() == ID_equal || expr.id() == ID_notequal) &&
    expr.operands().size() == 2)
  {
    const exprt &a = strip(to_binary_expr(expr).lhs());
    const exprt &b = strip(to_binary_expr(expr).rhs());
    if((a == flag && b.is_zero()) || (b == flag && a.is_zero()))
    {
      expr = expr.id() == ID_notequal ? condition : not_exprt{condition};
      return true;
    }
  }
  if(strip(expr) == flag)
  {
    expr = condition;
    return true;
  }
  bool replaced = false;
  for(auto &operand : expr.operands())
    replaced |= replace_test(operand, flag, condition);
  return replaced;
}

/// \return the method that \p call calls, and whether the call is virtual
std::optional<methodt> called_method(const goto_programt::instructiont &call)
{
  const exprt &function = call.call_function();
  if(function.id() == ID_virtual_function)
    return split_method(id2string(function.get(ID_identifier)));
  if(function.id() == ID_symbol)
    return split_method(id2string(to_symbol_expr(function).identifier()));
  return {};
}

bool jvm_lowert::concatenation(goto_programt &body, goto_programt::targett call)
{
  // the call computes a concatenation whose first operand is a variable,
  // and the next assignment stores its result in that variable
  const exprt lhs = call->call_lhs();
  if(lhs.id() != ID_symbol)
    return false;
  const auto method = called_method(*call);
  if(!method.has_value())
    return false;
  const code_function_callt::argumentst arguments = call->call_arguments();
  std::optional<exprt> first;
  const std::string &c = method->class_name;
  if(
    c == "java.lang.invoke.StringConcatFactory" &&
    method->name.compare(0, 10, "makeConcat") == 0 && !arguments.empty())
  {
    first = strip(arguments.front());
  }
  else if(
    c == "java.lang.String" && method->name == "concat" &&
    arguments.size() == 2)
  {
    first = strip(arguments.front());
  }
  else if(
    (c == "kotlin.collections.CollectionsKt" ||
     c == "kotlin.collections.CollectionsKt___CollectionsKt") &&
    method->name == "plus" && arguments.size() == 2)
  {
    first = strip(arguments.front());
  }
  else if(
    c == "java.util.Arrays" && method->name == "copyOf" &&
    arguments.size() == 2)
  {
    // growth by a constant (`Arrays.copyOf(a, a.length + 1)`), not by a
    // factor
    const exprt &length = strip(arguments[1]);
    if(
      length.id() == ID_plus && length.operands().size() == 2 &&
      (strip(length.operands()[0]).is_constant() ||
       strip(length.operands()[1]).is_constant()))
    {
      first = strip(arguments.front());
    }
  }
  else if(
    (c == "java.lang.StringBuilder" || c == "java.lang.StringBuffer") &&
    method->name == "toString" && arguments.size() == 1)
  {
    // the builder is fresh, and the first append (or the constructor)
    // takes the variable
    exprt builder = strip(arguments.front());
    for(std::size_t depth = 0; depth < 32 && builder.id() == ID_symbol; ++depth)
    {
      const irep_idt &id = to_symbol_expr(builder).identifier();
      if(id2string(id).find("::new_tmp") != std::string::npos)
        break;
      const auto d = definitions.find(id);
      if(d == definitions.end() || d->second.size() != 1)
        return false;
      const auto &definition = *d->second.front();
      if(!definition.is_function_call())
        return false;
      const auto m = called_method(definition);
      if(
        !m.has_value() || m->name != "append" ||
        definition.call_arguments().size() != 2)
      {
        return false;
      }
      first = strip(definition.call_arguments()[1]);
      builder = strip(definition.call_arguments()[0]);
    }
    if(builder.id() != ID_symbol)
      return false;
    // new StringBuilder(s): the constructor's argument comes first
    for(auto it = body.instructions.begin(); it != call; ++it)
    {
      if(
        it->is_function_call() && it->call_arguments().size() == 2 &&
        strip(it->call_arguments()[0]) == builder)
      {
        const auto m = called_method(*it);
        if(m.has_value() && m->name == "<init>")
          first = strip(it->call_arguments()[1]);
      }
    }
    // String.valueOf(s)
    if(first.has_value() && first->id() == ID_symbol)
    {
      const auto d = definitions.find(to_symbol_expr(*first).identifier());
      if(
        d != definitions.end() && d->second.size() == 1 &&
        d->second.front()->is_function_call())
      {
        const auto m = called_method(*d->second.front());
        if(
          m.has_value() && m->class_name == "java.lang.String" &&
          m->name == "valueOf" &&
          d->second.front()->call_arguments().size() == 1)
        {
          first = strip(d->second.front()->call_arguments()[0]);
        }
      }
    }
  }
  if(!first.has_value() || first->id() != ID_symbol)
    return false;
  // the result goes back into the first operand
  auto next = std::next(call);
  while(next != body.instructions.end() && (next->is_dead() || next->is_decl()))
    ++next;
  if(
    next == body.instructions.end() || !next->is_assign() ||
    strip(next->assign_rhs()) != lhs || next->assign_lhs() != *first)
  {
    return false;
  }
  const exprt variable = *first;
  const irep_idt function = concat_function(variable.type());
  const symbolt &symbol = ns.lookup(function);
  *call = goto_programt::make_function_call(
    code_function_callt{symbol.symbol_expr(), {address_of_exprt{variable}}},
    call->source_location());
  next->turn_into_skip();
  ++statistics.concatenations;
  return true;
}

void jvm_lowert::operator()(const irep_idt &function, goto_programt &body)
{
  function_id = function;
  views.clear();
  compute_definitions(body);
  // concatenations first: they look at the calls of a StringBuilder chain
  // before these are redirected to table functions
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    if(it->is_function_call())
      concatenation(body, it);
  }
  compute_definitions(body);
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    // copies of iterators (`it = (Iterator) tmp`)
    if(it->is_assign() && it->assign_lhs().id() == ID_symbol)
    {
      const exprt &rhs = strip(it->assign_rhs());
      if(rhs.id() == ID_symbol)
      {
        const auto v = views.find(to_symbol_expr(rhs).identifier());
        if(v != views.end())
        {
          const viewt copy = v->second;
          views[to_symbol_expr(it->assign_lhs()).identifier()] = copy;
        }
      }
      continue;
    }
    if(!it->is_function_call())
      continue;
    const auto method = called_method(*it);
    if(!method.has_value())
      continue;
    // copies: the instruction is replaced below
    const exprt lhs = it->call_lhs();
    const code_function_callt::argumentst arguments = it->call_arguments();

    // iterator methods on a view
    if(!arguments.empty())
    {
      const exprt &receiver = strip(arguments.front());
      const auto v = receiver.id() == ID_symbol
                       ? views.find(to_symbol_expr(receiver).identifier())
                       : views.end();
      if(
        v != views.end() && v->second.cursor.has_value() &&
        arguments.size() == 1 &&
        (method->name == "hasNext" || method->name == "next") &&
        method->parameters == "()")
      {
        const symbol_exprt &cursor = *v->second.cursor;
        const source_locationt location = it->source_location();
        if(method->name == "hasNext")
        {
          const binary_relation_exprt less{
            cursor, ID_lt, size_of(v->second.collection)};
          if(lhs.is_nil())
            it->turn_into_skip();
          else if(lhs.id() == ID_symbol)
          {
            *it = goto_programt::make_assignment(
              lhs,
              typecast_exprt::conditional_cast(less, lhs.type()),
              location);
            // the branch on the result compares the cursor directly, so
            // that the loop is a counted loop
            auto branch = std::next(it);
            for(std::size_t k = 0; k < 3 && branch != body.instructions.end();
                ++k, ++branch)
            {
              if(!branch->is_goto())
                continue;
              exprt guard = branch->condition();
              if(replace_test(guard, to_symbol_expr(lhs), less))
              {
                branch->condition_nonconst() = guard;
                // loop heads of `for (x : c)` have no line
                if(branch->source_location().get_line().empty())
                  branch->source_location_nonconst() = location;
              }
              break;
            }
          }
          ++statistics.iterator_loops;
        }
        else
        {
          const plus_exprt increment{cursor, from_integer(1, cursor.type())};
          if(lhs.is_nil())
          {
            *it = goto_programt::make_assignment(cursor, increment, location);
          }
          else
          {
            const exprt value = lhs;
            *it = goto_programt::make_assignment(cursor, increment, location);
            it = body.insert_after(
              it,
              goto_programt::make_assignment(
                value,
                side_effect_expr_nondett{value.type(), location},
                location));
          }
        }
        continue;
      }
    }

    // static functions of Kotlin's standard library take the receiver first
    const auto static_kind = class_kind(method->class_name);
    if(!static_kind.has_value() || arguments.empty())
      continue;
    kindt kind = *static_kind;
    exprt receiver = arguments.front();
    // a view's operations are those of its collection (keySet().contains)
    if(const auto collection = view_collection(receiver))
    {
      receiver = *collection;
      const auto k = allocation_kind(*collection, 0);
      if(k.has_value())
        kind = *k;
    }
    if(!concrete(kind) || kind == kindt::SET || kind == kindt::MAP)
    {
      const auto k = allocation_kind(receiver, 0);
      if(k.has_value() && *k != kind)
      {
        kind = *k;
        ++statistics.resolved_receivers;
      }
    }
    bulk_call(*it, *method, kind);
    auto r = table_row(kind, method->name, method->parameters);
    // A Collection or List whose implementation is not known: searches and
    // positional operations cost what they cost on an ArrayList, the most
    // used implementation, but only in recall mode, where the findings are
    // reported with low confidence (perf_jvm_assumed_list).
    bool assumed = false;
    if(!r.has_value() && (kind == kindt::COLLECTION || kind == kindt::LIST))
    {
      const auto list_row =
        table_row(kindt::ARRAY_LIST, method->name, method->parameters);
      if(list_row.has_value())
      {
        ++statistics.unresolved_receivers;
        if(recall && list_row->kind != opt::CONSTANT)
        {
          r = list_row;
          assumed = true;
        }
      }
    }
    if(!r.has_value())
      continue;
    // positional operations at the front of a linked list cost a constant
    if(
      kind == kindt::LINKED_LIST && r->position.has_value() &&
      *r->position < arguments.size() &&
      strip(arguments[*r->position]).is_zero())
    {
      r->kind = r->kind == opt::REMOVE ? opt::POP : opt::PUSH;
      r->position.reset();
    }
    const source_locationt location = it->source_location();
    if(r->kind == opt::LEN || r->kind == opt::IS_EMPTY)
    {
      ++statistics.accessors;
      if(lhs.is_nil())
      {
        it->turn_into_skip();
        continue;
      }
      exprt value = size_of(receiver);
      if(r->kind == opt::IS_EMPTY)
        value = equal_exprt{value, from_integer(0, value.type())};
      *it = goto_programt::make_assignment(
        lhs, typecast_exprt::conditional_cast(value, lhs.type()), location);
      continue;
    }
    // the call of a function without a body that the table describes
    const symbolt *callee = nullptr;
    code_typet type{{}, lhs.is_nil() ? typet{empty_typet{}} : lhs.type()};
    if(it->call_function().id() == ID_symbol)
    {
      callee = goto_model.symbol_table.lookup(
        to_symbol_expr(it->call_function()).identifier());
    }
    else
    {
      callee =
        goto_model.symbol_table.lookup(it->call_function().get(ID_identifier));
    }
    if(callee != nullptr && callee->type.id() == ID_code)
      type = to_code_type(callee->type);
    else
    {
      for(const auto &argument : arguments)
        type.parameters().push_back(code_typet::parametert{argument.type()});
    }
    if(type.parameters().size() != arguments.size())
      continue;
    code_function_callt::argumentst new_arguments = arguments;
    new_arguments.front() = receiver;
    methodt table_method = *method;
    if(r->front)
    {
      // remove(0): the position is the second argument
      new_arguments.resize(1);
      new_arguments.push_back(from_integer(0, signedbv_typet{32}));
      type.parameters().erase(
        std::next(type.parameters().begin()), type.parameters().end());
      type.parameters().push_back(code_typet::parametert{signedbv_typet{32}});
      table_method.parameters = "(I)";
      table_method.name = "remove";
    }
    const irep_idt name = table_function(kind, table_method, *r, type, assumed);
    for(std::size_t i = 0; i < new_arguments.size(); ++i)
    {
      new_arguments[i] = typecast_exprt::conditional_cast(
        new_arguments[i],
        to_code_type(ns.lookup(name).type).parameters()[i].type());
    }
    *it = goto_programt::make_function_call(
      code_function_callt{lhs, ns.lookup(name).symbol_expr(), new_arguments},
      location);
    ++statistics.table_calls;
    if(r->view && lhs.id() == ID_symbol)
    {
      viewt v{receiver, {}};
      // iterators get a cursor
      if(
        method->name == "iterator" || method->name == "listIterator" ||
        method->name == "descendingIterator")
      {
        v.cursor = new_local("cursor", signedbv_typet{32});
        it =
          body.insert_after(it, goto_programt::make_decl(*v.cursor, location));
        it = body.insert_after(
          it,
          goto_programt::make_assignment(
            *v.cursor, from_integer(0, signedbv_typet{32}), location));
      }
      views[to_symbol_expr(lhs).identifier()] = v;
    }
  }
}

/// \return the kind of the JDK class that \p type (a pointer to a class)
///   points to, if it is a class of the table
std::optional<kindt> static_kind(const typet &type)
{
  if(type.id() != ID_pointer)
    return {};
  const typet &base = to_pointer_type(type).base_type();
  if(base.id() != ID_struct_tag)
    return {};
  const std::string tag = id2string(to_struct_tag_type(base).get_identifier());
  if(tag.compare(0, 6, "java::") != 0)
    return {};
  return class_kind(tag.substr(6));
}

/// \return the name of \p kind with an indefinite article ("an ArrayList")
std::string with_article(kindt kind)
{
  const std::string name = kind_name(kind);
  return (std::strchr("AEIOU", name.front()) != nullptr ? "an " : "a ") + name;
}

/// \return true for the kinds whose `contains` is linear in their size
bool linear_contains(kindt kind)
{
  return kind == kindt::ARRAY_LIST || kind == kindt::LINKED_LIST ||
         kind == kindt::LIST || kind == kindt::DEQUE ||
         kind == kindt::PRIORITY_QUEUE;
}

std::optional<kindt>
jvm_lowert::call_result_kind(const goto_programt::instructiont &call)
{
  const exprt &function = call.call_function();
  const irep_idt identifier = function.id() == ID_symbol
                                ? to_symbol_expr(function).identifier()
                                : function.get(ID_identifier);
  // the declared return type (`Lists.newArrayList:()Ljava/util/ArrayList;`)
  const std::string &name = id2string(identifier);
  const std::size_t close = name.rfind(')');
  if(
    close != std::string::npos && close + 2 < name.size() &&
    name[close + 1] == 'L' && name.back() == ';')
  {
    std::string returned = name.substr(close + 2, name.size() - close - 3);
    std::replace(returned.begin(), returned.end(), '/', '.');
    const auto k = class_kind(returned);
    if(k.has_value() && *k != kindt::COLLECTION)
      return k;
  }
  // what a method of the model returns
  const auto r = returns.find(identifier);
  if(r != returns.end())
    return r->second;
  return {};
}

std::optional<kindt>
jvm_lowert::argument_kind(const exprt &expr, std::size_t depth)
{
  if(const auto k = allocation_kind(expr, 0))
    return k;
  const exprt &e = strip(expr);
  if(depth < 4 && e.id() == ID_symbol)
  {
    const auto d = definitions.find(to_symbol_expr(e).identifier());
    if(d != definitions.end() && d->second.size() == 1)
    {
      const auto &definition = *d->second.front();
      if(definition.is_function_call())
      {
        if(const auto k = call_result_kind(definition))
          return k;
      }
      else if(definition.is_assign())
      {
        if(const auto k = argument_kind(definition.assign_rhs(), depth + 1))
          return k;
      }
    }
  }
  return static_kind(e.type());
}

void jvm_lowert::return_kinds()
{
  // two rounds: a method that returns what another method returns
  for(std::size_t round = 0; round < 2; ++round)
  {
    for(auto &entry : goto_model.goto_functions.function_map)
    {
      if(!entry.second.body_available() || returns.count(entry.first) != 0)
        continue;
      function_id = entry.first;
      compute_definitions(entry.second.body);
      std::optional<kindt> kind;
      bool known = false;
      bool mixed = false;
      for(const auto &instruction : entry.second.body.instructions)
      {
        if(!instruction.is_set_return_value())
          continue;
        const exprt &value = strip(instruction.return_value());
        if(value.is_constant())
          continue;
        const auto k = argument_kind(value, 0);
        if(!k.has_value() || (known && kind != k))
          mixed = true;
        kind = k;
        known = true;
      }
      if(known && !mixed && kind.has_value() && *kind != kindt::COLLECTION)
        returns.emplace(entry.first, *kind);
    }
  }
  definitions.clear();
}

void jvm_lowert::bulk_call(
  const goto_programt::instructiont &call,
  const methodt &method,
  kindt kind)
{
  const bool remove = method.name == "removeAll" || method.name == "retainAll";
  const bool contains = method.name == "containsAll";
  const code_function_callt::argumentst &arguments = call.call_arguments();
  if(
    (!remove && !contains) || method.parameters != "(Ljava/util/Collection;)" ||
    arguments.size() != 2 || kind == kindt::MAP || kind == kindt::STRING ||
    kind == kindt::BUILDER || kind == kindt::KOTLIN_COLLECTIONS ||
    kind == kindt::KOTLIN_STRINGS)
  {
    return;
  }
  // a method of the same name that passes its own argument on
  // (FastArrayList.containsAll(c) calling its list's containsAll(c)) has the
  // cost its callers expect
  const auto enclosing = split_method(id2string(function_id));
  const exprt &passed = strip(arguments[1]);
  const symbolt *parameter =
    passed.id() == ID_symbol
      ? goto_model.symbol_table.lookup(to_symbol_expr(passed).identifier())
      : nullptr;
  if(
    enclosing.has_value() && enclosing->name == method.name &&
    parameter != nullptr && parameter->is_parameter)
  {
    return;
  }
  perf_findingt record;
  record.finding_class = "F6";
  record.pattern = "J1";
  record.function = function_id;
  record.site_location = call.source_location();
  record.loop_location = call.source_location();
  record.callee = "java::" + method.class_name + "." + method.name;
  record.operation = method.name + "(...)";
  record.work.kind = perf_workt::kindt::SEARCH;
  if(contains)
  {
    // AbstractCollection.containsAll: this.contains(e) for each e of the
    // argument
    if(!linear_contains(kind))
      return;
    record.size_expression =
      "containsAll searches the receiver (" + with_article(kind) +
      ") once per item of the argument: O(n*m) for n items in the argument "
      "and m in the receiver";
    record.fix =
      "test against a hash set of the receiver (new HashSet<>(c)."
      "containsAll(other)), or keep the items in a set";
    record.notes.push_back(
      "the JDK's containsAll (AbstractCollection.containsAll) calls the "
      "receiver's contains for each item of the argument, and contains of " +
      with_article(kind) + " is linear");
    bulk_calls.push_back(record);
    return;
  }
  const auto argument = argument_kind(arguments[1], 0);
  const bool unknown = !argument.has_value() || *argument == kindt::COLLECTION;
  if(!unknown && !linear_contains(*argument))
    return;
  if(unknown)
  {
    if(!recall)
      return;
    record.low_confidence =
      "the argument's implementation is not known: a list is assumed";
  }
  const std::string argument_text =
    unknown ? std::string{"a list (assumed)"} : with_article(*argument);
  record.size_expression =
    method.name + " calls contains of the argument (" + argument_text +
    ") once per item of the receiver: O(n*m) for n items in the receiver "
    "and m in the argument";
  record.fix = "pass a hash set (" + method.name +
               "(new HashSet<>(c))), or keep the items to " +
               (method.name == "removeAll" ? "remove" : "keep") + " in a set";
  record.notes.push_back(
    "the JDK's " + method.name + " (" +
    (kind == kindt::SET && method.name == "removeAll"
       ? std::string{"AbstractSet.removeAll, when the set is not larger "
                     "than the argument"}
       : std::
           string{"AbstractCollection." + method.name + ", ArrayList.batchRemove"}) +
    ") calls the argument's contains for each item of the receiver, and "
    "contains of " +
    argument_text + " is linear");
  bulk_calls.push_back(record);
}

void jvm_lowert::devirtualise(const irep_idt &function, goto_programt &body)
{
  static const std::size_t max_targets = 16;
  std::vector<goto_programt::targett> calls;
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    if(
      it->is_function_call() && it->call_function().id() == ID_virtual_function)
    {
      calls.push_back(it);
    }
  }
  for(auto it : calls)
  {
    dispatch_table_entriest table;
    collect_virtual_function_callees(
      it->call_function(), goto_model.symbol_table, class_hierarchy, table);
    std::set<irep_idt> targets;
    for(const auto &entry : table)
    {
      if(!entry.symbol_expr.has_value())
        continue;
      const auto f = goto_model.goto_functions.function_map.find(
        entry.symbol_expr->identifier());
      if(
        f != goto_model.goto_functions.function_map.end() &&
        f->second.body_available())
        targets.insert(entry.symbol_expr->identifier());
    }
    if(targets.size() >= 2 && targets.size() <= max_targets)
    {
      remove_virtual_function(
        goto_model,
        function,
        body,
        it,
        table,
        virtual_dispatch_fallback_actiont::CALL_LAST_FUNCTION);
      ++statistics.dispatched_calls;
      continue;
    }
    // the implementations without a body (stubs of the platform's classes
    // that library classes inherit from)
    std::set<irep_idt> stubs;
    for(const auto &entry : table)
    {
      if(entry.symbol_expr.has_value())
        stubs.insert(entry.symbol_expr->identifier());
    }
    irep_idt callee;
    if(targets.size() == 1)
    {
      callee = *targets.begin();
      ++statistics.direct_calls;
    }
    else if(
      targets.empty() && stubs.size() == 1 &&
      goto_model.symbol_table.has_symbol(*stubs.begin()))
    {
      // `tracker.clear()` on a class that inherits Reference.clear
      callee = *stubs.begin();
      auto &f = goto_model.goto_functions.function_map[callee];
      if(!f.body_available())
        f.set_parameter_identifiers(to_code_type(ns.lookup(callee).type));
      ++statistics.direct_calls;
    }
    else
    {
      // no implementation with a body (stubs of the JDK), or too many:
      // a function without a body, of unknown cost
      callee = "perf_jvm::opaque::" +
               id2string(it->call_function().get(ID_identifier));
      if(!goto_model.symbol_table.has_symbol(callee))
      {
        const symbolt *declared = goto_model.symbol_table.lookup(
          it->call_function().get(ID_identifier));
        typet type = declared != nullptr ? declared->type : typet{};
        if(type.id() != ID_code)
        {
          code_typet t{
            {},
            it->call_lhs().is_nil() ? typet{empty_typet{}}
                                    : it->call_lhs().type()};
          for(const auto &argument : it->call_arguments())
            t.parameters().push_back(code_typet::parametert{argument.type()});
          type = t;
        }
        symbolt symbol{callee, type, ID_java};
        symbol.base_name = it->call_function().get(ID_C_base_name);
        symbol.pretty_name =
          declared != nullptr ? declared->pretty_name : callee;
        goto_model.symbol_table.insert(symbol);
        goto_model.goto_functions.function_map[callee]
          .set_parameter_identifiers(to_code_type(type));
      }
      ++statistics.opaque_calls;
    }
    const symbolt &symbol = ns.lookup(callee);
    code_function_callt::argumentst arguments = it->call_arguments();
    const auto &parameters = to_code_type(symbol.type).parameters();
    if(parameters.size() == arguments.size())
    {
      for(std::size_t i = 0; i < arguments.size(); ++i)
      {
        arguments[i] =
          typecast_exprt::conditional_cast(arguments[i], parameters[i].type());
      }
    }
    exprt lhs = it->call_lhs();
    *it = goto_programt::make_function_call(
      code_function_callt{lhs, symbol.symbol_expr(), arguments},
      it->source_location());
  }
}
/// \return true if the JDK or Kotlin function \p method has no effect on
///   the collections and strings of the caller: methods of immutable value
///   classes, and by convention equals, hashCode, compareTo and toString
bool pure_method(const methodt &method)
{
  static const std::set<std::string> classes = {
    "java.lang.Integer",
    "java.lang.Long",
    "java.lang.Short",
    "java.lang.Byte",
    "java.lang.Character",
    "java.lang.Boolean",
    "java.lang.Double",
    "java.lang.Float",
    "java.lang.Number",
    "java.lang.Math",
    "java.lang.StrictMath",
    "java.lang.Enum",
    "java.lang.String",
    "java.util.Objects",
    "java.util.Optional",
    "kotlin.jvm.internal.Intrinsics",
  };
  if(classes.count(method.class_name) != 0)
    return true;
  // copies into a new array
  if(
    method.class_name == "java.util.Arrays" &&
    method.name.compare(0, 6, "copyOf") == 0)
  {
    return true;
  }
  if(method.name == "equals" && method.parameters == "(Ljava/lang/Object;)")
    return true;
  if(
    (method.name == "hashCode" || method.name == "toString") &&
    method.parameters == "()")
  {
    return true;
  }
  if(method.name == "compareTo" || method.name == "compare")
    return true;
  return false;
}

/// \return true if \p class_name is a class of the Java platform or of
///   the Kotlin and Scala standard libraries (stubs: not on the class path)
bool platform_class(const std::string &class_name)
{
  for(const char *prefix :
      {"java.", "javax.", "jdk.", "sun.", "com.sun.", "kotlin.", "scala."})
  {
    if(class_name.compare(0, std::strlen(prefix), prefix) == 0)
      return true;
  }
  return false;
}

/// \return true if \p method is the constructor of a JDK class or of a
///   class of the table: it initialises the object it is called on
bool jdk_constructor(const methodt &method)
{
  return method.name == "<init>" &&
         (method.class_name == "java.lang.Object" ||
          class_kind(method.class_name).has_value() ||
          method.class_name.compare(0, 10, "java.lang.") == 0 ||
          method.class_name.compare(0, 10, "java.util.") == 0);
}
} // namespace

bool perf_is_jvm_model(const goto_modelt &goto_model)
{
  for(const auto &entry : goto_model.goto_functions.function_map)
  {
    const symbolt *symbol = goto_model.symbol_table.lookup(entry.first);
    if(symbol != nullptr && symbol->mode == ID_java)
      return true;
  }
  return false;
}

std::optional<perf_rust_operationt>
perf_jvm_operation(const irep_idt &function, const namespacet &)
{
  const auto &functions = table_functions();
  const auto entry = functions.find(function);
  if(entry == functions.end())
    return {};
  return entry->second;
}

bool perf_jvm_assumed_list(const perf_findingt &finding)
{
  auto mentions = [](const std::string &text)
  { return text.find(assumed_list_suffix) != std::string::npos; };
  if(mentions(id2string(finding.callee)) || mentions(finding.operation))
    return true;
  for(const auto &note : finding.notes)
  {
    if(mentions(note))
      return true;
  }
  return false;
}

perf_jvm_statisticst perf_jvm_lower(
  goto_modelt &goto_model,
  perf_summary_databaset &database,
  std::set<irep_idt> &exported,
  bool recall,
  std::vector<perf_findingt> &bulk_calls)
{
  perf_jvm_statisticst statistics;
  jvm_lowert lower{goto_model, database, statistics, recall};
  lower.field_kinds();
  lower.return_kinds();
  std::vector<irep_idt> functions;
  for(const auto &entry : goto_model.goto_functions.function_map)
  {
    if(entry.second.body_available())
      functions.push_back(entry.first);
  }
  for(const auto &name : functions)
  {
    goto_functiont &function = goto_model.goto_functions.function_map[name];
    lower(name, function.body);
  }
  bulk_calls = std::move(lower.bulk_calls);
  for(const auto &name : functions)
  {
    goto_functiont &function = goto_model.goto_functions.function_map[name];
    lower.devirtualise(name, function.body);
  }
  goto_model.goto_functions.update();
  // Instructions without a line (declarations at the head of `for (x : c)`
  // loops, which are the loops' headers) take the line of the next
  // instruction, for reports.
  for(const auto &name : functions)
  {
    goto_programt &body = goto_model.goto_functions.function_map[name].body;
    for(auto it = body.instructions.rbegin(); it != body.instructions.rend();
        ++it)
    {
      if(
        !it->source_location().get_line().empty() ||
        it == body.instructions.rbegin())
        continue;
      const auto &next = *std::prev(it);
      if(!next.source_location().get_line().empty())
        it->source_location_nonconst() = next.source_location();
    }
  }
  // functions without a body of the JDK that do not modify the caller's
  // collections
  for(auto &entry : goto_model.goto_functions.function_map)
  {
    if(entry.second.body_available())
      continue;
    std::string name = id2string(entry.first);
    const std::string opaque = "perf_jvm::opaque::";
    if(name.compare(0, opaque.size(), opaque) == 0)
      name = name.substr(opaque.size());
    const auto method = split_method(name);
    if(!method.has_value())
      continue;
    const bool constructor = jdk_constructor(*method);
    const bool pure = pure_method(*method);
    const bool platform = platform_class(method->class_name);
    if(
      (!constructor && !pure && !platform) ||
      database.find(entry.first) != nullptr)
    {
      continue;
    }
    function_summaryt summary;
    if(constructor)
      summary.effects.written_arguments.insert(0);
    else if(!pure)
    {
      // A method of the platform without a model: its cost is not known, it
      // may perform input and output, and write the objects passed to it,
      // but not the fields of the library's objects that it is not given
      // (an assumption: callbacks into the library are not followed).
      const symbolt *symbol = goto_model.symbol_table.lookup(entry.first);
      if(symbol == nullptr || symbol->type.id() != ID_code)
        continue;
      const auto &parameters = to_code_type(symbol->type).parameters();
      for(std::size_t i = 0; i < parameters.size(); ++i)
      {
        if(parameters[i].type().id() == ID_pointer)
          summary.effects.written_arguments.insert(i);
      }
      summary.effects.io = true;
      summary.effects.allocates = true;
      summary.cost.cost_class = perf_costt::classt::UNKNOWN;
      ++statistics.platform_functions;
    }
    summary.fingerprint = perf_fingerprint(entry.first, entry.second);
    database.add(entry.first, summary, perf_summary_sourcet::JVM_TABLE);
  }
  for(const auto &name : functions)
  {
    const symbolt *symbol = goto_model.symbol_table.lookup(name);
    if(symbol == nullptr || symbol->type.id() != ID_code)
      continue;
    const irep_idt &access = symbol->type.get(ID_access);
    if(access == ID_public || access == ID_protected)
      exported.insert(name);
  }
  return statistics;
}

/// \return \p text with Java function identifiers (`java::p.C.m:(I)V`)
///   replaced by their pretty names
static std::string demangle_text(const std::string &text, const namespacet &ns)
{
  std::string result;
  for(std::size_t i = 0; i < text.size();)
  {
    if(text.compare(i, 6, "java::") != 0)
    {
      result += text[i++];
      continue;
    }
    // up to the end of the descriptor: the return type ends the identifier
    std::size_t j = text.find(')', i);
    if(j == std::string::npos)
    {
      result += text[i++];
      continue;
    }
    ++j;
    while(j < text.size() && text[j] == '[')
      ++j;
    if(j < text.size() && text[j] == 'L')
    {
      const std::size_t semicolon = text.find(';', j);
      j = semicolon == std::string::npos ? text.size() : semicolon + 1;
    }
    else if(j < text.size())
      ++j;
    const std::string name = text.substr(i, j - i);
    const symbolt *symbol = nullptr;
    if(!ns.lookup(name, symbol) && !symbol->pretty_name.empty())
      result += id2string(symbol->pretty_name);
    else
      result += name;
    i = j;
  }
  return result;
}

bool perf_jvm_platform_method(const irep_idt &function)
{
  std::string name = id2string(function);
  const std::string opaque = "perf_jvm::opaque::";
  if(name.compare(0, opaque.size(), opaque) == 0)
    name = name.substr(opaque.size());
  const auto method = split_method(name);
  return method.has_value() && platform_class(method->class_name) &&
         !jdk_constructor(*method) && !pure_method(*method);
}

void perf_jvm_demangle(perf_findingt &finding, const namespacet &ns)
{
  finding.function = demangle_text(id2string(finding.function), ns);
  finding.callee = demangle_text(id2string(finding.callee), ns);
  finding.operation = demangle_text(finding.operation, ns);
  finding.size_expression = demangle_text(finding.size_expression, ns);
  finding.reason = demangle_text(finding.reason, ns);
  for(auto &note : finding.notes)
    note = demangle_text(note, ns);
  if(finding.size.has_value())
  {
    finding.size->reason = demangle_text(finding.size->reason, ns);
    finding.size->trip_count = demangle_text(finding.size->trip_count, ns);
    finding.size->work = demangle_text(finding.size->work, ns);
    for(auto &evidence : finding.size->evidence)
      evidence = demangle_text(evidence, ns);
  }
}

/// \return the location of the first instruction of \p body with a line
static source_locationt first_line(const goto_programt &body)
{
  for(const auto &instruction : body.instructions)
  {
    if(!instruction.source_location().get_line().empty())
      return instruction.source_location();
  }
  return source_locationt{};
}

std::vector<perf_findingt> perf_jvm_inherited_bulk(
  const goto_modelt &goto_model,
  const std::map<irep_idt, function_summaryt> &summaries)
{
  // the methods with a body, by class, keyed by name and parameters
  std::map<std::string, std::map<std::string, irep_idt>> methods;
  for(const auto &entry : goto_model.goto_functions.function_map)
  {
    if(!entry.second.body_available())
      continue;
    const auto method = split_method(id2string(entry.first));
    if(method.has_value())
    {
      methods[method->class_name].emplace(
        method->name + ":" + method->parameters, entry.first);
    }
  }
  const symbol_table_baset &symbol_table = goto_model.symbol_table;
  std::vector<perf_findingt> result;
  for(const auto &class_entry : methods)
  {
    const std::string &class_name = class_entry.first;
    const symbolt *symbol = symbol_table.lookup("java::" + class_name);
    if(
      platform_class(class_name) || symbol == nullptr || !symbol->is_type ||
      symbol->type.id() != ID_struct || symbol->type.get_bool(ID_abstract) ||
      symbol->type.get_bool(ID_interface))
    {
      continue;
    }
    // the superclasses of the library, up to the first class of the platform
    std::vector<std::string> chain{class_name};
    std::string platform_base;
    for(std::size_t depth = 0; depth < 16; ++depth)
    {
      const symbolt *s = symbol_table.lookup("java::" + chain.back());
      if(s == nullptr || s->type.id() != ID_struct)
        break;
      const auto &bases = to_struct_type(s->type).bases();
      if(bases.empty())
        break;
      const std::string base = id2string(bases.front().type().get_identifier());
      if(base.compare(0, 6, "java::") != 0)
        break;
      if(platform_class(base.substr(6)))
      {
        platform_base = base.substr(6);
        break;
      }
      chain.push_back(base.substr(6));
    }
    // the implementation in the library of a method, if any
    auto defined = [&](const std::string &key) -> std::optional<irep_idt>
    {
      for(const auto &c : chain)
      {
        const auto m = methods.find(c);
        if(m == methods.end())
          continue;
        for(const auto &entry : m->second)
        {
          if(entry.first.compare(0, key.size(), key) == 0)
            return entry.second;
        }
      }
      return {};
    };
    const std::string pretty =
      symbol->pretty_name.empty() ? class_name : id2string(symbol->pretty_name);
    perf_findingt record;
    record.finding_class = "F6";
    record.pattern = "J1";
    record.work.kind = perf_workt::kindt::SEARCH;
    // containsAll of a collection or set view without its own contains
    if(
      (platform_base == "java.util.AbstractCollection" ||
       platform_base == "java.util.AbstractSet" ||
       platform_base == "java.util.AbstractQueue") &&
      !defined("contains:(Ljava/lang/Object;)").has_value() &&
      !defined("containsAll:(Ljava/util/Collection;)").has_value())
    {
      const auto iterator = defined("iterator:()");
      if(iterator.has_value())
      {
        perf_findingt finding = record;
        finding.function = pretty + ".containsAll(java.util.Collection)";
        finding.site_location =
          first_line(goto_model.goto_functions.function_map.at(*iterator).body);
        finding.loop_location = finding.site_location;
        finding.callee = "java::" + platform_base + ".containsAll";
        finding.operation = "inherited " + platform_base + ".containsAll";
        finding.size_expression =
          "containsAll calls contains once per item of the argument, and the "
          "inherited contains walks the iterator: O(n*m) for n items in the "
          "argument and m in the collection";
        finding.fix =
          "override contains (and containsAll) with a lookup in the "
          "underlying structure, or let containsAll copy this collection "
          "into a hash set once";
        finding.notes.push_back(
          "`" + pretty + "` extends " + platform_base +
          " and overrides neither contains(Object) nor "
          "containsAll(Collection): AbstractCollection.contains walks "
          "iterator() (`" +
          id2string(*iterator) + "`)");
        result.push_back(finding);
      }
    }
    // removals one at a time through the iterator of an array-backed list
    if(platform_base != "java.util.AbstractList")
      continue;
    const auto remove = defined("remove:(I)");
    if(
      !remove.has_value() || defined("iterator:()").has_value() ||
      defined("listIterator:()").has_value() ||
      defined("listIterator:(I)").has_value())
    {
      continue;
    }
    const auto summary = summaries.find(*remove);
    if(summary == summaries.end())
      continue;
    const perf_removalt *shift = nullptr;
    for(const auto &entry : summary->second.removals)
    {
      if(
        (entry.second.kind == perf_removal_kindt::AT_INDEX &&
         entry.second.position == std::optional<std::size_t>{1}) ||
        entry.second.kind == perf_removal_kindt::FRONT)
      {
        shift = &entry.second;
        break;
      }
    }
    if(shift == nullptr)
      continue;
    std::vector<std::string> inherited;
    for(const char *key :
        {"removeIf:(Ljava/util/function/Predicate;)",
         "removeAll:(Ljava/util/Collection;)",
         "retainAll:(Ljava/util/Collection;)"})
    {
      if(!defined(key).has_value())
        inherited.push_back(
          std::string{key}.substr(0, std::strchr(key, ':') - key));
    }
    if(!defined("removeRange:(II)").has_value())
    {
      inherited.push_back("removeRange");
      if(!defined("clear:()").has_value())
        inherited.push_back("clear");
    }
    if(inherited.empty())
      continue;
    static const std::map<std::string, std::string> parameters = {
      {"removeIf", "(java.util.function.Predicate)"},
      {"removeAll", "(java.util.Collection)"},
      {"retainAll", "(java.util.Collection)"},
      {"removeRange", "(int, int)"},
      {"clear", "()"}};
    std::string list;
    for(const auto &name : inherited)
      list += (list.empty() ? "" : ", ") + name;
    perf_findingt finding = record;
    finding.function =
      pretty + "." + inherited.front() + parameters.at(inherited.front());
    finding.site_location =
      first_line(goto_model.goto_functions.function_map.at(*remove).body);
    finding.loop_location = finding.site_location;
    finding.callee = "java::java.util.AbstractList." + inherited.front();
    finding.operation = "inherited " + list;
    finding.size_expression =
      "the inherited methods remove one item at a time through the list's "
      "iterator, and each remove(int) moves the items after it: O(n*k) for "
      "k items removed from n";
    finding.fix =
      "override them to delegate to the underlying list (removeIf, "
      "removeAll, retainAll, subList(from, to).clear()), which remove in "
      "one pass";
    finding.notes.push_back(
      "`" + pretty +
      "` extends java.util.AbstractList, does not override its iterators, "
      "and inherits " +
      list + "; its remove(int) (`" + id2string(*remove) +
      "`) removes through `" + shift->operation + "`" +
      (shift->where.empty() ? std::string{} : " in " + shift->where) +
      ", which moves the items after the index (AbstractList.removeRange, "
      "used by clear and subList().clear(), and Collection.removeIf, "
      "AbstractCollection.removeAll and retainAll call the iterator's "
      "remove per item)");
    result.push_back(finding);
  }
  return result;
}
