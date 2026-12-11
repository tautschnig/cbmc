/*******************************************************************\

Module: Performance findings: Rust standard collections

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: Rust standard collections

#include "perf_rust.h"

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/expr_iterator.h>
#include <util/expr_util.h>
#include <util/find_symbols.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/rename_symbol.h>
#include <util/replace_symbol.h>
#include <util/simplify_expr.h>
#include <util/std_code.h>
#include <util/std_expr.h>
#include <util/symbol_table.h>

#include <goto-programs/goto_model.h>
#include <goto-programs/remove_unreachable.h>

#include "perf_findings.h"
#include "perf_function_pointers.h"
#include "perf_summary.h"
#include "perf_util.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <tuple>

/// \return \p name with generic argument lists removed; the type of an
///   inherent impl of a slice is written `[T]`
static std::string strip_generics(const std::string &name)
{
  std::string result;
  const std::size_t n = name.size();
  for(std::size_t i = 0; i < n; ++i)
  {
    const char c = name[i];
    if(c != '<')
    {
      result += c;
      continue;
    }
    const bool after_identifier =
      !result.empty() &&
      (std::isalnum(static_cast<unsigned char>(result.back())) != 0 ||
       result.back() == '_' || result.back() == '\'');
    const bool turbofish =
      result.size() >= 2 && result.compare(result.size() - 2, 2, "::") == 0;
    if(!after_identifier && !turbofish)
    {
      // a qualified path `<T as Trait>`
      result += c;
      continue;
    }
    // find the matching '>' (not the one of `->`)
    std::size_t depth = 0;
    std::size_t j = i;
    for(; j < n; ++j)
    {
      if(name[j] == '<')
        ++depth;
      else if(name[j] == '>' && !(j > 0 && name[j - 1] == '-'))
      {
        if(--depth == 0)
          break;
      }
    }
    const std::string inner = name.substr(i + 1, j - i - 1);
    if(turbofish && inner.compare(0, 5, "impl ") == 0)
    {
      // `core::slice::<impl [u32]>::contains`: keep the impl, generalise
      // the element type
      std::string target = strip_generics(inner.substr(5));
      std::string generalised;
      std::size_t brackets = 0;
      for(const char d : target)
      {
        if(d == '[')
        {
          if(brackets++ == 0)
            generalised += "[T";
        }
        else if(d == ']')
        {
          if(--brackets == 0)
            generalised += ']';
        }
        else if(brackets == 0)
          generalised += d;
      }
      result += "<impl " + generalised + ">";
    }
    else if(turbofish)
      result.resize(result.size() - 2);
    i = j;
  }
  return result;
}

/// \return \p name without the `std::`, `core::` and `alloc::` prefixes of
///   its paths
static std::string strip_crates(const std::string &name)
{
  std::string result;
  for(std::size_t i = 0; i < name.size();)
  {
    const bool start =
      result.empty() ||
      !(std::isalnum(static_cast<unsigned char>(result.back())) != 0 ||
        result.back() == '_' || result.back() == ':');
    bool skipped = false;
    if(start)
    {
      for(const char *prefix : {"std::", "core::", "alloc::"})
      {
        const std::size_t length = std::char_traits<char>::length(prefix);
        if(name.compare(i, length, prefix) == 0)
        {
          i += length;
          skipped = true;
          break;
        }
      }
    }
    if(!skipped)
      result += name[i++];
  }
  return result;
}

std::string perf_rust_std_name(const std::string &pretty_name)
{
  return strip_crates(strip_generics(pretty_name));
}

using opt = perf_rust_opt;

static const std::map<std::string, perf_rust_operationt> &table()
{
  // clang-format off
  static const std::map<std::string, perf_rust_operationt> map = {
    // Lengths.
    {"vec::Vec::len", {opt::LEN, {}}},
    {"string::String::len", {opt::LEN, {}}},
    {"collections::VecDeque::len", {opt::LEN, {}}},
    {"collections::vec_deque::VecDeque::len", {opt::LEN, {}}},
    {"slice::<impl [T]>::len", {opt::LEN, {}}},
    {"str::<impl str>::len", {opt::LEN, {}}},
    {"vec::Vec::is_empty", {opt::IS_EMPTY, {}}},
    {"string::String::is_empty", {opt::IS_EMPTY, {}}},
    {"collections::VecDeque::is_empty", {opt::IS_EMPTY, {}}},
    {"collections::vec_deque::VecDeque::is_empty", {opt::IS_EMPTY, {}}},
    {"slice::<impl [T]>::is_empty", {opt::IS_EMPTY, {}}},
    {"str::<impl str>::is_empty", {opt::IS_EMPTY, {}}},
    // Views and iterators of a collection.
    {"<vec::Vec as ops::Deref>::deref", {opt::VIEW, {}}},
    {"<vec::Vec as ops::DerefMut>::deref_mut", {opt::VIEW, {}}},
    {"<vec::Vec as convert::AsRef>::as_ref", {opt::VIEW, {}}},
    {"<vec::Vec as borrow::Borrow>::borrow", {opt::VIEW, {}}},
    {"vec::Vec::as_slice", {opt::VIEW, {}}},
    {"vec::Vec::as_mut_slice", {opt::VIEW, {}}},
    {"<string::String as ops::Deref>::deref", {opt::VIEW, {}}},
    {"<string::String as ops::DerefMut>::deref_mut", {opt::VIEW, {}}},
    {"string::String::as_str", {opt::VIEW, {}}},
    {"string::String::as_bytes", {opt::VIEW, {}}},
    {"str::<impl str>::as_bytes", {opt::VIEW, {}}},
    {"str::<impl str>::chars", {opt::VIEW, {}}},
    {"str::<impl str>::bytes", {opt::VIEW, {}}},
    {"str::<impl str>::char_indices", {opt::VIEW, {}}},
    {"slice::<impl [T]>::iter", {opt::VIEW, {}}},
    {"slice::<impl [T]>::iter_mut", {opt::VIEW, {}}},
    {"<&vec::Vec as iter::IntoIterator>::into_iter", {opt::VIEW, {}}},
    {"<&mut vec::Vec as iter::IntoIterator>::into_iter", {opt::VIEW, {}}},
    {"slice::iter::<impl iter::IntoIterator for &[T]>::into_iter", {opt::VIEW, {}}},
    {"collections::VecDeque::iter", {opt::VIEW, {}}},
    {"collections::vec_deque::VecDeque::iter", {opt::VIEW, {}}},
    // Borrows of a collection in a RefCell (the view is the cell's value).
    {"cell::RefCell::borrow", {opt::VIEW, {}}},
    {"cell::RefCell::borrow_mut", {opt::VIEW, {}}},
    {"<cell::Ref as ops::Deref>::deref", {opt::VIEW, {}}},
    {"<cell::RefMut as ops::Deref>::deref", {opt::VIEW, {}}},
    {"<cell::RefMut as ops::DerefMut>::deref_mut", {opt::VIEW, {}}},
    // Walks of a view or of the collection.
    {"slice::<impl [T]>::contains", {opt::WALK, {}}},
    {"slice::<impl [T]>::to_vec", {opt::WALK, {}}},
    {"slice::<impl [T]>::concat", {opt::WALK, {}}},
    {"slice::<impl [T]>::join", {opt::WALK, {}}},
    {"<[T] as borrow::ToOwned>::to_owned", {opt::WALK, {}}},
    // (UTF-8 validation reads the whole slice)
    {"str::from_utf8", {opt::WALK, {}}},
    {"str::from_utf8_mut", {opt::WALK, {}}},
    {"str::converts::from_utf8", {opt::WALK, {}}},
    {"str::converts::from_utf8_mut", {opt::WALK, {}}},
    {"str::<impl str>::contains", {opt::WALK, {}}},
    {"str::<impl str>::find", {opt::WALK, {}}},
    {"str::<impl str>::rfind", {opt::WALK, {}}},
    {"str::<impl str>::replace", {opt::WALK, {}}},
    {"str::<impl str>::to_lowercase", {opt::WALK, {}}},
    {"str::<impl str>::to_uppercase", {opt::WALK, {}}},
    {"str::<impl str>::repeat", {opt::WALK, {}}},
    {"<str as string::ToString>::to_string", {opt::WALK, {}}},
    {"<str as borrow::ToOwned>::to_owned", {opt::WALK, {}}},
    {"<vec::Vec as clone::Clone>::clone", {opt::WALK, {}}},
    {"<string::String as clone::Clone>::clone", {opt::WALK, {}}},
    {"<collections::VecDeque as clone::Clone>::clone", {opt::WALK, {}}},
    {"collections::VecDeque::contains", {opt::WALK, {}}},
    {"collections::vec_deque::VecDeque::contains", {opt::WALK, {}}},
    // Growth.
    {"vec::Vec::push", {opt::PUSH, {}}},
    {"vec::Vec::push_mut", {opt::PUSH, {}}},
    {"string::String::push", {opt::PUSH, {}}},
    {"collections::VecDeque::push_back", {opt::PUSH, {}, true}},
    {"collections::VecDeque::push_front", {opt::PUSH, {}, true}},
    {"collections::VecDeque::push_back_mut", {opt::PUSH, {}, true}},
    {"collections::VecDeque::push_front_mut", {opt::PUSH, {}, true}},
    {"collections::vec_deque::VecDeque::push_back", {opt::PUSH, {}, true}},
    {"collections::vec_deque::VecDeque::push_front", {opt::PUSH, {}, true}},
    {"collections::vec_deque::VecDeque::push_back_mut", {opt::PUSH, {}, true}},
    {"collections::vec_deque::VecDeque::push_front_mut",
     {opt::PUSH, {}, true}},
    {"string::String::push_str", {opt::APPEND, {}}},
    {"vec::Vec::extend_from_slice", {opt::APPEND, {}}},
    {"vec::Vec::append", {opt::APPEND, {}}},
    {"<vec::Vec as iter::Extend>::extend", {opt::APPEND, {}}},
    {"<string::String as iter::Extend>::extend", {opt::APPEND, {}}},
    {"<string::String as ops::AddAssign>::add_assign", {opt::APPEND, {}}},
    {"<string::String as ops::Add>::add", {opt::APPEND, {}}},
    {"vec::Vec::insert", {opt::INSERT, 1}},
    {"vec::Vec::splice", {opt::INSERT, 1}},
    {"vec::Vec::insert_mut", {opt::INSERT, 1}},
    {"string::String::insert", {opt::INSERT, 1}},
    {"string::String::insert_str", {opt::INSERT, 1}},
    {"collections::VecDeque::insert", {opt::INSERT, 1, true}},
    {"collections::vec_deque::VecDeque::insert", {opt::INSERT, 1, true}},
    // Shrinking.
    {"vec::Vec::remove", {opt::REMOVE, 1}},
    {"vec::Vec::drain", {opt::REMOVE, 1}},
    {"vec::Vec::split_off", {opt::REMOVE, 1}},
    {"string::String::remove", {opt::REMOVE, 1}},
    {"string::String::drain", {opt::REMOVE, 1}},
    {"string::String::replace_range", {opt::REMOVE, 1}},
    {"vec::Vec::retain", {opt::REMOVE, {}}},
    {"vec::Vec::retain_mut", {opt::REMOVE, {}}},
    {"vec::Vec::dedup", {opt::REMOVE, {}}},
    {"vec::Vec::dedup_by", {opt::REMOVE, {}}},
    {"vec::Vec::dedup_by_key", {opt::REMOVE, {}}},
    {"string::String::retain", {opt::REMOVE, {}}},
    {"collections::VecDeque::remove", {opt::REMOVE, 1, true}},
    {"collections::VecDeque::drain", {opt::REMOVE, 1, true}},
    {"collections::VecDeque::retain", {opt::REMOVE, {}, true}},
    {"collections::vec_deque::VecDeque::remove", {opt::REMOVE, 1, true}},
    {"collections::vec_deque::VecDeque::drain", {opt::REMOVE, 1, true}},
    {"vec::Vec::pop", {opt::POP, {}}},
    {"vec::Vec::swap_remove", {opt::POP, {}}},
    {"string::String::pop", {opt::POP, {}}},
    {"collections::VecDeque::pop_front", {opt::POP, {}, true}},
    {"collections::VecDeque::pop_back", {opt::POP, {}, true}},
    {"collections::vec_deque::VecDeque::pop_front", {opt::POP, {}, true}},
    {"collections::vec_deque::VecDeque::pop_back", {opt::POP, {}, true}},
    {"vec::Vec::clear", {opt::CLEAR, {}}},
    {"vec::Vec::truncate", {opt::CLEAR, {}}},
    {"string::String::clear", {opt::CLEAR, {}}},
    {"string::String::truncate", {opt::CLEAR, {}}},
    {"collections::VecDeque::clear", {opt::CLEAR, {}, true}},
    {"collections::vec_deque::VecDeque::clear", {opt::CLEAR, {}, true}},
  };
  // clang-format on
  return map;
}

/// Hash maps, hash sets and B-trees: constant (expected) or logarithmic
/// cost, whatever their bodies' loops (probing, SipHash) look like.
static bool constant_map_operation(const std::string &name)
{
  for(const char *type :
      {"collections::HashMap::",
       "collections::HashSet::",
       "collections::BTreeMap::",
       "collections::BTreeSet::",
       "collections::hash_map::Entry::",
       "collections::hash_map::VacantEntry::",
       "collections::hash_map::OccupiedEntry::",
       "collections::btree_map::Entry::",
       "collections::btree_map::VacantEntry::",
       "collections::btree_map::OccupiedEntry::",
       "collections::hash::map::HashMap::",
       "collections::hash::set::HashSet::"})
  {
    const std::size_t length = std::char_traits<char>::length(type);
    if(name.compare(0, length, type) == 0)
    {
      const std::string method = name.substr(length);
      for(const char *m :
          {"get",
           "get_mut",
           "contains",
           "contains_key",
           "insert",
           "remove",
           "entry",
           "or_insert",
           "or_insert_with",
           "or_default",
           "into_mut",
           "get_key_value",
           "replace",
           "take"})
      {
        if(method == m)
          return true;
      }
    }
  }
  return false;
}

/// \return the name of the method of a call through the Iterator trait
///   (`<slice::Iter as iter::Iterator>::position` gives `position`)
/// \return true if \p name is an operation of http's `HeaderMap`, a hash
///   table (Robin Hood hashing over a vector of entries): amortised
///   constant time, although its body is a loop. Kani names the type by
///   its re-export `http::HeaderMap` (the definition is in
///   `http::header::map`).
static bool header_map_operation(const std::string &name)
{
  std::string method;
  for(const char *type :
      {"http::HeaderMap::", "http::header::map::HeaderMap::"})
  {
    const std::size_t length = std::char_traits<char>::length(type);
    if(name.compare(0, length, type) == 0)
    {
      method = name.substr(length);
      break;
    }
  }
  if(method.empty())
    return false;
  for(const char *m :
      {"get",
       "get_mut",
       "contains_key",
       "insert",
       "append",
       "remove",
       "entry",
       "try_insert",
       "try_append",
       "try_entry"})
  {
    if(method == m)
      return true;
  }
  return false;
}

static std::optional<std::string> iterator_method(const std::string &name)
{
  for(const char *trait :
      {" as iter::Iterator>::",
       " as iter::traits::iterator::Iterator>::",
       " as iter::DoubleEndedIterator>::"})
  {
    const std::size_t at = name.rfind(trait);
    if(at != std::string::npos && name.front() == '<')
    {
      const std::string method =
        name.substr(at + std::char_traits<char>::length(trait));
      if(method.find(':') == std::string::npos)
        return method;
    }
  }
  return {};
}

/// Iterator methods that return an iterator over the same items.
static bool iterator_adapter(const std::string &method)
{
  for(const char *m :
      {"enumerate",
       "rev",
       "copied",
       "cloned",
       "map",
       "filter",
       "filter_map",
       "skip",
       "skip_while",
       "peekable",
       "by_ref",
       "inspect",
       "into_iter"})
  {
    if(method == m)
      return true;
  }
  return false;
}

/// Iterator methods that may consume all items.
static bool iterator_walk(const std::string &method)
{
  for(const char *m :
      {"position", "rposition",  "any",        "all", "find",    "find_map",
       "rfind",    "count",      "last",       "max", "min",     "max_by",
       "min_by",   "max_by_key", "min_by_key", "sum", "product", "fold",
       "nth",      "collect",    "for_each"})
  {
    if(method == m)
      return true;
  }
  return false;
}

/// Reads that append to a buffer argument (`io::Read::read_to_end(&mut
/// self, buf: &mut Vec<u8>)`, `io::BufRead::read_until(&mut self, byte,
/// buf)`), whatever the reader: the index of the buffer argument.
static std::optional<std::size_t> appending_read(const std::string &name)
{
  for(const auto &read : std::vector<std::pair<std::string, std::size_t>>{
        {" as io::Read>::read_to_end", 1},
        {" as io::Read>::read_to_string", 1},
        {" as io::BufRead>::read_line", 1},
        {" as io::BufRead>::read_until", 2}})
  {
    if(
      name.size() > read.first.size() && name.front() == '<' &&
      name.compare(
        name.size() - read.first.size(), read.first.size(), read.first) == 0)
    {
      return read.second;
    }
  }
  return {};
}

static std::optional<perf_rust_operationt>
operation_of_name(const std::string &name)
{
  const auto &map = table();
  const auto entry = map.find(name);
  if(entry != map.end())
    return entry->second;
  if(constant_map_operation(name) || header_map_operation(name))
    return perf_rust_operationt{opt::CONSTANT, {}};
  // `IntoIterator::into_iter` of an iterator (a `for` loop over a view)
  for(const char *into :
      {" as iter::IntoIterator>::into_iter",
       " as iter::traits::collect::IntoIterator>::into_iter"})
  {
    const std::size_t length = std::char_traits<char>::length(into);
    if(
      name.front() == '<' && name.size() > length &&
      name.compare(name.size() - length, length, into) == 0)
    {
      return perf_rust_operationt{opt::VIEW, {}};
    }
  }
  if(const auto buffer = appending_read(name))
  {
    perf_rust_operationt read{opt::APPEND, {}};
    read.collection = *buffer;
    return read;
  }
  if(const auto method = iterator_method(name))
  {
    if(iterator_adapter(*method))
      return perf_rust_operationt{opt::VIEW, {}};
    if(iterator_walk(*method))
      return perf_rust_operationt{opt::WALK, {}};
  }
  return {};
}

std::optional<perf_rust_operationt>
perf_rust_operation(const irep_idt &function, const namespacet &ns)
{
  const symbolt *symbol = nullptr;
  if(ns.lookup(function, symbol) || symbol->pretty_name.empty())
    return {};
  return operation_of_name(perf_rust_std_name(id2string(symbol->pretty_name)));
}

/// \return the value kind of the std function with the demangled path
///   \p name (perf_rust_std_name), if it is one of perf_rust_value_function
static std::optional<perf_rust_valuet> value_of_name(const std::string &name)
{
  const std::size_t separator = name.rfind("::");
  if(separator == std::string::npos)
    return {};
  const std::string method = name.substr(separator + 2);
  using valuet = perf_rust_valuet;
  // Unwrapping an Option or Result.
  if(
    (name.compare(0, 16, "option::Option::") == 0 ||
     name.compare(0, 16, "result::Result::") == 0) &&
    (method == "expect" || method == "unwrap" || method == "unwrap_or" ||
     method == "unwrap_unchecked"))
  {
    return valuet::PASS;
  }
  // Conversions between integer types.
  if(
    name.find("convert::") != std::string::npos &&
    (method == "try_from" || method == "try_into" || method == "from" ||
     method == "into"))
  {
    return valuet::PASS;
  }
  // `a.max(b)`, `a.min(b)`, `cmp::max(a, b)`.
  if(
    (method == "max" || method == "min") &&
    (name.find("cmp::Ord>::") != std::string::npos ||
     name == "cmp::Ord::" + method || name == "cmp::" + method))
  {
    return valuet::PASS;
  }
  // The methods of the integer types (`core::num::<impl usize>`).
  if(name.compare(0, 11, "num::<impl ") != 0)
    return {};
  const std::size_t underscore = method.find('_');
  const std::string operation =
    underscore == std::string::npos ? method : method.substr(underscore + 1);
  const std::string prefix =
    underscore == std::string::npos ? "" : method.substr(0, underscore);
  if(
    prefix != "checked" && prefix != "saturating" && prefix != "wrapping" &&
    prefix != "strict" && prefix != "unchecked")
  {
    if(method == "next_power_of_two")
      return valuet::POWER_OF_TWO;
    if(method == "next_multiple_of")
      return valuet::PASS;
    return {};
  }
  if(operation == "mul")
    return valuet::MULTIPLY;
  if(operation == "add")
    return valuet::ADD;
  if(operation == "shl")
    return valuet::SHIFT_LEFT;
  if(operation == "next_power_of_two")
    return valuet::POWER_OF_TWO;
  if(operation == "next_multiple_of")
    return valuet::PASS;
  return {};
}

std::optional<perf_rust_valuet>
perf_rust_value_function(const irep_idt &function, const namespacet &ns)
{
  const std::string &id = id2string(function);
  if(id.compare(0, 2, "_R") != 0)
    return {};
  const symbolt *symbol = nullptr;
  if(ns.lookup(function, symbol) || symbol->pretty_name.empty())
    return {};
  return value_of_name(perf_rust_std_name(id2string(symbol->pretty_name)));
}

std::optional<bool>
perf_rust_option_test(const irep_idt &function, const namespacet &ns)
{
  const std::string &id = id2string(function);
  if(id.compare(0, 2, "_R") != 0)
    return {};
  const symbolt *symbol = nullptr;
  if(ns.lookup(function, symbol) || symbol->pretty_name.empty())
    return {};
  const std::string name = perf_rust_std_name(id2string(symbol->pretty_name));
  if(name == "option::Option::is_none")
    return true;
  if(name == "option::Option::is_some")
    return false;
  return {};
}

bool perf_rust_option_type(const typet &type, const namespacet &ns)
{
  if(type.id() != ID_struct_tag)
    return false;
  const symbolt *symbol = nullptr;
  if(ns.lookup(to_struct_tag_type(type).get_identifier(), symbol))
    return false;
  const std::string &pretty = id2string(symbol->pretty_name);
  return pretty.compare(0, 20, "std::option::Option<") == 0 ||
         pretty.compare(0, 21, "core::option::Option<") == 0;
}

bool perf_is_rust_model(const goto_modelt &goto_model)
{
  for(const auto &entry : goto_model.goto_functions.function_map)
  {
    const std::string &name = id2string(entry.first);
    if(name.compare(0, 2, "_R") != 0)
      continue;
    const symbolt *symbol = nullptr;
    if(goto_model.symbol_table.lookup(entry.first) == nullptr)
      continue;
    symbol = goto_model.symbol_table.lookup(entry.first);
    const std::string &pretty = id2string(symbol->pretty_name);
    if(
      pretty.compare(0, 5, "std::") == 0 ||
      pretty.compare(0, 6, "core::") == 0 ||
      pretty.compare(0, 7, "alloc::") == 0)
    {
      return true;
    }
  }
  return false;
}

/// \return the member selections that lead from an object of type \p type
///   to its length: `.len` for Vec, VecDeque and fat pointers (slices,
///   `str`), `.vec.len` for String; empty if there is none
static std::vector<std::pair<irep_idt, irep_idt>>
length_members(const typet &type, const namespacet &ns, std::size_t depth = 0)
{
  if(type.id() != ID_struct_tag || depth > 2)
    return {};
  const irep_idt tag = to_struct_tag_type(type).get_identifier();
  const struct_typet &s = ns.follow_tag(to_struct_tag_type(type));
  if(s.has_component("len"))
  {
    const typet &len = s.get_component("len").type();
    if(len.id() == ID_unsignedbv || len.id() == ID_signedbv)
      return {{tag, "len"}};
  }
  if(s.has_component("vec"))
  {
    auto inner = length_members(s.get_component("vec").type(), ns, depth + 1);
    if(!inner.empty())
    {
      inner.insert(inner.begin(), {tag, "vec"});
      return inner;
    }
  }
  return {};
}

/// \return true if \p type is a fat pointer (a slice or `str`) of Kani's
///   lowering: a struct `{data, len}`
static bool fat_pointer(const typet &type, const namespacet &ns)
{
  if(type.id() != ID_struct_tag)
    return false;
  const struct_typet &s = ns.follow_tag(to_struct_tag_type(type));
  return s.components().size() == 2 && s.has_component("data") &&
         s.has_component("len");
}

/// \return the length of the object \p pointer points to
static exprt length_of(const exprt &pointer, const namespacet &ns)
{
  const auto members =
    length_members(to_pointer_type(pointer.type()).base_type(), ns);
  exprt result = pointer.id() == ID_address_of
                   ? to_address_of_expr(pointer).object()
                   : exprt{dereference_exprt{pointer}};
  for(const auto &member : members)
  {
    const struct_typet &s = ns.follow_tag(to_struct_tag_type(result.type()));
    result = member_exprt{
      result, member.second, s.get_component(member.second).type()};
  }
  return result;
}

/// \return the summary path of the length of the object parameter 0
///   points to
static std::optional<perf_patht> length_path(
  const typet &pointer_type,
  const namespacet &ns,
  std::size_t parameter = 0)
{
  if(pointer_type.id() != ID_pointer)
    return {};
  const auto members =
    length_members(to_pointer_type(pointer_type).base_type(), ns);
  if(members.empty())
    return {};
  // The root of a summary path is the object the parameter points to.
  perf_patht path;
  path.root = perf_patht::roott::PARAMETER;
  path.parameter = parameter;
  for(const auto &member : members)
  {
    perf_path_stept step;
    step.field = perf_fieldt{member.first, member.second};
    if(!path.append(step))
      return {};
  }
  return path;
}

/// How an index operation of a slice, `str`, String or Vec selects.
enum class range_kindt
{
  /// `c[a..]`: a suffix
  FROM,
  /// `c[..b]`, `c[..=b]`: a prefix
  TO,
  /// `c[a..b]`: a window
  RANGE,
  /// `c[..]`: all
  FULL
};

/// \return the range kind of \p function if it is an `Index` operation
///   with a range (`<impl Index<RangeFrom<usize>> for str>::index`, `<String
///   as Index<RangeFrom<usize>>>::index`)
static std::optional<range_kindt>
range_index(const irep_idt &function, const namespacet &ns)
{
  const symbolt *symbol = nullptr;
  if(ns.lookup(function, symbol))
    return {};
  // (the paths are `core::ops::` or `std::ops::`, depending on the crate)
  const std::string name = strip_crates(id2string(symbol->pretty_name));
  const auto ends_with = [&name](const std::string &suffix)
  {
    return name.size() >= suffix.size() &&
           name.compare(name.size() - suffix.size(), suffix.size(), suffix) ==
             0;
  };
  if(!ends_with(">::index") && !ends_with(">::index_mut"))
    return {};
  const std::size_t at = name.find("Index<ops::");
  if(at == std::string::npos)
    return {};
  const std::string range = name.substr(at + 11);
  if(range.compare(0, 10, "RangeFrom<") == 0)
    return range_kindt::FROM;
  if(range.compare(0, 9, "RangeFull") == 0)
    return range_kindt::FULL;
  if(range.compare(0, 7, "RangeTo") == 0)
    return range_kindt::TO;
  if(
    range.compare(0, 6, "Range<") == 0 ||
    range.compare(0, 15, "RangeInclusive<") == 0)
  {
    return range_kindt::RANGE;
  }
  return {};
}

/// \return true if \p key, an argument of a search, is a predicate: a
///   function pointer or a closure (or a reference to one)
static bool predicate_key(const exprt &key, const namespacet &ns)
{
  const typet *type = &key.type();
  while(type->id() == ID_pointer)
    type = &to_pointer_type(*type).base_type();
  if(type->id() == ID_code)
    return true;
  if(type->id() != ID_struct_tag)
    return false;
  const symbolt *tag = nullptr;
  if(ns.lookup(to_struct_tag_type(*type).get_identifier(), tag))
    return false;
  return id2string(tag->pretty_name).find("{closure") != std::string::npos;
}

/// A suffix view `&c[cursor..]` (or a view or iterator of one): the pointer
/// to the collection and the integer lvalue that holds the start.
struct tail_viewt
{
  exprt collection;
  exprt cursor;
};

/// A function that returns a suffix view of its parameters' objects
/// (`fn src(&self) -> &str { &self.src[self.cursor.cursor..] }`): the view
/// in terms of its parameter symbols.
struct tail_accessort
{
  tail_viewt view;
  std::vector<irep_idt> parameters;
};

using tail_accessorst = std::map<irep_idt, tail_accessort>;

/// A function that returns a view or an iterator of a collection reachable
/// from its parameters (`fn groups(&self) -> impl Iterator + '_ {
/// self.groups.iter().filter(..) }`): the pointer to the collection in
/// terms of its parameter symbols.
struct view_accessort
{
  exprt collection;
  std::vector<irep_idt> parameters;
};

using view_accessorst = std::map<irep_idt, view_accessort>;

/// The functions with the bodies of closures, by the closure's struct tag.
using closure_functionst = std::map<irep_idt, std::vector<irep_idt>>;

namespace
{
/// Rewrites one function body.
class rust_lowert
{
public:
  rust_lowert(
    goto_modelt &goto_model,
    perf_summary_databaset &database,
    perf_rust_statisticst &statistics)
    : goto_model(goto_model),
      ns(goto_model.symbol_table),
      database(database),
      statistics(statistics)
  {
  }

  void operator()(const irep_idt &function, goto_programt &body);

  /// \return the suffix view that \p function returns, if it is an
  ///   accessor (tail_accessort)
  std::optional<tail_accessort>
  accessor(const irep_idt &function, const goto_functiont &goto_function);

  void set_accessors(const tail_accessorst &a)
  {
    accessors = &a;
  }

  /// \return the view that \p function returns, if it is a view accessor
  std::optional<view_accessort>
  view_accessor(const irep_idt &function, const goto_functiont &goto_function);

  void set_view_accessors(const view_accessorst &a)
  {
    view_accessors = &a;
  }

  void set_closures(const closure_functionst &c)
  {
    closures = &c;
  }

  /// The summary of a std function in the table, from its row.
  void table_summary(
    const irep_idt &function,
    const goto_functiont &goto_function,
    const perf_rust_operationt &operation);

private:
  goto_modelt &goto_model;
  const namespacet ns;
  perf_summary_databaset &database;
  perf_rust_statisticst &statistics;

  /// Locals holding views or iterators: the pointer to the collection.
  std::map<irep_idt, exprt> views;
  /// Locals holding suffix views (`&s[cursor..]`) or views of them.
  std::map<irep_idt, tail_viewt> tails;
  /// The functions that return suffix views, if known.
  const tail_accessorst *accessors = nullptr;
  /// The functions that return views, if known.
  const view_accessorst *view_accessors = nullptr;
  /// The bodies of closures, if known.
  const closure_functionst *closures = nullptr;
  /// The function being rewritten.
  irep_idt function_id;
  /// Number of assignments (and call results) of each symbol.
  std::map<irep_idt, std::size_t> definitions;
  /// Single definitions that are assignments.
  std::map<irep_idt, exprt> assigned;
  /// The functions searches are redirected to, by parameter and return
  /// types.
  std::map<std::tuple<std::string, std::vector<typet>, typet>, irep_idt> walks;
  /// The same for searches of suffix views.
  std::map<std::tuple<std::string, std::vector<typet>, typet>, irep_idt>
    tail_walks;

  std::optional<exprt> collection(const exprt &argument) const;
  std::optional<tail_viewt> tail_of(const exprt &argument) const;
  std::optional<tail_viewt>
  suffix_view(const exprt &base, const exprt &range) const;
  std::optional<exprt> range_start(const exprt &range) const;
  std::optional<tail_viewt>
  tail_definition(const goto_programt::instructiont &instruction) const;
  irep_idt tail_function(
    const std::string &method,
    const std::vector<typet> &parameters,
    const typet &result);
  irep_idt walk_function(
    const std::string &method,
    const std::vector<typet> &parameters,
    const typet &result);
  bool stable_object(const exprt &object) const;
  bool loaded_once(const exprt &lvalue) const;
  std::optional<exprt> cell_value(const exprt &pointer) const;
  exprt forward(const exprt &argument) const;
  std::optional<exprt>
  checked_result(const exprt &expr, std::size_t depth) const;
  void propagate_conditions(goto_programt &body) const;
  void compute_definitions(const goto_programt &body);
  void compute_views(const goto_programt &body);
  std::optional<exprt>
  range_view(const irep_idt &callee, const exprt::operandst &arguments) const;
  void closure_loops(goto_programt &body);
  void count_view_loops(goto_programt &body);
  symbol_exprt new_local(const std::string &base, const typet &type);
};
} // namespace

/// \return true if the address of \p object is the same wherever it is
///   evaluated in the function: a variable, or members of a variable or of
///   what a pointer that the function never assigns points to
bool rust_lowert::stable_object(const exprt &object) const
{
  if(object.id() == ID_symbol)
    return true;
  if(object.id() == ID_member)
    return stable_object(to_member_expr(object).compound());
  if(object.id() == ID_dereference)
  {
    exprt pointer = to_dereference_expr(object).pointer();
    while(pointer.id() == ID_typecast)
      pointer = to_typecast_expr(pointer).op();
    if(pointer.id() != ID_symbol)
      return false;
    // A pointer with at most one definition (a parameter, or a local
    // reborrow such as `if let Some(body) = &mut f.body`): the detectors
    // check that it is not assigned in the loop (value_invariant).
    const auto d = definitions.find(to_symbol_expr(pointer).get_identifier());
    return d == definitions.end() || d->second <= 1;
  }
  return false;
}

/// \return \p argument, or if it is a local with a single definition that
///   takes the address of a stable object (MIR's `_5 = &mut _2`, assigned
///   anew in every iteration of a loop), that address
exprt rust_lowert::forward(const exprt &argument) const
{
  // a member of a local that is a tuple or struct built once (the spread
  // arguments of a call through `dyn FnMut`: `f(args.0, args.1)` with
  // `args = {a, &mut out}`)
  if(
    argument.id() == ID_member &&
    to_member_expr(argument).compound().id() == ID_symbol &&
    to_member_expr(argument).compound().type().id() == ID_struct_tag)
  {
    const member_exprt &member = to_member_expr(argument);
    const auto value =
      assigned.find(to_symbol_expr(member.compound()).get_identifier());
    if(
      value != assigned.end() && value->second.id() == ID_struct &&
      value->second.type() == member.compound().type())
    {
      const struct_typet &s =
        ns.follow_tag(to_struct_tag_type(member.compound().type()));
      const std::size_t index = s.component_number(member.get_component_name());
      if(
        index < value->second.operands().size() &&
        value->second.operands()[index].type() == argument.type())
      {
        const exprt &operand = value->second.operands()[index];
        const exprt forwarded = forward(operand);
        if(forwarded != operand)
          return forwarded;
        if(
          operand.id() == ID_address_of &&
          stable_object(to_address_of_expr(operand).object()))
        {
          return operand;
        }
      }
    }
    return argument;
  }
  if(argument.id() != ID_symbol)
    return argument;
  const auto copy = assigned.find(to_symbol_expr(argument).get_identifier());
  if(copy == assigned.end())
    return argument;
  exprt value = copy->second;
  while(value.id() == ID_typecast)
    value = to_typecast_expr(value).op();
  if(
    value.id() != ID_address_of ||
    !stable_object(to_address_of_expr(value).object()) ||
    value.type() != argument.type())
  {
    return argument;
  }
  return value;
}

/// \return the value of a member of a checked arithmetic result, as the
///   arithmetic it checks: Kani lowers `j += 1` to `t =
///   overflow_result-+(j, 1); s = {t.result, t.overflowed, ..}; v = s;
///   j = v.0`, and this returns `j + 1` for `v.0`
std::optional<exprt>
rust_lowert::checked_result(const exprt &expr, std::size_t depth) const
{
  if(depth > 4 || expr.id() != ID_member)
    return {};
  const member_exprt &member = to_member_expr(expr);
  if(member.compound().id() != ID_symbol)
    return {};
  const auto definition =
    assigned.find(to_symbol_expr(member.compound()).get_identifier());
  if(definition == assigned.end())
    return {};
  const exprt &value = definition->second;
  if(value.id() == ID_symbol)
  {
    return checked_result(
      member_exprt{value, member.get_component_name(), member.type()},
      depth + 1);
  }
  if(value.id() == ID_struct && value.type().id() == ID_struct_tag)
  {
    const struct_typet &s = ns.follow_tag(to_struct_tag_type(value.type()));
    const std::size_t index = s.component_number(member.get_component_name());
    if(index >= value.operands().size())
      return {};
    const exprt &operand = value.operands()[index];
    if(const auto inner = checked_result(operand, depth + 1))
      return inner;
    return operand;
  }
  const std::string &id = id2string(value.id());
  if(
    id.compare(0, 16, "overflow_result-") == 0 &&
    member.get_component_name() == "result" && value.operands().size() == 2)
  {
    const exprt &a = value.operands()[0];
    const exprt b =
      typecast_exprt::conditional_cast(value.operands()[1], a.type());
    if(id == "overflow_result-+")
      return exprt{plus_exprt{a, b}};
    if(id == "overflow_result--")
      return exprt{minus_exprt{a, b}};
    if(id == "overflow_result-*")
      return exprt{mult_exprt{a, b}};
  }
  return {};
}

/// Substitute, in the conditions of branches, the temporaries that MIR
/// evaluates just before the branch (`_9 = Lt(_10, _11); switchInt(_9)`
/// with `_10 = j` and `_11 = out.len`), so that `while j < out.len()` is a
/// branch on `j < out.len` as in C. A temporary is substituted if it has a
/// single definition, an assignment, on the straight-line code before the
/// branch, with no call and no assignment to a symbol it reads in between.
void rust_lowert::propagate_conditions(goto_programt &body) const
{
  for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
  {
    if(!t->is_goto() || !t->has_condition() || t->condition().is_true())
      continue;
    // the straight-line code before t, back to the first instruction that
    // is reached other than from its predecessor
    std::map<irep_idt, std::pair<exprt, goto_programt::targett>> available;
    std::set<irep_idt> written;
    for(auto p = t; p != body.instructions.begin();)
    {
      const auto here = p;
      --p;
      bool straight = true;
      for(const auto &incoming : here->incoming_edges)
      {
        if(incoming != p)
          straight = false;
      }
      if(!straight)
        break;
      if(
        p->is_function_call() || (p->is_goto() && !(p->get_target() == here &&
                                                    p->condition().is_true())))
        break;
      if(p->is_assign() && p->assign_lhs().id() == ID_symbol)
      {
        const irep_idt &id = to_symbol_expr(p->assign_lhs()).get_identifier();
        if(written.count(id) == 0 && assigned.count(id) != 0)
        {
          bool reads_written = false;
          for(const auto &symbol : find_symbol_identifiers(p->assign_rhs()))
            reads_written |= written.count(symbol) != 0;
          if(!reads_written)
            available.emplace(id, std::make_pair(p->assign_rhs(), p));
        }
        written.insert(id);
      }
      else if(p->is_assign())
        break;
    }
    if(available.empty())
      continue;
    exprt condition = t->condition();
    for(std::size_t round = 0; round < 4; ++round)
    {
      bool changed = false;
      // `b = 0` and `b != 0` for a boolean cast of a comparison
      if(
        (condition.id() == ID_equal || condition.id() == ID_notequal) &&
        to_binary_expr(condition).lhs().id() == ID_symbol &&
        to_binary_expr(condition).rhs().is_zero())
      {
        const auto a = available.find(
          to_symbol_expr(to_binary_expr(condition).lhs()).get_identifier());
        if(a != available.end())
        {
          exprt value = a->second.first;
          while(value.id() == ID_typecast)
            value = to_typecast_expr(value).op();
          if(value.type().id() == ID_bool)
          {
            condition =
              condition.id() == ID_equal ? exprt{not_exprt{value}} : value;
            changed = true;
          }
        }
      }
      for(const auto &a : available)
      {
        if(has_symbol_expr(condition, a.first, false))
        {
          exprt value = a.second.first;
          replace_symbolt replace;
          replace.insert(
            symbol_exprt{a.first, a.second.second->assign_lhs().type()}, value);
          replace(condition);
          changed = true;
        }
      }
      if(!changed)
        break;
    }
    if(condition != t->condition())
      t->condition_nonconst() = condition;
  }
}

static bool in_memory(const exprt &lvalue);

std::optional<exprt> rust_lowert::collection(const exprt &argument) const
{
  exprt a = argument;
  while(a.id() == ID_typecast)
    a = to_typecast_expr(a).op();
  // a local copy of a pointer: `_5 = &_2`
  for(std::size_t depth = 0; depth < 3 && a.id() == ID_symbol; ++depth)
  {
    const irep_idt &id = to_symbol_expr(a).get_identifier();
    const auto view = views.find(id);
    if(view != views.end())
      return view->second;
    const auto copy = assigned.find(id);
    if(copy == assigned.end())
      break;
    exprt next = copy->second;
    while(next.id() == ID_typecast)
      next = to_typecast_expr(next).op();
    if(next.id() == ID_address_of)
    {
      const exprt &object = to_address_of_expr(next).object();
      if(object.id() == ID_symbol)
      {
        const auto pointee =
          views.find(to_symbol_expr(object).get_identifier());
        if(pointee != views.end())
          return pointee->second;
      }
      break;
    }
    if(next.id() != ID_symbol)
      break;
    a = next;
  }
  if(a.id() == ID_address_of)
  {
    const exprt &object = to_address_of_expr(a).object();
    if(object.id() == ID_symbol)
    {
      const auto view = views.find(to_symbol_expr(object).get_identifier());
      if(view != views.end())
        return view->second;
    }
  }
  // a pointer to a collection, or a fat pointer passed by value
  const exprt &original = argument;
  if(
    original.type().id() == ID_pointer &&
    !length_members(to_pointer_type(original.type()).base_type(), ns).empty())
  {
    return forward(original);
  }
  // A slice or `str` passed by value: only a parameter that the function
  // never assigns is the same collection wherever it is used; a local fat
  // pointer is often a window that the loop moves (`source =
  // &source[offset..]`, `s[i..].find('\n')`), whose searches are linear
  // in total.
  if(a.id() == ID_symbol && fat_pointer(a.type(), ns))
  {
    const symbolt *symbol = nullptr;
    const irep_idt &id = to_symbol_expr(a).get_identifier();
    const auto d = definitions.find(id);
    if(
      !ns.lookup(id, symbol) && symbol->is_parameter &&
      (d == definitions.end() || d->second == 0))
    {
      return exprt{address_of_exprt{a}};
    }
    // A slice loaded once from memory (a closure's captured `&[T]`, a
    // field): the same slice wherever the function uses it.
    const auto copy = assigned.find(id);
    if(copy != assigned.end())
    {
      const exprt v = skip_typecast(copy->second);
      if(
        (v.id() == ID_dereference || v.id() == ID_member) && in_memory(v) &&
        loaded_once(v))
      {
        return exprt{address_of_exprt{v}};
      }
    }
  }
  return {};
}

/// \return the collection in the cell that \p pointer points to (a
///   `RefCell<Vec<T>>`: `&cell.value.value`), if \p pointer is a pointer
///   to a struct that holds a collection through `value` members (RefCell,
///   UnsafeCell, Cell)
std::optional<exprt> rust_lowert::cell_value(const exprt &pointer) const
{
  const exprt p = forward(skip_typecast(pointer));
  if(
    p.type().id() != ID_pointer ||
    to_pointer_type(p.type()).base_type().id() != ID_struct_tag)
  {
    return {};
  }
  exprt object = p.id() == ID_address_of ? to_address_of_expr(p).object()
                                         : exprt{dereference_exprt{p}};
  if(p.id() != ID_address_of && p.id() != ID_symbol)
    return {};
  for(std::size_t depth = 0; depth < 3; ++depth)
  {
    if(object.type().id() != ID_struct_tag)
      return {};
    const struct_typet &s = ns.follow_tag(to_struct_tag_type(object.type()));
    if(!s.has_component("value"))
      return {};
    const typet &value = s.get_component("value").type();
    object = member_exprt{object, "value", value};
    if(!length_members(value, ns).empty())
      return exprt{address_of_exprt{object}};
  }
  return {};
}

/// \return true if the root of the lvalue \p lvalue (through members and
///   dereferences) is a symbol that the function assigns at most once
bool rust_lowert::loaded_once(const exprt &lvalue) const
{
  exprt e = skip_typecast(lvalue);
  for(std::size_t depth = 0; depth < 8; ++depth)
  {
    if(e.id() == ID_member)
      e = skip_typecast(to_member_expr(e).compound());
    else if(e.id() == ID_dereference)
      e = skip_typecast(to_dereference_expr(e).pointer());
    else if(e.id() == ID_symbol)
    {
      const auto d = definitions.find(to_symbol_expr(e).get_identifier());
      return d == definitions.end() || d->second <= 1;
    }
    else
      return false;
  }
  return false;
}

/// \return true if \p lvalue is (a member of) an object in memory: its
///   member selections end in a dereference
static bool in_memory(const exprt &lvalue)
{
  const exprt *e = &lvalue;
  while(e->id() == ID_member)
    e = &to_member_expr(*e).compound();
  return e->id() == ID_dereference;
}

std::optional<tail_viewt> rust_lowert::tail_of(const exprt &argument) const
{
  exprt a = skip_typecast(argument);
  for(std::size_t depth = 0; depth < 4; ++depth)
  {
    if(
      a.id() == ID_address_of &&
      to_address_of_expr(a).object().id() == ID_symbol)
    {
      a = to_address_of_expr(a).object();
    }
    if(a.id() != ID_symbol)
      return {};
    const irep_idt &id = to_symbol_expr(a).get_identifier();
    const auto tail = tails.find(id);
    if(tail != tails.end())
      return tail->second;
    const auto copy = assigned.find(id);
    if(copy == assigned.end())
      return {};
    a = skip_typecast(copy->second);
  }
  return {};
}

/// \return the lvalue that the start of \p range (a `RangeFrom` value, the
///   argument of an index operation) is read from: a member of an object in
///   memory that is stable in the function (`self.cursor.cursor`), or a
///   local variable that the function assigns more than once (`pos`); an
///   offset added to it (`&s[pos + 1..]`) is ignored
std::optional<exprt> rust_lowert::range_start(const exprt &range) const
{
  exprt r = skip_typecast(range);
  if(r.id() == ID_symbol)
  {
    const auto d = assigned.find(to_symbol_expr(r).get_identifier());
    if(d == assigned.end())
      return {};
    r = skip_typecast(d->second);
  }
  if(r.id() != ID_struct || r.operands().size() != 1)
    return {};
  exprt x = skip_typecast(r.operands().front());
  for(std::size_t depth = 0; depth < 6; ++depth)
  {
    if(const auto checked = checked_result(x, 0))
      x = skip_typecast(*checked);
    if(x.id() == ID_plus || x.id() == ID_minus)
    {
      x = skip_typecast(to_binary_expr(x).op0());
      continue;
    }
    if(x.id() == ID_member || x.id() == ID_dereference)
    {
      if(
        in_memory(x) && stable_object(x) &&
        (x.type().id() == ID_unsignedbv || x.type().id() == ID_signedbv))
      {
        return x;
      }
      return {};
    }
    if(x.id() != ID_symbol)
      return {};
    const irep_idt &id = to_symbol_expr(x).get_identifier();
    const auto d = definitions.find(id);
    if(d != definitions.end() && d->second > 1)
      return x;
    const auto copy = assigned.find(id);
    if(copy == assigned.end())
      return {};
    x = skip_typecast(copy->second);
  }
  return {};
}

/// \return the suffix view `&base[start..]` of an index operation with the
///   arguments \p base and \p range, if the collection and the start are
///   known: a suffix of a suffix view is the outer view (its start is an
///   offset from the cursor)
std::optional<tail_viewt>
rust_lowert::suffix_view(const exprt &base, const exprt &range) const
{
  if(const auto inner = tail_of(base))
    return inner;
  const auto start = range_start(range);
  if(!start.has_value())
    return {};
  const exprt b = skip_typecast(base);
  std::optional<exprt> c;
  if(b.type().id() == ID_pointer || fat_pointer(b.type(), ns))
    c = collection(base);
  // a fat pointer read from a member of a stable object (`self.src`)
  if(!c.has_value() && b.id() == ID_symbol && fat_pointer(b.type(), ns))
  {
    const auto copy = assigned.find(to_symbol_expr(b).get_identifier());
    if(copy != assigned.end())
    {
      const exprt value = skip_typecast(copy->second);
      if(
        (value.id() == ID_member || value.id() == ID_dereference) &&
        in_memory(value) && stable_object(value))
      {
        c = exprt{address_of_exprt{value}};
      }
    }
  }
  if(!c.has_value() || c->type().id() != ID_pointer)
    return {};
  return tail_viewt{*c, *start};
}

/// \return the suffix view that the call \p instruction returns: a suffix
///   index operation, a view or full index of a suffix view, or a call of an
///   accessor that returns one
std::optional<tail_viewt> rust_lowert::tail_definition(
  const goto_programt::instructiont &instruction) const
{
  if(
    !instruction.is_function_call() ||
    instruction.call_function().id() != ID_symbol ||
    instruction.call_arguments().empty())
  {
    return {};
  }
  const irep_idt &callee =
    to_symbol_expr(instruction.call_function()).get_identifier();
  const auto &arguments = instruction.call_arguments();
  if(const auto kind = range_index(callee, ns))
  {
    if(*kind == range_kindt::FROM && arguments.size() == 2)
      return suffix_view(arguments[0], arguments[1]);
    if(*kind == range_kindt::FULL)
      return tail_of(arguments[0]);
    return {};
  }
  const auto operation = perf_rust_operation(callee, ns);
  if(operation.has_value())
  {
    if(operation->kind == opt::VIEW)
      return tail_of(arguments[0]);
    return {};
  }
  if(accessors == nullptr)
    return {};
  const auto accessor = accessors->find(callee);
  if(
    accessor == accessors->end() ||
    accessor->second.parameters.size() != arguments.size())
  {
    return {};
  }
  replace_symbolt replace;
  for(std::size_t i = 0; i < arguments.size(); ++i)
  {
    const symbolt *parameter = nullptr;
    const exprt argument = forward(arguments[i]);
    if(
      ns.lookup(accessor->second.parameters[i], parameter) ||
      parameter->type != argument.type())
    {
      return {};
    }
    replace.insert(parameter->symbol_expr(), argument);
  }
  tail_viewt view = accessor->second.view;
  replace(view.collection);
  replace(view.cursor);
  view.collection = simplify_expr(view.collection, ns);
  view.cursor = simplify_expr(view.cursor, ns);
  if(!in_memory(view.cursor) || !stable_object(view.cursor))
    return {};
  const exprt &c = view.collection;
  const bool stable_collection =
    c.id() == ID_address_of ? stable_object(to_address_of_expr(c).object())
                            : c.id() == ID_symbol;
  if(!stable_collection)
    return {};
  return view;
}

std::optional<tail_accessort> rust_lowert::accessor(
  const irep_idt &function,
  const goto_functiont &goto_function)
{
  const goto_programt &body = goto_function.body;
  views.clear();
  tails.clear();
  compute_definitions(body);
  std::optional<irep_idt> returned;
  for(const auto &instruction : body.instructions)
  {
    if(!instruction.is_set_return_value())
      continue;
    const exprt &value = skip_typecast(instruction.return_value());
    if(returned.has_value() || value.id() != ID_symbol)
      return {};
    returned = to_symbol_expr(value).get_identifier();
  }
  if(!returned.has_value() || definitions[*returned] != 1)
    return {};
  for(const auto &instruction : body.instructions)
  {
    if(
      !instruction.is_function_call() ||
      instruction.call_lhs().id() != ID_symbol ||
      to_symbol_expr(instruction.call_lhs()).get_identifier() != *returned)
    {
      continue;
    }
    const auto view = tail_definition(instruction);
    if(!view.has_value())
      return {};
    const std::vector<irep_idt> &parameters =
      goto_function.parameter_identifiers;
    for(const exprt *e : {&view->collection, &view->cursor})
    {
      for(const auto &symbol : find_symbol_identifiers(*e))
      {
        if(
          std::find(parameters.begin(), parameters.end(), symbol) ==
          parameters.end())
        {
          return {};
        }
      }
    }
    return tail_accessort{*view, parameters};
  }
  return {};
}

irep_idt rust_lowert::tail_function(
  const std::string &method,
  const std::vector<typet> &parameters,
  const typet &result)
{
  const auto key = std::make_tuple(method, parameters, result);
  const auto existing = tail_walks.find(key);
  if(existing != tail_walks.end())
    return existing->second;
  const irep_idt name =
    "perf_rust::tail::" + method + "$" + std::to_string(tail_walks.size());
  code_typet type{{}, result};
  for(std::size_t i = 0; i < parameters.size(); ++i)
  {
    const std::string base = i == 0   ? "collection"
                             : i == 1 ? "cursor"
                                      : "key" + std::to_string(i - 1);
    const irep_idt parameter = id2string(name) + "::" + base;
    code_typet::parametert p{parameters[i]};
    p.set_identifier(parameter);
    p.set_base_name(base);
    type.parameters().push_back(p);
    symbolt parameter_symbol{parameter, parameters[i], ID_C};
    parameter_symbol.is_parameter = true;
    parameter_symbol.base_name = base;
    goto_model.symbol_table.insert(parameter_symbol);
  }
  symbolt symbol{name, type, ID_C};
  symbol.pretty_name = name;
  symbol.base_name = method;
  goto_model.symbol_table.insert(symbol);
  goto_functiont &function = goto_model.goto_functions.function_map[name];
  function.set_parameter_identifiers(type);

  // Linear in the collection's length; no traversal facts (F2 and F6 judge
  // whole-collection searches); the tail walk from the cursor.
  function_summaryt summary;
  if(const auto path = length_path(parameters.front(), ns))
  {
    summary.cost.cost_class = perf_costt::classt::LINEAR;
    summary.cost.paths.insert(*path);
  }
  perf_patht collection;
  perf_patht cursor;
  cursor.parameter = 1;
  summary.tail_walks.emplace(std::make_pair(collection, cursor), "");
  summary.fingerprint = perf_fingerprint(name, function);
  database.add(name, summary, perf_summary_sourcet::RUST_TABLE);
  tail_walks.emplace(key, name);
  return name;
}

irep_idt rust_lowert::walk_function(
  const std::string &method,
  const std::vector<typet> &parameters,
  const typet &result)
{
  const auto key = std::make_tuple(method, parameters, result);
  const auto existing = walks.find(key);
  if(existing != walks.end())
    return existing->second;
  const irep_idt name =
    "perf_rust::" + method + "$" + std::to_string(walks.size());
  code_typet type{{}, result};
  for(std::size_t i = 0; i < parameters.size(); ++i)
  {
    const std::string base = i == 0 ? "collection" : "key" + std::to_string(i);
    const irep_idt parameter = id2string(name) + "::" + base;
    code_typet::parametert p{parameters[i]};
    p.set_identifier(parameter);
    p.set_base_name(base);
    type.parameters().push_back(p);
    symbolt parameter_symbol{parameter, parameters[i], ID_C};
    parameter_symbol.is_parameter = true;
    parameter_symbol.base_name = base;
    goto_model.symbol_table.insert(parameter_symbol);
  }
  symbolt symbol{name, type, ID_C};
  symbol.pretty_name = name;
  symbol.base_name = method;
  goto_model.symbol_table.insert(symbol);
  goto_functiont &function = goto_model.goto_functions.function_map[name];
  function.set_parameter_identifiers(type);

  function_summaryt summary;
  if(const auto path = length_path(parameters.front(), ns))
  {
    summary.cost.cost_class = perf_costt::classt::LINEAR;
    summary.cost.paths.insert(*path);
    // A search that reads the collection and stops at a match (F2 if its
    // arguments are invariant, F6 if only the collection is).
    perf_traversed_argumentt traversed;
    traversed.pointer = 0;
    traversed.path = path->steps;
    traversed.read_fields = perf_whole_object_fields(
      to_pointer_type(parameters.front()).base_type(), ns);
    traversed.reads_untyped = true;
    summary.traversal.arguments.push_back(traversed);
    summary.traversal.comparison = true;
  }
  summary.fingerprint = perf_fingerprint(name, function);
  database.add(name, summary, perf_summary_sourcet::RUST_TABLE);
  walks.emplace(key, name);
  return name;
}

void rust_lowert::operator()(const irep_idt &function, goto_programt &body)
{
  function_id = function;
  views.clear();
  tails.clear();
  compute_definitions(body);
  const std::size_t views_before = views.size();
  compute_views(body);
  statistics.views += views.size() - views_before;
  closure_loops(body);
  count_view_loops(body);
  compute_definitions(body);

  // Arguments that are copies of a stable address, for all calls: the
  // detectors compare the collections of two calls by their arguments.
  // Checked arithmetic becomes plain arithmetic (counted loops).
  for(auto &instruction : body.instructions)
  {
    if(instruction.is_assign())
    {
      const auto value = checked_result(instruction.assign_rhs(), 0);
      if(
        value.has_value() &&
        (value->id() == ID_plus || value->id() == ID_minus ||
         value->id() == ID_mult) &&
        value->type() == instruction.assign_lhs().type())
      {
        instruction.assign_rhs_nonconst() = *value;
        ++statistics.accessors;
      }
      continue;
    }
    if(!instruction.is_function_call())
      continue;
    for(auto &argument : instruction.call_arguments())
      argument = forward(argument);
    // A std operation on a view that is a pointer to the collection itself
    // (`cell.borrow_mut().push(x)`, `guard.deref_mut().push(x)`) operates
    // on the collection.
    if(
      instruction.call_function().id() == ID_symbol &&
      !instruction.call_arguments().empty())
    {
      const auto operation = perf_rust_operation(
        to_symbol_expr(instruction.call_function()).get_identifier(), ns);
      if(
        operation.has_value() && operation->kind != opt::VIEW &&
        operation->collection < instruction.call_arguments().size())
      {
        exprt &receiver = instruction.call_arguments()[operation->collection];
        const exprt r = skip_typecast(receiver);
        if(r.id() == ID_symbol)
        {
          const auto view = views.find(to_symbol_expr(r).get_identifier());
          if(view != views.end() && view->second.type() == receiver.type())
            receiver = view->second;
        }
      }
    }
  }

  // Suffix views (`&self.src[self.cursor..]`, views of them, accessors that
  // return them), in two rounds as views.
  for(int round = 0; round < 2; ++round)
  {
    for(const auto &instruction : body.instructions)
    {
      if(
        !instruction.is_function_call() ||
        instruction.call_lhs().id() != ID_symbol)
      {
        continue;
      }
      const irep_idt &lhs =
        to_symbol_expr(instruction.call_lhs()).get_identifier();
      if(definitions[lhs] != 1 || tails.count(lhs) != 0)
        continue;
      if(const auto view = tail_definition(instruction))
        tails.emplace(lhs, *view);
    }
  }

  for(auto &instruction : body.instructions)
  {
    if(
      !instruction.is_function_call() ||
      instruction.call_function().id() != ID_symbol ||
      instruction.call_arguments().empty())
    {
      continue;
    }
    const auto operation = perf_rust_operation(
      to_symbol_expr(instruction.call_function()).get_identifier(), ns);
    if(!operation.has_value())
      continue;
    const exprt lhs = instruction.call_lhs();
    if(operation->kind == opt::LEN || operation->kind == opt::IS_EMPTY)
    {
      const auto c = collection(instruction.call_arguments().front());
      if(!c.has_value())
        continue;
      if(lhs.is_nil())
      {
        instruction = goto_programt::make_skip(instruction.source_location());
        ++statistics.accessors;
        continue;
      }
      exprt value = length_of(*c, ns);
      if(operation->kind == opt::IS_EMPTY)
        value = equal_exprt{value, from_integer(0, value.type())};
      instruction = goto_programt::make_assignment(
        lhs,
        typecast_exprt::conditional_cast(value, lhs.type()),
        instruction.source_location());
      ++statistics.accessors;
    }
    else if(operation->kind == opt::WALK)
    {
      const typet result = lhs.is_nil() ? typet{empty_typet{}} : lhs.type();
      // A search of a suffix view for a pattern (a character, a string, an
      // item); a predicate's search (`find(|c| !is_digit(c))`) measures a
      // token and stops at its end.
      auto tail = tail_of(instruction.call_arguments().front());
      for(std::size_t i = 1;
          tail.has_value() && i < instruction.call_arguments().size();
          ++i)
      {
        if(predicate_key(instruction.call_arguments()[i], ns))
          tail.reset();
      }
      const auto c = tail.has_value()
                       ? std::optional<exprt>{tail->collection}
                       : collection(instruction.call_arguments().front());
      if(!c.has_value() || c->type().id() != ID_pointer)
        continue;
      // A walk of a collection reached directly (a Vec's clone) keeps its
      // callee, which has a summary from the table.
      if(
        !tail.has_value() &&
        *c == forward(instruction.call_arguments().front()))
        continue;
      // The other arguments (the key) are passed on, references to scalars
      // as the values they point to, so that the detectors see whether the
      // key changes between iterations. A search of a suffix view gets the
      // cursor's address as its second argument.
      exprt::operandst arguments{*c};
      if(tail.has_value())
        arguments.push_back(address_of_exprt{tail->cursor});
      for(std::size_t i = 1; i < instruction.call_arguments().size(); ++i)
      {
        exprt a = forward(instruction.call_arguments()[i]);
        if(
          a.type().id() == ID_pointer &&
          to_pointer_type(a.type()).base_type().id() != ID_struct_tag &&
          to_pointer_type(a.type()).base_type().id() != ID_empty &&
          to_pointer_type(a.type()).base_type().id() != ID_code)
        {
          a = a.id() == ID_address_of ? to_address_of_expr(a).object()
                                      : exprt{dereference_exprt{a}};
        }
        arguments.push_back(a);
      }
      std::vector<typet> parameters;
      for(const auto &a : arguments)
        parameters.push_back(a.type());
      const std::string std_name = perf_rust_std_name(id2string(
        ns.lookup(to_symbol_expr(instruction.call_function()).get_identifier())
          .pretty_name));
      const std::string method = std_name.substr(std_name.rfind(':') + 1);
      const irep_idt walk = tail.has_value()
                              ? tail_function(method, parameters, result)
                              : walk_function(method, parameters, result);
      const symbolt &symbol = ns.lookup(walk);
      instruction.call_function() = symbol.symbol_expr();
      instruction.call_arguments() = arguments;
      ++(tail.has_value() ? statistics.tail_searches : statistics.searches);
    }
  }
  compute_definitions(body);
  body.compute_incoming_edges();
  propagate_conditions(body);
}

/// \return true if \p expr is a parameter of the function that the
///   function never assigns, or a constant
static bool fixed_value(
  const exprt &expr,
  const std::map<irep_idt, std::size_t> &definitions,
  const namespacet &ns)
{
  const exprt e = skip_typecast(expr);
  if(e.is_constant())
    return true;
  if(e.id() != ID_symbol)
    return false;
  const symbolt *symbol = nullptr;
  const irep_idt &id = to_symbol_expr(e).get_identifier();
  const auto d = definitions.find(id);
  return !ns.lookup(id, symbol) && symbol->is_parameter &&
         (d == definitions.end() || d->second == 0);
}

/// \return the collection that an index operation with a range views, if
///   it is a prefix (`&c[..k]`, a walk of at most the collection's length),
///   the whole collection (`&c[..]`), or a suffix from a parameter that the
///   function does not assign or a constant (`&self.tree_order[start..]`;
///   suffixes from a cursor that moves are tail views, perf_tail.h)
std::optional<exprt> rust_lowert::range_view(
  const irep_idt &callee,
  const exprt::operandst &arguments) const
{
  const auto kind = range_index(callee, ns);
  if(!kind.has_value() || arguments.size() != 2)
    return {};
  if(*kind == range_kindt::FROM)
  {
    exprt r = skip_typecast(arguments[1]);
    if(r.id() == ID_symbol)
    {
      const auto d = assigned.find(to_symbol_expr(r).get_identifier());
      if(d == assigned.end())
        return {};
      r = skip_typecast(d->second);
    }
    if(r.id() != ID_struct || r.operands().size() != 1)
      return {};
    exprt start = skip_typecast(r.operands().front());
    if(start.id() == ID_symbol)
    {
      const auto d = assigned.find(to_symbol_expr(start).get_identifier());
      if(d != assigned.end())
        start = d->second;
    }
    if(!fixed_value(start, definitions, ns))
      return {};
  }
  else if(*kind != range_kindt::TO && *kind != range_kindt::FULL)
    return {};
  const exprt &base = arguments.front();
  if(base.type().id() != ID_pointer && !fat_pointer(base.type(), ns))
    return {};
  return collection(base);
}

void rust_lowert::compute_views(const goto_programt &body)
{
  // In two rounds, for views defined after their use in the body.
  for(int round = 0; round < 2; ++round)
  {
    for(const auto &instruction : body.instructions)
    {
      // a copy of a view (`iter = into_iter(..)` in a `for` loop)
      if(instruction.is_assign() && instruction.assign_lhs().id() == ID_symbol)
      {
        const irep_idt &lhs =
          to_symbol_expr(instruction.assign_lhs()).get_identifier();
        const exprt rhs = skip_typecast(instruction.assign_rhs());
        if(
          definitions[lhs] == 1 && views.count(lhs) == 0 &&
          rhs.id() == ID_symbol &&
          rhs.type() == instruction.assign_lhs().type())
        {
          const auto view = views.find(to_symbol_expr(rhs).get_identifier());
          if(view != views.end())
            views.emplace(lhs, view->second);
        }
        continue;
      }
      if(
        !instruction.is_function_call() ||
        instruction.call_function().id() != ID_symbol ||
        instruction.call_lhs().id() != ID_symbol ||
        instruction.call_arguments().empty())
      {
        continue;
      }
      const irep_idt &lhs =
        to_symbol_expr(instruction.call_lhs()).get_identifier();
      if(definitions[lhs] != 1 || views.count(lhs) != 0)
        continue;
      const irep_idt &callee =
        to_symbol_expr(instruction.call_function()).get_identifier();
      const auto &arguments = instruction.call_arguments();
      std::optional<exprt> c;
      const auto operation = perf_rust_operation(callee, ns);
      if(operation.has_value())
      {
        if(operation->kind == opt::VIEW)
        {
          c = collection(arguments.front());
          if(!c.has_value())
            c = cell_value(arguments.front());
          // `v.into_iter()` of a collection passed by value: the iterator
          // yields the collection's items (not of a local slice or `str`,
          // which is often a window or the item of a loop: semver's
          // `for lhs in s.split('.') { lhs.bytes().all(..) }`)
          const exprt &a = skip_typecast(arguments.front());
          if(
            !c.has_value() && a.id() == ID_symbol &&
            !length_members(a.type(), ns).empty() && !fat_pointer(a.type(), ns))
          {
            c = exprt{address_of_exprt{a}};
          }
        }
      }
      else if(const auto range = range_view(callee, arguments))
        c = range;
      else if(view_accessors != nullptr)
      {
        const auto accessor = view_accessors->find(callee);
        if(
          accessor == view_accessors->end() ||
          accessor->second.parameters.size() != arguments.size())
        {
          continue;
        }
        replace_symbolt replace;
        bool matches = true;
        for(std::size_t i = 0; i < arguments.size() && matches; ++i)
        {
          const symbolt *parameter = nullptr;
          const exprt argument = forward(arguments[i]);
          matches = !ns.lookup(accessor->second.parameters[i], parameter) &&
                    parameter->type == argument.type();
          if(matches)
            replace.insert(parameter->symbol_expr(), argument);
        }
        if(!matches)
          continue;
        exprt v = accessor->second.collection;
        replace(v);
        v = simplify_expr(v, ns);
        const bool stable = v.id() == ID_address_of
                              ? stable_object(to_address_of_expr(v).object())
                              : v.id() == ID_symbol;
        if(stable && v.type().id() == ID_pointer)
          c = v;
      }
      if(c.has_value())
        views.emplace(lhs, *c);
    }
  }
}

std::optional<view_accessort> rust_lowert::view_accessor(
  const irep_idt &function,
  const goto_functiont &goto_function)
{
  const goto_programt &body = goto_function.body;
  views.clear();
  tails.clear();
  compute_definitions(body);
  std::optional<irep_idt> returned;
  for(const auto &instruction : body.instructions)
  {
    if(!instruction.is_set_return_value())
      continue;
    const exprt &value = skip_typecast(instruction.return_value());
    if(returned.has_value() || value.id() != ID_symbol)
      return {};
    returned = to_symbol_expr(value).get_identifier();
  }
  if(!returned.has_value() || definitions[*returned] != 1)
    return {};
  compute_views(body);
  const auto view = views.find(*returned);
  if(view == views.end())
    return {};
  const std::vector<irep_idt> &parameters = goto_function.parameter_identifiers;
  for(const auto &symbol : find_symbol_identifiers(view->second))
  {
    if(
      std::find(parameters.begin(), parameters.end(), symbol) ==
      parameters.end())
      return {};
  }
  return view_accessort{view->second, parameters};
}

/// A `for` loop over a view of a collection calls `Iterator::next` on the
/// view in every iteration until it returns None. Before each such call,
/// add a counter of the calls and a test that leaves the loop (to where the
/// None case goes) when the counter reaches the collection's length: the
/// loop is then a counted loop over the collection (its summary is linear
/// in the length, and the gating sees its trip count). A view's iterator
/// returns at most as many items as the collection has, and the collection
/// cannot change while the iterator borrows it.
void rust_lowert::count_view_loops(goto_programt &body)
{
  std::vector<goto_programt::targett> calls;
  for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
  {
    if(
      t->is_function_call() && t->call_function().id() == ID_symbol &&
      t->call_lhs().id() == ID_symbol && t->call_arguments().size() == 1)
    {
      calls.push_back(t);
    }
  }
  std::size_t added = 0;
  for(auto t : calls)
  {
    if(added >= 64)
      break;
    const symbolt *symbol = nullptr;
    if(
      ns.lookup(to_symbol_expr(t->call_function()).get_identifier(), symbol) ||
      symbol->pretty_name.empty())
    {
      continue;
    }
    const auto method =
      iterator_method(perf_rust_std_name(id2string(symbol->pretty_name)));
    if(!method.has_value() || *method != "next")
      continue;
    // (`_7 = &mut iter; next(_7)`)
    const exprt argument = skip_typecast(forward(t->call_arguments().front()));
    if(
      argument.id() != ID_address_of ||
      to_address_of_expr(argument).object().id() != ID_symbol)
    {
      continue;
    }
    const irep_idt iterator =
      to_symbol_expr(to_address_of_expr(argument).object()).get_identifier();
    const auto c = collection(argument);
    if(
      !c.has_value() || c->type().id() != ID_pointer ||
      length_members(to_pointer_type(c->type()).base_type(), ns).empty())
    {
      continue;
    }
    // where the None case goes: the first test `.. == 0` of the result
    // after the call
    const irep_idt result = to_symbol_expr(t->call_lhs()).get_identifier();
    std::optional<goto_programt::targett> none;
    auto p = std::next(t);
    for(std::size_t i = 0; i < 8 && p != body.instructions.end(); ++i)
    {
      if(p->is_goto() && p->condition().is_true())
      {
        p = p->get_target();
        continue;
      }
      if(p->is_assign() || p->is_skip() || p->is_location())
      {
        ++p;
        continue;
      }
      // the result, or a temporary computed from it (`_8 = discriminant(_6);
      // switchInt(_8)`)
      auto mentions = [&](const exprt &e)
      {
        if(has_symbol_expr(e, result, false))
          return true;
        for(const auto &symbol : find_symbol_identifiers(e))
        {
          const auto value = assigned.find(symbol);
          if(
            value != assigned.end() &&
            has_symbol_expr(value->second, result, false))
          {
            return true;
          }
        }
        return false;
      };
      if(
        p->is_goto() && p->condition().id() == ID_equal &&
        mentions(p->condition()) &&
        (to_equal_expr(p->condition()).rhs().is_zero() ||
         to_equal_expr(p->condition()).lhs().is_zero()))
      {
        none = p->get_target();
      }
      break;
    }
    if(!none.has_value())
      continue;
    // the iterator's definition, where the counter starts
    std::optional<goto_programt::targett> start;
    for(auto d = body.instructions.begin(); d != body.instructions.end(); ++d)
    {
      const exprt *lhs = d->is_assign()          ? &d->assign_lhs()
                         : d->is_function_call() ? &d->call_lhs()
                                                 : nullptr;
      if(
        lhs != nullptr && lhs->id() == ID_symbol &&
        to_symbol_expr(*lhs).get_identifier() == iterator)
      {
        start = d;
        break;
      }
    }
    if(!start.has_value())
      continue;
    const exprt length = length_of(*c, ns);
    const symbol_exprt count = new_local("item_count", length.type());
    const source_locationt &location = t->source_location();
    const auto declaration =
      body.insert_after(*start, goto_programt::make_decl(count, location));
    body.insert_after(
      declaration,
      goto_programt::make_assignment(
        count, from_integer(0, count.type()), location));
    goto_programt::targett here = t;
    auto increment = goto_programt::make_assignment(
      count, plus_exprt{count, from_integer(1, count.type())}, location);
    body.insert_before_swap(here, increment);
    auto test = goto_programt::make_goto(
      *none, not_exprt{binary_relation_exprt{count, ID_lt, length}}, location);
    body.insert_before_swap(here, test);
    ++added;
    ++statistics.counted_loops;
  }
  if(added != 0)
    body.update();
}

symbol_exprt rust_lowert::new_local(const std::string &base, const typet &type)
{
  std::size_t n = 0;
  irep_idt name;
  do
    name = id2string(function_id) + "::perf_rust::" + base + "$" +
           std::to_string(n++);
  while(goto_model.symbol_table.has_symbol(name));
  symbolt symbol{name, type, ID_C};
  symbol.base_name = base;
  symbol.is_lvalue = true;
  symbol.is_thread_local = true;
  symbol.is_file_local = true;
  symbol.is_auxiliary = true;
  symbol.is_state_var = true;
  goto_model.symbol_table.insert(symbol);
  return symbol.symbol_expr();
}

/// Iterator methods that call their closures once per item (consumers).
static bool iterator_consumer(const std::string &method)
{
  if(iterator_walk(method))
    return true;
  for(const char *m :
      {"try_fold",
       "try_for_each",
       "reduce",
       "partition",
       "unzip",
       "rfold",
       "try_rfold",
       "is_sorted_by",
       "is_sorted_by_key",
       "max_by_key",
       "min_by_key"})
  {
    if(method == m)
      return true;
  }
  return false;
}

/// \return the closure values that \p object (an iterator value) holds,
///   with their struct tags: the closures of the adapters it consists of
static void closures_in(
  const exprt &object,
  const closure_functionst &closures,
  const namespacet &ns,
  std::size_t depth,
  std::vector<exprt> &result)
{
  const typet &type = object.type();
  if(depth > 8 || (type.id() != ID_struct_tag && type.id() != ID_union_tag))
    return;
  if(
    type.id() == ID_struct_tag &&
    closures.count(to_struct_tag_type(type).get_identifier()) != 0)
  {
    result.push_back(object);
    return;
  }
  const struct_union_typet &s = type.id() == ID_struct_tag
                                  ? static_cast<const struct_union_typet &>(
                                      ns.follow_tag(to_struct_tag_type(type)))
                                  : static_cast<const struct_union_typet &>(
                                      ns.follow_tag(to_union_tag_type(type)));
  for(const auto &component : s.components())
  {
    if(
      component.type().id() == ID_struct_tag ||
      component.type().id() == ID_union_tag)
    {
      closures_in(
        member_exprt{object, component.get_name(), component.type()},
        closures,
        ns,
        depth + 1,
        result);
    }
  }
}

/// \return true if \p function, the body of a closure, may do more than a
///   constant amount of work per call: it has a loop, calls a std operation
///   that walks, grows or shifts a collection, calls through a pointer, or
///   calls a function outside std that does (up to \p depth calls deep)
static bool nontrivial_closure(
  const goto_modelt &goto_model,
  const irep_idt &function,
  const namespacet &ns,
  std::size_t depth)
{
  const auto f = goto_model.goto_functions.function_map.find(function);
  if(f == goto_model.goto_functions.function_map.end())
    return false;
  if(!f->second.body_available())
    return id2string(function).compare(0, 11, "perf_rust::") == 0;
  for(const auto &instruction : f->second.body.instructions)
  {
    if(instruction.is_backwards_goto())
      return true;
    if(!instruction.is_function_call())
      continue;
    if(instruction.call_function().id() != ID_symbol)
      return true;
    const irep_idt &callee =
      to_symbol_expr(instruction.call_function()).get_identifier();
    if(id2string(callee).compare(0, 11, "perf_rust::") == 0)
      return true;
    if(const auto operation = perf_rust_operation(callee, ns))
    {
      if(
        operation->kind == opt::WALK || operation->kind == opt::INSERT ||
        operation->kind == opt::REMOVE || operation->kind == opt::APPEND)
      {
        return true;
      }
      continue;
    }
    const auto g = goto_model.goto_functions.function_map.find(callee);
    if(
      g == goto_model.goto_functions.function_map.end() ||
      !g->second.body_available() || g->second.body.instructions.empty())
    {
      continue;
    }
    const std::string &file = id2string(
      g->second.body.instructions.front().source_location().get_file());
    if(file.find("/rustlib/src/rust/library/") != std::string::npos)
      continue;
    if(depth == 0 || nontrivial_closure(goto_model, callee, ns, depth - 1))
      return true;
  }
  return false;
}

/// After each call of an iterator consumer (`any`, `position`, `fold`,
/// `collect`, `for_each`, `FromIterator::from_iter`, `Extend::extend`)
/// whose iterator or arguments hold closures, add a loop that calls the
/// closures: once per item of the collection the iterator views if it is
/// known (`i < c.len`), else an unknown number of times. The consumers'
/// bodies are replaced by the table's summaries (or their loops are in std
/// code), so without these loops the work of a closure (a search of
/// another collection per item, F6; a search of the collection that the
/// iteration grows, F7) would not be seen in the crate's function.
void rust_lowert::closure_loops(goto_programt &body)
{
  if(closures == nullptr || closures->empty() || body.instructions.empty())
    return;
  const std::string &file =
    id2string(body.instructions.front().source_location().get_file());
  if(file.find("/rustlib/src/rust/library/") != std::string::npos)
    return;
  std::size_t added = 0;
  for(auto t = body.instructions.begin();
      t != body.instructions.end() && added < 32;
      ++t)
  {
    if(!t->is_function_call() || t->call_function().id() != ID_symbol)
      continue;
    const symbolt *symbol = nullptr;
    if(
      ns.lookup(to_symbol_expr(t->call_function()).get_identifier(), symbol) ||
      symbol->pretty_name.empty())
    {
      continue;
    }
    const std::string name = perf_rust_std_name(id2string(symbol->pretty_name));
    const auto ends_with = [&name](const std::string &suffix)
    {
      return name.size() >= suffix.size() &&
             name.compare(name.size() - suffix.size(), suffix.size(), suffix) ==
               0;
    };
    std::optional<std::size_t> iterator;
    if(const auto method = iterator_method(name))
    {
      if(iterator_consumer(*method))
        iterator = 0;
    }
    else if(ends_with(" as iter::FromIterator>::from_iter"))
      iterator = 0;
    else if(ends_with(" as iter::Extend>::extend"))
      iterator = 1;
    const auto &arguments = t->call_arguments();
    if(!iterator.has_value() || *iterator >= arguments.size())
      continue;
    std::vector<exprt> values;
    for(std::size_t i = *iterator; i < arguments.size(); ++i)
    {
      const exprt &a = arguments[i];
      if(a.type().id() == ID_pointer)
      {
        const typet &base = to_pointer_type(a.type()).base_type();
        if(base.id() == ID_struct_tag)
          closures_in(dereference_exprt{a}, *closures, ns, 0, values);
      }
      else
        closures_in(a, *closures, ns, 0, values);
    }
    if(values.empty())
      continue;
    const source_locationt &location = t->source_location();
    goto_programt loop;
    // The number of items: the viewed collection's length, if known.
    std::optional<exprt> length;
    if(const auto c = collection(arguments[*iterator]))
    {
      if(
        c->type().id() == ID_pointer &&
        !length_members(to_pointer_type(c->type()).base_type(), ns).empty())
      {
        length = length_of(*c, ns);
      }
    }
    exprt condition;
    std::optional<symbol_exprt> index;
    if(length.has_value())
    {
      index = new_local("item_index", length->type());
      loop.add(goto_programt::make_decl(*index, location));
      loop.add(goto_programt::make_assignment(
        *index, from_integer(0, index->type()), location));
      condition = binary_relation_exprt{*index, ID_lt, *length};
    }
    else
    {
      const symbol_exprt more = new_local("more_items", bool_typet{});
      loop.add(goto_programt::make_decl(more, location));
      condition = more;
    }
    goto_programt::targett head;
    if(index.has_value())
    {
      head = loop.add(
        goto_programt::make_incomplete_goto(not_exprt{condition}, location));
    }
    else
    {
      const symbol_exprt &more = to_symbol_expr(condition);
      head = loop.add(goto_programt::make_assignment(
        more, side_effect_expr_nondett{bool_typet{}, location}, location));
      loop.add(goto_programt::make_incomplete_goto(not_exprt{more}, location));
    }
    std::size_t calls = 0;
    for(const auto &value : values)
    {
      const irep_idt &tag = to_struct_tag_type(value.type()).get_identifier();
      for(const auto &function : closures->at(tag))
      {
        // a closure with constant work per item adds nothing to the walk
        // of the consumer
        if(!nontrivial_closure(goto_model, function, ns, 2))
          continue;
        const symbolt &f = ns.lookup(function);
        const code_typet &type = to_code_type(f.type);
        if(type.parameters().empty())
          continue;
        exprt::operandst call_arguments;
        const typet &self = type.parameters().front().type();
        if(self == value.type())
          call_arguments.push_back(value);
        else if(
          self.id() == ID_pointer &&
          to_pointer_type(self).base_type() == value.type())
        {
          call_arguments.push_back(address_of_exprt{value});
        }
        else
          continue;
        for(std::size_t i = 1; i < type.parameters().size(); ++i)
        {
          const symbol_exprt item =
            new_local("item", type.parameters()[i].type());
          loop.add(goto_programt::make_decl(item, location));
          loop.add(goto_programt::make_assignment(
            item, side_effect_expr_nondett{item.type(), location}, location));
          call_arguments.push_back(item);
        }
        exprt lhs = nil_exprt{};
        if(type.return_type().id() != ID_empty)
        {
          lhs = new_local("result", type.return_type());
          loop.add(goto_programt::make_decl(to_symbol_expr(lhs), location));
        }
        loop.add(goto_programt::make_function_call(
          code_function_callt{lhs, f.symbol_expr(), call_arguments}, location));
        ++calls;
      }
    }
    if(calls == 0)
      continue;
    if(index.has_value())
    {
      loop.add(goto_programt::make_assignment(
        *index, plus_exprt{*index, from_integer(1, index->type())}, location));
    }
    loop.add(goto_programt::make_goto(head, true_exprt{}, location));
    const auto end = loop.add(goto_programt::make_skip(location));
    for(auto &instruction : loop.instructions)
    {
      if(instruction.is_incomplete_goto())
        instruction.complete_goto(end);
    }
    body.destructive_insert(std::next(t), loop);
    ++added;
    ++statistics.closure_loops;
    statistics.closure_calls += calls;
  }
  if(added != 0)
    body.update();
}

void rust_lowert::compute_definitions(const goto_programt &body)
{
  definitions.clear();
  assigned.clear();
  for(const auto &instruction : body.instructions)
  {
    if(instruction.is_assign() && instruction.assign_lhs().id() == ID_symbol)
    {
      const irep_idt &id =
        to_symbol_expr(instruction.assign_lhs()).get_identifier();
      if(++definitions[id] == 1)
        assigned[id] = instruction.assign_rhs();
      else
        assigned.erase(id);
    }
    else if(
      instruction.is_function_call() &&
      instruction.call_lhs().id() == ID_symbol)
    {
      const irep_idt &id =
        to_symbol_expr(instruction.call_lhs()).get_identifier();
      ++definitions[id];
      assigned.erase(id);
    }
  }
}

void rust_lowert::table_summary(
  const irep_idt &function,
  const goto_functiont &goto_function,
  const perf_rust_operationt &operation)
{
  const symbolt &symbol = ns.lookup(function);
  const code_typet &type = to_code_type(symbol.type);
  function_summaryt summary;
  summary.fingerprint = perf_fingerprint(function, goto_function);
  if(!goto_function.body.instructions.empty())
  {
    summary.file =
      goto_function.body.instructions.front().source_location().get_file();
  }
  std::optional<perf_patht> length;
  const std::size_t receiver = operation.collection;
  if(receiver < type.parameters().size())
  {
    length = length_path(type.parameters()[receiver].type(), ns, receiver);
  }
  auto writes_receiver = [&]()
  {
    summary.effects.written_arguments.insert(receiver);
    summary.effects.allocates = true;
    if(
      receiver < type.parameters().size() &&
      type.parameters()[receiver].type().id() == ID_pointer)
    {
      summary.effects.written_fields = perf_whole_object_fields(
        to_pointer_type(type.parameters()[receiver].type()).base_type(), ns);
    }
  };
  perf_growth_conditiont unconditional;
  unconditional.kind = perf_growth_conditiont::kindt::UNCONDITIONAL;
  switch(operation.kind)
  {
  case opt::LEN:
  case opt::IS_EMPTY:
  case opt::VIEW:
    break;
  case opt::WALK:
    if(!length.has_value())
      return;
    summary.cost.cost_class = perf_costt::classt::LINEAR;
    summary.cost.paths.insert(*length);
    summary.effects.allocates = true;
    break;
  case opt::PUSH:
  case opt::APPEND:
    if(!length.has_value())
      return;
    writes_receiver();
    if(receiver != 0)
    {
      // a read into a buffer argument: the reader changes too
      summary.effects.written_arguments.insert(0);
      summary.effects.io = true;
    }
    summary.grown_fields[*length] = operation.kind == opt::PUSH ? "1" : "n";
    summary.growth_conditions[*length] = unconditional;
    break;
  case opt::INSERT:
  {
    if(!length.has_value())
      return;
    writes_receiver();
    summary.cost.cost_class = perf_costt::classt::LINEAR;
    summary.cost.paths.insert(*length);
    // splice and insert_str insert a variable number of items
    const std::string name = perf_rust_std_name(id2string(symbol.pretty_name));
    const bool variable =
      name.size() >= 6 &&
      (name.compare(name.size() - 6, 6, "splice") == 0 ||
       name.compare(name.size() - 10, 10, "insert_str") == 0);
    summary.grown_fields[*length] = variable ? "n" : "1";
    summary.steps[*length] = variable ? "n" : "1";
    summary.growth_conditions[*length] = unconditional;
    break;
  }
  case opt::REMOVE:
  {
    if(!length.has_value())
      return;
    writes_receiver();
    summary.cost.cost_class = perf_costt::classt::LINEAR;
    summary.cost.paths.insert(*length);
    summary.shrunk_fields.insert(*length);
    // `drain(..)` removes all items: its walk consumes the collection
    const std::string name = perf_rust_std_name(id2string(symbol.pretty_name));
    const std::string pretty = id2string(symbol.pretty_name);
    const std::string full = "ops::RangeFull>";
    if(
      name.size() >= 7 && name.compare(name.size() - 7, 7, "::drain") == 0 &&
      pretty.size() >= full.size() &&
      pretty.compare(pretty.size() - full.size(), full.size(), full) == 0)
    {
      summary.emptied_fields.insert(*length);
      summary.consumed_paths.insert(*length);
    }
    break;
  }
  case opt::POP:
    if(!length.has_value())
      return;
    writes_receiver();
    summary.shrunk_fields.insert(*length);
    break;
  case opt::CLEAR:
  {
    if(!length.has_value())
      return;
    writes_receiver();
    // `truncate(n)` keeps the first n items: a decrease, not a reset
    const std::string name = perf_rust_std_name(id2string(symbol.pretty_name));
    if(name.size() >= 8 && name.compare(name.size() - 8, 8, "truncate") == 0)
    {
      summary.shrunk_fields.insert(*length);
      summary.truncated_fields.insert(*length);
    }
    else
    {
      summary.reset_fields.insert(*length);
      summary.emptied_fields.insert(*length);
    }
    break;
  }
  case opt::CONSTANT:
  {
    const std::string name = perf_rust_std_name(id2string(symbol.pretty_name));
    const std::string method = name.substr(name.rfind(':') + 1);
    if(
      method != "get" && method != "contains" && method != "contains_key" &&
      method != "get_key_value")
    {
      writes_receiver();
    }
    break;
  }
  }
  database.add(function, summary, perf_summary_sourcet::RUST_TABLE);
  ++statistics.table_functions;
}

/// \return true if \p type is a Rust enum as Kani lays out tagged enums: a
///   struct with the discriminant `case` and the variants' data `cases`
static bool tagged_enum(const typet &type, const namespacet &ns)
{
  if(type.id() != ID_struct_tag)
    return false;
  const struct_typet &s = ns.follow_tag(to_struct_tag_type(type));
  return s.has_component("case") && s.has_component("cases");
}

/// \return true if \p expr reads the discriminant of the symbol \p id
static bool reads_case(const exprt &expr, const irep_idt &id)
{
  if(
    expr.id() == ID_member &&
    to_member_expr(expr).get_component_name() == "case" &&
    to_member_expr(expr).compound().id() == ID_symbol &&
    to_symbol_expr(to_member_expr(expr).compound()).get_identifier() == id)
  {
    return true;
  }
  for(const auto &operand : expr.operands())
  {
    if(reads_case(operand, id))
      return true;
  }
  return false;
}

/// Replace the reads of the discriminant of \p id in \p expr by \p value.
static void
replace_case(exprt &expr, const irep_idt &id, const mp_integer &value)
{
  if(reads_case(expr, id) && expr.id() == ID_member)
  {
    expr = from_integer(value, expr.type());
    return;
  }
  for(auto &operand : expr.operands())
    replace_case(operand, id, value);
}

/// \return the indices of the parameters of \p function that are enums
///   passed by value whose discriminant the body reads (a `match` on them)
static std::vector<std::size_t>
dispatch_parameters(const goto_functiont &function, const namespacet &ns)
{
  std::vector<std::size_t> result;
  const auto &parameters = function.parameter_identifiers;
  for(std::size_t i = 0; i < parameters.size(); ++i)
  {
    const symbolt *symbol = nullptr;
    if(
      parameters[i].empty() || ns.lookup(parameters[i], symbol) ||
      !tagged_enum(symbol->type, ns))
    {
      continue;
    }
    bool reads = false;
    for(const auto &instruction : function.body.instructions)
    {
      if(instruction.has_condition())
        reads |= reads_case(instruction.condition(), parameters[i]);
      if(instruction.is_assign())
        reads |= reads_case(instruction.assign_rhs(), parameters[i]);
    }
    if(reads)
      result.push_back(i);
  }
  return result;
}

/// \return the variant of the enum value \p argument of a call in \p body,
///   if it is a constant: a local that the function builds once (`t.cases.X
///   := ..; t.case := K`), possibly through copies
static std::optional<mp_integer> constant_variant(
  const goto_programt &body,
  const exprt &argument,
  const namespacet &ns)
{
  exprt a = skip_typecast(argument);
  for(std::size_t depth = 0; depth < 4 && a.id() == ID_symbol; ++depth)
  {
    const irep_idt &id = to_symbol_expr(a).get_identifier();
    std::optional<exprt> copy;
    std::optional<mp_integer> variant;
    std::size_t whole = 0;
    std::size_t cases = 0;
    for(const auto &instruction : body.instructions)
    {
      const exprt *lhs = instruction.is_assign() ? &instruction.assign_lhs()
                         : instruction.is_function_call()
                           ? &instruction.call_lhs()
                           : nullptr;
      if(lhs == nullptr || lhs->is_nil())
        continue;
      if(lhs->id() == ID_symbol && to_symbol_expr(*lhs).get_identifier() == id)
      {
        ++whole;
        if(instruction.is_assign())
          copy = skip_typecast(instruction.assign_rhs());
        continue;
      }
      const exprt &root = perf_lhs_root(*lhs);
      if(root.id() != ID_symbol || to_symbol_expr(root).get_identifier() != id)
        continue;
      if(
        lhs->id() == ID_member &&
        to_member_expr(*lhs).get_component_name() == "case" &&
        to_member_expr(*lhs).compound() == root && instruction.is_assign())
      {
        ++cases;
        const exprt value =
          simplify_expr(skip_typecast(instruction.assign_rhs()), ns);
        if(value.is_constant())
          variant = numeric_cast<mp_integer>(to_constant_expr(value));
      }
      else if(
        !(lhs->id() == ID_member &&
          to_member_expr(*lhs).get_component_name() == "cases") &&
        !(lhs->id() == ID_member &&
          to_member_expr(*lhs).compound().id() == ID_member &&
          to_member_expr(to_member_expr(*lhs).compound())
              .get_component_name() == "cases"))
      {
        return {};
      }
    }
    if(whole == 0 && cases == 1)
      return variant;
    if(whole == 1 && cases == 0 && copy.has_value() && copy->id() == ID_symbol)
    {
      a = *copy;
      continue;
    }
    return {};
  }
  return {};
}

/// Make the copy of \p function in which parameter \p parameter has the
/// variant \p variant: its locals are renamed, the reads of the
/// discriminant become the constant, and the arms of the other variants are
/// removed.
static irep_idt specialise(
  goto_modelt &goto_model,
  const irep_idt &function,
  std::size_t parameter,
  const mp_integer &variant)
{
  const irep_idt name = id2string(function) + "$variant" +
                        std::to_string(parameter) + "_" +
                        integer2string(variant);
  if(goto_model.goto_functions.function_map.count(name) != 0)
    return name;
  const symbolt &original = goto_model.symbol_table.lookup_ref(function);
  const goto_functiont &source =
    goto_model.goto_functions.function_map.at(function);
  const std::string prefix = id2string(function) + "::";
  rename_symbolt rename;
  std::set<irep_idt> locals;
  auto collect = [&](const exprt &e)
  {
    for(const auto &id : find_symbol_identifiers(e))
    {
      if(id2string(id).compare(0, prefix.size(), prefix) == 0)
        locals.insert(id);
    }
  };
  for(const auto &instruction : source.body.instructions)
  {
    instruction.apply(collect);
    if(instruction.has_condition())
      collect(instruction.condition());
  }
  for(const auto &id : source.parameter_identifiers)
    locals.insert(id);
  for(const auto &id : locals)
  {
    const irep_idt renamed =
      id2string(name) + "::" + id2string(id).substr(prefix.size());
    rename.insert_expr(id, renamed);
    const symbolt *symbol = goto_model.symbol_table.lookup(id);
    if(symbol != nullptr)
    {
      symbolt copy = *symbol;
      copy.name = renamed;
      goto_model.symbol_table.insert(std::move(copy));
    }
  }
  symbolt symbol = original;
  symbol.name = name;
  symbol.pretty_name = id2string(original.pretty_name) + " [variant " +
                       integer2string(variant) + "]";
  code_typet &type = to_code_type(symbol.type);
  for(auto &p : type.parameters())
  {
    exprt e = symbol_exprt{p.get_identifier(), p.type()};
    rename(e);
    p.set_identifier(to_symbol_expr(e).get_identifier());
  }
  const irep_idt renamed_parameter =
    type.parameters()[parameter].get_identifier();
  goto_model.symbol_table.insert(symbol);

  goto_functiont &copy = goto_model.goto_functions.function_map[name];
  copy.body.copy_from(source.body);
  copy.set_parameter_identifiers(type);
  const namespacet ns{goto_model.symbol_table};
  // locals with a single definition that becomes a constant (`_3 =
  // discriminant(token)`)
  std::map<irep_idt, std::size_t> definitions;
  for(auto &instruction : copy.body.instructions)
  {
    instruction.transform(
      [&](exprt e) -> std::optional<exprt>
      {
        if(rename(e))
          return {};
        return e;
      });
    if(instruction.has_condition())
    {
      exprt c = instruction.condition();
      rename(c);
      instruction.condition_nonconst() = c;
    }
    if(instruction.is_assign() && instruction.assign_lhs().id() == ID_symbol)
      ++definitions[to_symbol_expr(instruction.assign_lhs()).get_identifier()];
    else if(
      instruction.is_function_call() &&
      instruction.call_lhs().id() == ID_symbol)
    {
      ++definitions[to_symbol_expr(instruction.call_lhs()).get_identifier()];
    }
  }
  replace_symbolt constants;
  for(auto &instruction : copy.body.instructions)
  {
    if(instruction.is_assign())
    {
      exprt rhs = instruction.assign_rhs();
      replace_case(rhs, renamed_parameter, variant);
      instruction.assign_rhs_nonconst() = rhs;
      const exprt value = simplify_expr(rhs, ns);
      if(
        value.is_constant() && instruction.assign_lhs().id() == ID_symbol &&
        definitions[to_symbol_expr(instruction.assign_lhs())
                      .get_identifier()] == 1)
      {
        constants.insert(to_symbol_expr(instruction.assign_lhs()), value);
      }
    }
  }
  for(auto &instruction : copy.body.instructions)
  {
    if(!instruction.is_goto() || !instruction.has_condition())
      continue;
    exprt c = instruction.condition();
    replace_case(c, renamed_parameter, variant);
    constants(c);
    c = simplify_expr(c, ns);
    if(c.is_false())
      instruction.turn_into_skip();
    else
      instruction.condition_nonconst() = c;
  }
  copy.body.update();
  remove_unreachable(copy.body);
  copy.body.update();
  return name;
}

/// Specialise the calls of dispatchers (functions that `match` on an enum
/// parameter passed by value) that pass a constant variant: roxmltree's
/// `Context::token(Token::Comment(..))` only runs the comment's arm, whose
/// summary does not grow the namespaces as the element end's arm does.
/// \return the number of specialised calls
static std::size_t specialise_dispatchers(goto_modelt &goto_model)
{
  const namespacet ns{goto_model.symbol_table};
  std::map<irep_idt, std::vector<std::size_t>> dispatchers;
  for(const auto &entry : goto_model.goto_functions.function_map)
  {
    if(
      !entry.second.body_available() ||
      perf_rust_operation(entry.first, ns).has_value())
    {
      continue;
    }
    auto parameters = dispatch_parameters(entry.second, ns);
    if(!parameters.empty())
      dispatchers.emplace(entry.first, std::move(parameters));
  }
  if(dispatchers.empty())
    return 0;
  std::vector<irep_idt> callers;
  for(const auto &entry : goto_model.goto_functions.function_map)
  {
    if(entry.second.body_available())
      callers.push_back(entry.first);
  }
  std::size_t count = 0;
  for(const auto &caller : callers)
  {
    std::vector<std::pair<goto_programt::targett, irep_idt>> redirect;
    goto_programt &body = goto_model.goto_functions.function_map[caller].body;
    for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
    {
      if(!t->is_function_call() || t->call_function().id() != ID_symbol)
        continue;
      const irep_idt &callee =
        to_symbol_expr(t->call_function()).get_identifier();
      const auto dispatcher = dispatchers.find(callee);
      if(dispatcher == dispatchers.end())
        continue;
      for(const std::size_t parameter : dispatcher->second)
      {
        if(parameter >= t->call_arguments().size())
          continue;
        const auto variant =
          constant_variant(body, t->call_arguments()[parameter], ns);
        if(!variant.has_value())
          continue;
        redirect.emplace_back(
          t, specialise(goto_model, callee, parameter, *variant));
        break;
      }
    }
    for(auto &entry : redirect)
    {
      entry.first->call_function() =
        goto_model.symbol_table.lookup_ref(entry.second).symbol_expr();
      ++count;
    }
  }
  return count;
}

/// \return the functions with the bodies of closures (`f::{closure#0}`),
///   by the struct tag of the closure type their first parameter has (by
///   value or as a pointer)
static closure_functionst closure_functions(const goto_modelt &goto_model)
{
  const namespacet ns{goto_model.symbol_table};
  closure_functionst result;
  for(const auto &entry : goto_model.goto_functions.function_map)
  {
    if(!entry.second.body_available())
      continue;
    const symbolt *symbol = goto_model.symbol_table.lookup(entry.first);
    if(symbol == nullptr || symbol->type.id() != ID_code)
      continue;
    const std::string &pretty = id2string(symbol->pretty_name);
    // the body (`..::{closure#0}`), not a shim `<{closure@..} as
    // FnOnce<..>>::call_once`
    const std::size_t at = pretty.rfind("::{closure#");
    if(
      at == std::string::npos || pretty.back() != '}' ||
      pretty.find_first_not_of("0123456789", at + 11) != pretty.size() - 1)
    {
      continue;
    }
    const code_typet &type = to_code_type(symbol->type);
    if(type.parameters().empty())
      continue;
    const typet *self = &type.parameters().front().type();
    if(self->id() == ID_pointer)
      self = &to_pointer_type(*self).base_type();
    if(self->id() != ID_struct_tag)
      continue;
    const symbolt *tag = nullptr;
    const irep_idt &tag_id = to_struct_tag_type(*self).get_identifier();
    if(
      ns.lookup(tag_id, tag) ||
      id2string(tag->pretty_name).find("{closure") == std::string::npos)
    {
      continue;
    }
    result[tag_id].push_back(entry.first);
  }
  return result;
}

/// Replace calls through members of vtables (`(*x.vtable->4)(x.data, ..)`,
/// a call of a `dyn FnMut` or of a trait object's method) that can only
/// call the functions the model stores in that member, by direct calls of
/// them (a choice between up to 4), so that the detectors see their walks
/// and growths as those of direct calls.
/// \return the number of calls replaced
static std::size_t devirtualise(goto_modelt &goto_model)
{
  const namespacet ns{goto_model.symbol_table};
  perf_function_pointerst pointers;
  pointers.collect(goto_model);
  std::size_t count = 0;
  for(auto &entry : goto_model.goto_functions.function_map)
  {
    if(!entry.second.body_available())
      continue;
    goto_programt &body = entry.second.body;
    bool changed = false;
    for(auto t = body.instructions.begin(); t != body.instructions.end(); ++t)
    {
      if(!t->is_function_call() || t->call_function().id() == ID_symbol)
        continue;
      const auto candidates = pointers.stored_candidates(t->call_function());
      if(
        !candidates.has_value() || candidates->empty() ||
        candidates->size() > 4)
        continue;
      std::vector<code_function_callt> calls;
      for(const auto &candidate : *candidates)
      {
        const symbolt *symbol = goto_model.symbol_table.lookup(candidate);
        const auto f = goto_model.goto_functions.function_map.find(candidate);
        if(
          symbol == nullptr || symbol->type.id() != ID_code ||
          f == goto_model.goto_functions.function_map.end() ||
          !f->second.body_available())
        {
          break;
        }
        const code_typet &type = to_code_type(symbol->type);
        const auto &arguments = t->call_arguments();
        if(type.parameters().size() != arguments.size())
          break;
        exprt::operandst cast;
        bool ok = true;
        for(std::size_t i = 0; i < arguments.size(); ++i)
        {
          const typet &p = type.parameters()[i].type();
          const typet &a = arguments[i].type();
          ok &= p == a || (p.id() == ID_pointer && a.id() == ID_pointer);
          cast.push_back(typecast_exprt::conditional_cast(arguments[i], p));
        }
        exprt lhs = t->call_lhs();
        if(lhs.is_not_nil() && lhs.type() != type.return_type())
          ok = false;
        if(!ok)
          break;
        calls.emplace_back(lhs, symbol->symbol_expr(), cast);
      }
      if(calls.size() != candidates->size())
        continue;
      // Kani's calls through vtables have no line: take the nearest one
      // before
      if(t->source_location().get_line().empty())
      {
        auto p = t;
        for(std::size_t i = 0; i < 8 && p != body.instructions.begin(); ++i)
        {
          --p;
          if(!p->source_location().get_line().empty())
          {
            t->source_location_nonconst() = p->source_location();
            break;
          }
        }
      }
      const source_locationt location = t->source_location();
      if(calls.size() == 1)
      {
        t->call_function() = calls.front().function();
        t->call_arguments() = calls.front().arguments();
      }
      else
      {
        // IF nondet GOTO next1; CALL f1; GOTO end; next1: ...; CALL fn; end:
        goto_programt choice;
        std::vector<goto_programt::targett> tests;
        std::vector<goto_programt::targett> starts;
        std::vector<goto_programt::targett> to_end;
        for(std::size_t i = 0; i < calls.size(); ++i)
        {
          goto_programt::targett first;
          if(i + 1 < calls.size())
          {
            first = choice.add(goto_programt::make_incomplete_goto(
              side_effect_expr_nondett{bool_typet{}, location}, location));
            tests.push_back(first);
            choice.add(goto_programt::make_function_call(calls[i], location));
            to_end.push_back(choice.add(
              goto_programt::make_incomplete_goto(true_exprt{}, location)));
          }
          else
          {
            first =
              choice.add(goto_programt::make_function_call(calls[i], location));
          }
          starts.push_back(first);
        }
        const auto end = choice.add(goto_programt::make_skip(location));
        for(std::size_t i = 0; i < tests.size(); ++i)
          tests[i]->complete_goto(starts[i + 1]);
        for(auto &g : to_end)
          g->complete_goto(end);
        body.destructive_insert(std::next(t), choice);
        t->turn_into_skip();
      }
      ++count;
      changed = true;
    }
    if(changed)
      body.update();
  }
  return count;
}

/// Reduce the integer constants of the model's instructions whose value
/// does not fit their type modulo 2^width, as rustc wraps a niche value
/// around the niche's type (`codegen_tag_value`). Kani 0.68 writes the
/// niche value of a variant below the niche range (an uninhabited variant,
/// in code that cannot run) unwrapped, and CBMC's conversions of such a
/// constant fail an invariant.
/// \return the number of constants changed
static std::size_t wrap_wide_constants(goto_modelt &goto_model)
{
  std::size_t count = 0;
  auto wrap = [&count](exprt expr) -> std::optional<exprt>
  {
    bool changed = false;
    for(auto it = expr.depth_begin(); it != expr.depth_end(); ++it)
    {
      if(
        it->id() != ID_constant ||
        (it->type().id() != ID_unsignedbv && it->type().id() != ID_signedbv))
      {
        continue;
      }
      const auto &type = to_bitvector_type(it->type());
      const irep_idt &value = to_constant_expr(*it).get_value();
      const std::size_t width = type.get_width();
      const std::string &digits = id2string(value);
      // a bvrep is hexadecimal with 4 bits per digit
      if(width == 0 || digits.size() * 4 <= width)
        continue;
      mp_integer v = string2integer(digits, 16);
      if(v < power(2, width))
        continue;
      v %= power(2, width);
      if(type.id() == ID_signedbv && v >= power(2, width - 1))
        v -= power(2, width);
      it.mutate() = from_integer(v, type);
      ++count;
      changed = true;
    }
    if(!changed)
      return {};
    return expr;
  };
  for(auto &entry : goto_model.goto_functions.function_map)
  {
    for(auto &instruction : entry.second.body.instructions)
      instruction.transform(wrap);
  }
  return count;
}

perf_rust_statisticst
perf_rust_lower(goto_modelt &goto_model, perf_summary_databaset &database)
{
  perf_rust_statisticst statistics;
  statistics.wide_constants = wrap_wide_constants(goto_model);
  // (calls through vtables first: they may pass a constant variant)
  statistics.devirtualised_calls = devirtualise(goto_model);
  statistics.specialised_calls = specialise_dispatchers(goto_model);
  const closure_functionst closures = closure_functions(goto_model);
  rust_lowert lower{goto_model, database, statistics};
  lower.set_closures(closures);
  const namespacet ns{goto_model.symbol_table};
  std::vector<irep_idt> functions;
  for(const auto &entry : goto_model.goto_functions.function_map)
    functions.push_back(entry.first);
  // Functions that return views of their parameters' collections, in two
  // rounds (accessors that call accessors).
  view_accessorst view_accessors;
  for(int round = 0; round < 2; ++round)
  {
    lower.set_view_accessors(view_accessors);
    view_accessorst found;
    for(const auto &name : functions)
    {
      const goto_functiont &function =
        goto_model.goto_functions.function_map.at(name);
      if(!function.body_available() || perf_rust_operation(name, ns))
        continue;
      if(const auto a = lower.view_accessor(name, function))
        found.emplace(name, *a);
    }
    view_accessors = std::move(found);
  }
  statistics.view_accessors = view_accessors.size();
  lower.set_view_accessors(view_accessors);
  // Functions that return a suffix view of their parameters' objects.
  tail_accessorst accessors;
  for(const auto &name : functions)
  {
    const goto_functiont &function =
      goto_model.goto_functions.function_map.at(name);
    if(!function.body_available() || perf_rust_operation(name, ns))
      continue;
    if(const auto a = lower.accessor(name, function))
      accessors.emplace(name, *a);
  }
  statistics.tail_accessors = accessors.size();
  lower.set_accessors(accessors);
  for(const auto &name : functions)
  {
    goto_functiont &function = goto_model.goto_functions.function_map[name];
    if(!function.body_available())
      continue;
    if(const auto operation = perf_rust_operation(name, ns))
    {
      // std operations are described by the table, not by their bodies
      if(
        operation->kind != opt::LEN && operation->kind != opt::IS_EMPTY &&
        operation->kind != opt::VIEW)
      {
        lower.table_summary(name, function, *operation);
      }
      continue;
    }
    lower(name, function.body);
  }
  goto_model.goto_functions.update();
  return statistics;
}

/// \return \p text with v0-mangled symbol names replaced by pretty names
static std::string demangle_text(const std::string &text, const namespacet &ns)
{
  std::string result;
  for(std::size_t i = 0; i < text.size();)
  {
    const bool start =
      text.compare(i, 2, "_R") == 0 &&
      (i == 0 || !(std::isalnum(static_cast<unsigned char>(text[i - 1])) != 0 ||
                   text[i - 1] == '_'));
    if(!start)
    {
      result += text[i++];
      continue;
    }
    std::size_t j = i;
    while(j < text.size() &&
          (std::isalnum(static_cast<unsigned char>(text[j])) != 0 ||
           text[j] == '_'))
    {
      ++j;
    }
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

void perf_rust_demangle(perf_findingt &finding, const namespacet &ns)
{
  finding.function = demangle_text(id2string(finding.function), ns);
  finding.callee = demangle_text(id2string(finding.callee), ns);
  finding.operation = demangle_text(finding.operation, ns);
  finding.size_expression = demangle_text(finding.size_expression, ns);
  finding.reason = demangle_text(finding.reason, ns);
  if(finding.low_confidence.has_value())
    finding.low_confidence = demangle_text(*finding.low_confidence, ns);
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
