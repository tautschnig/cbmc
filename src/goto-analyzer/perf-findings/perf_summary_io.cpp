/*******************************************************************\

Module: Performance findings: summary files

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: reading and writing summary files.
///
/// A summary file is a JSON object
/// `{"format": "cbmc-perf-summaries", "version": 3, "fields": [...],
/// "addressTakenFields": [...], "mergedTags": [...], "fieldConstants": [...],
/// "functions": [...]}`.
/// `fields` lists the struct members (`[tag, member]` pairs) that the rest
/// of the file refers to by index. Each function has its name, the
/// fingerprint of the code it was computed from, and the facts of
/// function_summaryt; access paths are objects
/// `{"root": k, "steps": [[dereference, field], ...], "text": ...}`, with
/// `"global": name` instead of `"root"` for a path rooted at a global
/// (version 3). Version 3 also has `growthConditions` (conditional
/// growth). Version 4 adds `library`, an object of strings that says what
/// the file describes (perf_summary_headert): `kind` ("full" or
/// "interface"), and the soname, source package and version, build
/// fingerprint, flavour and convergence given by the driver.

#include <util/json.h>
#include <util/message.h>
#include <util/mp_arith.h>
#include <util/namespace.h>
#include <util/std_types.h>
#include <util/symbol.h>

#include <json/json_parser.h>

#include "perf_summary.h"

#include <chrono>
#include <fstream>
#include <iostream>
#include <map>

static const char *const format_name = "cbmc-perf-summaries";
static const int format_version = 4;
/// Version 2 files (no paths rooted at globals) are read as well.
static const int oldest_format_version = 2;

namespace
{
/// The fields of a summary file, by index.
struct field_tablet
{
  std::map<perf_fieldt, std::size_t> index;
  std::vector<perf_fieldt> fields;

  std::size_t operator()(const perf_fieldt &field)
  {
    const auto entry = index.emplace(field, fields.size());
    if(entry.second)
      fields.push_back(field);
    return entry.first->second;
  }
};
} // namespace

static json_numbert json_index(std::size_t i)
{
  return json_numbert{std::to_string(i)};
}

static json_arrayt json_pair(const perf_fieldt &field)
{
  json_arrayt result;
  result.push_back(json_stringt{field.tag});
  result.push_back(json_stringt{field.member});
  return result;
}

static json_arrayt
json_fields(const std::set<perf_fieldt> &fields, field_tablet &table)
{
  json_arrayt result;
  for(const auto &field : fields)
    result.push_back(json_index(table(field)));
  return result;
}

static json_arrayt
json_steps(const std::vector<perf_path_stept> &steps, field_tablet &table)
{
  json_arrayt result;
  for(const auto &step : steps)
  {
    json_arrayt s;
    s.push_back(jsont::json_boolean(step.dereference));
    s.push_back(json_index(table(step.field)));
    result.push_back(std::move(s));
  }
  return result;
}

static json_objectt json_path(const perf_patht &path, field_tablet &table)
{
  json_objectt result;
  if(path.root == perf_patht::roott::GLOBAL)
  {
    result["global"] = json_stringt{id2string(path.variable)};
    if(path.depth != 0)
      result["depth"] = json_index(path.depth);
  }
  else
    result["root"] = json_index(path.parameter);
  result["steps"] = json_steps(path.steps, table);
  result["text"] = json_stringt{path.to_string()};
  return result;
}

static json_arrayt json_indices(const std::set<std::size_t> &indices)
{
  json_arrayt result;
  for(const auto i : indices)
    result.push_back(json_index(i));
  return result;
}

static const char *kind_name(perf_accumulationt kind)
{
  switch(kind)
  {
  case perf_accumulationt::STRING_APPEND:
    return "stringAppend";
  case perf_accumulationt::STRING_CONCAT_NEW:
    return "stringConcatNew";
  case perf_accumulationt::LIST_APPEND:
    return "listAppend";
  case perf_accumulationt::REALLOC:
    return "realloc";
  }
  UNREACHABLE;
}

static json_objectt
json_effects(const perf_effectst &effects, field_tablet &table)
{
  json_objectt result;
  result["io"] = jsont::json_boolean(effects.io);
  result["allocates"] = jsont::json_boolean(effects.allocates);
  result["unknown"] = jsont::json_boolean(effects.unknown);
  result["untypedWritesAnywhere"] =
    jsont::json_boolean(effects.untyped_writes_anywhere);
  result["writesArguments"] = json_indices(effects.written_arguments);
  if(effects.written_arguments_from.has_value())
    result["writesArgumentsFrom"] = json_index(*effects.written_arguments_from);
  result["writesFields"] = json_fields(effects.written_fields, table);
  json_arrayt globals;
  for(const auto &global : effects.written_globals)
    globals.push_back(json_stringt{global});
  result["writesGlobals"] = std::move(globals);
  return result;
}

static json_objectt
json_traversal(const perf_traversalt &traversal, field_tablet &table)
{
  json_objectt result;
  result["comparison"] = jsont::json_boolean(traversal.comparison);
  result["list"] = jsont::json_boolean(traversal.list);
  json_arrayt arguments;
  for(const auto &argument : traversal.arguments)
  {
    json_objectt a;
    a["argument"] = json_index(argument.pointer);
    if(argument.length.has_value())
      a["length"] = json_index(*argument.length);
    a["list"] = jsont::json_boolean(argument.list);
    a["steps"] = json_steps(argument.path, table);
    if(!argument.link.tag.empty())
      a["link"] = json_index(table(argument.link));
    a["readsFields"] = json_fields(argument.read_fields, table);
    a["readsUntyped"] = jsont::json_boolean(argument.reads_untyped);
    arguments.push_back(std::move(a));
  }
  result["arguments"] = std::move(arguments);
  return result;
}

/// \return \p summary as JSON, with fields as indices into \p table
static json_objectt json_address_space_op(const perf_aspace_opt &op)
{
  json_objectt result;
  result["kind"] = json_stringt{as_string(op.kind)};
  result["primitive"] = json_stringt{op.primitive};
  json_arrayt chain;
  for(const auto &step : op.chain)
  {
    json_objectt s;
    s["function"] = json_stringt{step.function};
    s["callee"] = json_stringt{step.callee};
    s["location"] = json_stringt{step.location};
    s["throughPointer"] = jsont::json_boolean(step.through_pointer);
    chain.push_back(std::move(s));
  }
  result["chain"] = std::move(chain);
  if(op.size_parameter.has_value())
    result["sizeParameter"] = json_index(*op.size_parameter);
  if(op.lower.has_value())
    result["lower"] = json_stringt{integer2string(*op.lower)};
  if(op.upper.has_value())
    result["upper"] = json_stringt{integer2string(*op.upper)};
  result["sizeText"] = json_stringt{op.size_text};
  json_arrayt guards;
  for(const auto &g : op.guards)
    guards.push_back(json_stringt{g});
  result["guards"] = std::move(guards);
  result["fileBacked"] = jsont::json_boolean(op.file_backed);
  json_arrayt notes;
  for(const auto &n : op.notes)
    notes.push_back(json_stringt{n});
  result["notes"] = std::move(notes);
  return result;
}

/// \return the X1 operation \p op as JSON
/// \return the memory facts \p ops as JSON: compact arrays of strings,
///   `[parameter, kind, key, root, where]` per fate, `[key, root, how,
///   where, flags]` per container effect (flags `capped`, `evicts`,
///   `element-<member>` for insertions of embedded list elements and
///   `guard-<guard>` for removals) and `[key, root]` per returned load
///   (`loads`)
static json_objectt json_memory_ops(const perf_memory_summaryt &ops)
{
  json_objectt result;
  const auto index = [](const std::optional<std::size_t> &i)
  { return i.has_value() ? std::to_string(*i) : std::string{}; };
  json_arrayt fates;
  for(const auto &entry : ops.parameter_fates)
  {
    for(const auto &f : entry.second)
    {
      json_arrayt x;
      x.push_back(json_stringt{std::to_string(entry.first)});
      x.push_back(json_stringt{as_string(f.kind)});
      x.push_back(json_stringt{f.key});
      x.push_back(json_stringt{index(f.root)});
      x.push_back(json_stringt{f.where});
      fates.push_back(std::move(x));
    }
  }
  if(!fates.empty())
    result["fates"] = std::move(fates);
  const auto effects = [&index](const std::set<perf_container_effectt> &set)
  {
    json_arrayt a;
    for(const auto &e : set)
    {
      std::string flags;
      if(e.capped)
        flags = "capped";
      if(e.evicts)
        flags += flags.empty() ? "evicts" : ",evicts";
      if(!e.guard.empty())
        flags += (flags.empty() ? "guard-" : ",guard-") + e.guard;
      if(!e.element.empty())
        flags += (flags.empty() ? "element-" : ",element-") + e.element;
      json_arrayt x;
      x.push_back(json_stringt{e.key});
      x.push_back(json_stringt{index(e.root)});
      x.push_back(json_stringt{e.how});
      x.push_back(json_stringt{e.where});
      x.push_back(json_stringt{flags});
      a.push_back(std::move(x));
    }
    return a;
  };
  if(!ops.inserts.empty())
    result["inserts"] = effects(ops.inserts);
  if(!ops.removes.empty())
    result["removes"] = effects(ops.removes);
  if(!ops.fresh_sites.empty())
  {
    json_arrayt a;
    for(const auto &f : ops.fresh_sites)
      a.push_back(json_stringt{f});
    result["freshSites"] = std::move(a);
    if(!ops.fresh_tag.empty())
      result["freshTag"] = json_stringt{ops.fresh_tag};
    if(!ops.fresh_size.empty())
      result["freshSize"] = json_stringt{ops.fresh_size};
  }
  if(!ops.fresh_out.empty())
  {
    json_arrayt a;
    for(const auto p : ops.fresh_out)
      a.push_back(json_index(p));
    result["freshOut"] = std::move(a);
  }
  if(!ops.returned_loads.empty())
  {
    json_arrayt a;
    for(const auto &l : ops.returned_loads)
    {
      json_arrayt x;
      x.push_back(json_stringt{l.first});
      x.push_back(json_stringt{std::to_string(l.second)});
      a.push_back(std::move(x));
    }
    result["loads"] = std::move(a);
  }
  return result;
}

static json_objectt json_library_op(const perf_x1_opt &op)
{
  json_objectt result;
  result["family"] = json_stringt{as_string(op.family)};
  result["tier"] = json_stringt{as_string(op.tier)};
  result["primitive"] = json_stringt{op.primitive};
  json_arrayt chain;
  for(const auto &step : op.chain)
  {
    json_objectt s;
    s["function"] = json_stringt{step.function};
    s["callee"] = json_stringt{step.callee};
    s["location"] = json_stringt{step.location};
    s["throughPointer"] = jsont::json_boolean(step.through_pointer);
    chain.push_back(std::move(s));
  }
  result["chain"] = std::move(chain);
  json_objectt key;
  json_arrayt parameters;
  for(const auto p : op.key.parameters)
    parameters.push_back(json_index(p));
  key["parameters"] = std::move(parameters);
  json_arrayt globals;
  for(const auto &g : op.key.globals)
    globals.push_back(json_stringt{g});
  key["globals"] = std::move(globals);
  json_arrayt literals;
  for(const auto &l : op.key.literals)
    literals.push_back(json_stringt{l});
  key["literals"] = std::move(literals);
  key["input"] = jsont::json_boolean(op.key.input);
  key["unknown"] = jsont::json_boolean(op.key.unknown);
  key["restore"] = jsont::json_boolean(op.key.restore);
  key["text"] = json_stringt{op.key.text};
  result["key"] = std::move(key);
  json_arrayt notes;
  for(const auto &n : op.notes)
    notes.push_back(json_stringt{n});
  result["notes"] = std::move(notes);
  return result;
}

static json_objectt
to_json(const function_summaryt &summary, field_tablet &table)
{
  const auto &returns_last = summary.returns_last;
  const auto &accumulator = summary.accumulator;
  json_objectt result;
  result["fingerprint"] = json_stringt{summary.fingerprint};
  result["file"] = json_stringt{summary.file};
  result["effects"] = json_effects(summary.effects, table);
  result["traversal"] = json_traversal(summary.traversal, table);
  if(summary.returns_argument.has_value())
    result["returnsArgument"] = json_index(*summary.returns_argument);
  result["returnsFresh"] = jsont::json_boolean(summary.returns_fresh);
  if(returns_last.has_value())
  {
    json_objectt last;
    last["start"] = json_path(returns_last->first, table);
    last["link"] = json_index(table(returns_last->second));
    result["returnsLast"] = std::move(last);
  }
  if(accumulator.has_value())
  {
    json_objectt a;
    a["kind"] = json_stringt{kind_name(accumulator->kind)};
    a["target"] = json_index(accumulator->target);
    json_arrayt sizes;
    for(const auto i : accumulator->size_arguments)
      sizes.push_back(json_index(i));
    a["sizeArguments"] = std::move(sizes);
    a["inPlace"] = jsont::json_boolean(accumulator->in_place);
    result["accumulator"] = std::move(a);
  }
  json_arrayt facts;
  for(const auto &fact : summary.accumulations)
  {
    json_objectt a;
    a["kind"] = json_stringt{kind_name(fact.kind)};
    a["object"] = json_path(fact.object, table);
    if(!fact.link.tag.empty())
      a["link"] = json_index(table(fact.link));
    if(fact.counter.has_value())
      a["counter"] = json_path(*fact.counter, table);
    a["increment"] = json_stringt{fact.increment};
    a["via"] = json_stringt{fact.via};
    facts.push_back(std::move(a));
  }
  result["accumulations"] = std::move(facts);
  json_objectt c;
  c["class"] = json_stringt{as_string(summary.cost.cost_class)};
  json_arrayt paths;
  for(const auto &path : summary.cost.paths)
    paths.push_back(json_path(path, table));
  c["paths"] = std::move(paths);
  c["parameters"] = json_indices(summary.cost.parameters);
  result["cost"] = std::move(c);
  json_arrayt grown;
  for(const auto &entry : summary.grown_fields)
  {
    json_objectt g;
    g["path"] = json_path(entry.first, table);
    g["by"] = json_stringt{entry.second};
    grown.push_back(std::move(g));
  }
  result["grownFields"] = std::move(grown);
  for(const auto &pair :
      {std::make_pair("resetFields", &summary.reset_fields),
       std::make_pair("shrunkFields", &summary.shrunk_fields),
       std::make_pair("truncatedFields", &summary.truncated_fields),
       std::make_pair("netGrownFields", &summary.net_grown_fields),
       std::make_pair("emptiedFields", &summary.emptied_fields),
       std::make_pair("consumedPaths", &summary.consumed_paths),
       std::make_pair("scaledFields", &summary.scaled_fields),
       std::make_pair("boundedFields", &summary.bounded_fields),
       std::make_pair("grownLists", &summary.grown_lists),
       std::make_pair("resetLists", &summary.reset_lists)})
  {
    json_arrayt paths;
    for(const auto &path : *pair.second)
      paths.push_back(json_path(path, table));
    result[pair.first] = std::move(paths);
  }
  json_arrayt steps;
  for(const auto &entry : summary.steps)
  {
    json_objectt step;
    step["path"] = json_path(entry.first, table);
    step["by"] = json_stringt{entry.second};
    steps.push_back(std::move(step));
  }
  result["steps"] = std::move(steps);
  json_arrayt removals;
  for(const auto &entry : summary.removals)
  {
    json_objectt removal;
    removal["path"] = json_path(entry.first, table);
    removal["kind"] =
      json_numbert{std::to_string(static_cast<std::size_t>(entry.second.kind))};
    if(entry.second.position.has_value())
    {
      removal["position"] =
        json_numbert{std::to_string(*entry.second.position)};
    }
    removal["operation"] = json_stringt{entry.second.operation};
    removal["where"] = json_stringt{entry.second.where};
    removals.push_back(std::move(removal));
  }
  if(!removals.empty())
    result["removals"] = std::move(removals);
  json_arrayt buckets;
  for(const auto &entry : summary.buckets)
  {
    json_objectt bucket;
    bucket["path"] = json_path(entry.first, table);
    bucket["array"] = json_path(entry.second.array, table);
    bucket["fixed"] = jsont::json_boolean(entry.second.fixed);
    buckets.push_back(std::move(bucket));
  }
  result["buckets"] = std::move(buckets);
  json_arrayt tails;
  for(const auto &walk : summary.tail_walks)
  {
    json_objectt tail;
    tail["collection"] = json_path(walk.first.first, table);
    tail["cursor"] = json_path(walk.first.second, table);
    tail["origin"] = json_stringt{walk.second};
    tails.push_back(std::move(tail));
  }
  result["tailWalks"] = std::move(tails);
  if(summary.returns_load.has_value())
    result["returnsLoad"] = json_path(*summary.returns_load, table);
  result["ownWritesFields"] = json_fields(summary.own_written_fields, table);
  json_arrayt caps;
  for(const auto &entry : summary.caps)
  {
    for(const auto &cap : entry.second)
    {
      json_objectt c;
      c["path"] = json_path(entry.first, table);
      c["counter"] = json_path(cap.counter, table);
      if(cap.value.has_value())
        c["value"] = json_stringt{integer2string(*cap.value)};
      if(cap.field.has_value())
        c["field"] = json_index(table(*cap.field));
      if(cap.index.has_value())
        c["index"] = json_stringt{integer2string(*cap.index)};
      c["text"] = json_stringt{cap.text};
      c["function"] = json_stringt{cap.function};
      caps.push_back(std::move(c));
    }
  }
  result["caps"] = std::move(caps);
  json_arrayt bounded;
  for(const auto &entry : summary.bounded_values)
  {
    json_objectt b;
    b["path"] = json_path(entry.first, table);
    b["value"] = json_stringt{integer2string(entry.second)};
    bounded.push_back(std::move(b));
  }
  result["boundedValues"] = std::move(bounded);
  json_arrayt flags;
  for(const auto &entry : summary.flag_growth)
  {
    json_objectt f;
    f["path"] = json_path(entry.first, table);
    if(entry.second.parameter.has_value())
      f["parameter"] = json_index(*entry.second.parameter);
    f["mask"] = json_stringt{integer2string(entry.second.mask)};
    flags.push_back(std::move(f));
  }
  result["flagGrowth"] = std::move(flags);
  json_arrayt empty;
  for(const auto &path : summary.empty_growth)
    empty.push_back(json_path(path, table));
  result["emptyGrowth"] = std::move(empty);
  json_arrayt conditions;
  for(const auto &entry : summary.growth_conditions)
  {
    json_objectt c;
    c["path"] = json_path(entry.first, table);
    c["kind"] = json_stringt{as_string(entry.second.kind)};
    if(entry.second.kind == perf_growth_conditiont::kindt::NEW_KEY)
    {
      json_arrayt key;
      for(const auto parameter : entry.second.key_parameters)
        key.push_back(json_index(parameter));
      c["key"] = std::move(key);
      c["keyOther"] = jsont::json_boolean(entry.second.key_other);
      c["alsoGuarded"] = jsont::json_boolean(entry.second.also_guarded);
    }
    if(!entry.second.text.empty())
      c["text"] = json_stringt{entry.second.text};
    conditions.push_back(std::move(c));
  }
  result["growthConditions"] = std::move(conditions);
  result["switchedFields"] = json_fields(summary.switched_fields, table);
  json_arrayt cached;
  for(const auto &fact : summary.cached_appends)
  {
    json_objectt c;
    c["target"] = json_path(fact.target, table);
    c["cache"] = json_fields(fact.cache, table);
    if(fact.invalid.has_value())
    {
      c["invalid"] = json_stringt{integer2string(*fact.invalid)};
      c["invalidField"] = json_index(table(fact.invalid_field));
    }
    c["function"] = json_stringt{fact.function};
    c["slow"] = json_stringt{fact.slow};
    cached.push_back(std::move(c));
  }
  result["cachedAppends"] = std::move(cached);
  if(summary.returns_scaled.has_value())
    result["returnsScaled"] = json_index(*summary.returns_scaled);
  if(!summary.address_space_ops.empty())
  {
    json_arrayt ops;
    for(const auto &op : summary.address_space_ops)
      ops.push_back(json_address_space_op(op));
    result["addressSpaceOps"] = std::move(ops);
  }
  if(!summary.library_ops.empty())
  {
    json_arrayt ops;
    for(const auto &op : summary.library_ops)
      ops.push_back(json_library_op(op));
    result["libraryOps"] = std::move(ops);
  }
  if(!summary.memory_ops.empty())
    result["memoryOps"] = json_memory_ops(summary.memory_ops);
  return result;
}

namespace
{
/// Thrown when a summary file is malformed.
struct malformedt
{
};

const jsont &member(const jsont &json, const std::string &key)
{
  if(!json.is_object())
    throw malformedt{};
  return to_json_object(json)[key];
}

std::size_t index_of(const jsont &json)
{
  if(!json.is_number())
    throw malformedt{};
  return std::stoul(json.value);
}

bool boolean_of(const jsont &json)
{
  if(json.is_true())
    return true;
  if(json.is_false() || json.is_null())
    return false;
  throw malformedt{};
}

const json_arrayt &array_of(const jsont &json)
{
  if(!json.is_array())
    throw malformedt{};
  return to_json_array(json);
}

/// \return the elements of \p json, an array, or none if it is absent
///   (summary files written before the member was introduced)
const json_arrayt &optional_array_of(const jsont &json)
{
  static const json_arrayt empty;
  if(json.is_null())
    return empty;
  return array_of(json);
}

std::optional<std::size_t> optional_index(const jsont &json)
{
  if(json.is_null())
    return {};
  return index_of(json);
}

perf_fieldt pair_of(const jsont &json)
{
  const json_arrayt &a = array_of(json);
  if(
    a.size() != 2 || !a.begin()->is_string() ||
    !std::next(a.begin())->is_string())
  {
    throw malformedt{};
  }
  return perf_fieldt{a.begin()->value, std::next(a.begin())->value};
}

/// The fields of the file being read.
const std::vector<perf_fieldt> *fields_read = nullptr;

perf_fieldt field_of(const jsont &json)
{
  const std::size_t i = index_of(json);
  if(fields_read == nullptr || i >= fields_read->size())
    throw malformedt{};
  return (*fields_read)[i];
}

std::set<perf_fieldt> fields_of(const jsont &json)
{
  std::set<perf_fieldt> result;
  for(const auto &f : array_of(json))
    result.insert(field_of(f));
  return result;
}

std::set<std::size_t> indices_of(const jsont &json)
{
  std::set<std::size_t> result;
  for(const auto &i : array_of(json))
    result.insert(index_of(i));
  return result;
}

std::vector<perf_path_stept> steps_of(const jsont &json)
{
  std::vector<perf_path_stept> result;
  for(const auto &s : array_of(json))
  {
    const json_arrayt &a = array_of(s);
    if(a.size() != 2)
      throw malformedt{};
    perf_path_stept step;
    step.dereference = boolean_of(*a.begin());
    step.field = field_of(*std::next(a.begin()));
    result.push_back(step);
  }
  return result;
}

perf_patht path_of(const jsont &json)
{
  perf_patht result;
  const jsont &global = member(json, "global");
  if(global.is_string())
  {
    result.root = perf_patht::roott::GLOBAL;
    result.variable = global.value;
    const jsont &depth = member(json, "depth");
    if(!depth.is_null())
      result.depth = index_of(depth);
  }
  else
    result.parameter = index_of(member(json, "root"));
  result.steps = steps_of(member(json, "steps"));
  return result;
}

perf_accumulationt kind_of(const jsont &json)
{
  for(const auto kind :
      {perf_accumulationt::STRING_APPEND,
       perf_accumulationt::STRING_CONCAT_NEW,
       perf_accumulationt::LIST_APPEND,
       perf_accumulationt::REALLOC})
  {
    if(json.value == kind_name(kind))
      return kind;
  }
  throw malformedt{};
}

perf_effectst effects_of(const jsont &json)
{
  perf_effectst result;
  result.io = boolean_of(member(json, "io"));
  result.allocates = boolean_of(member(json, "allocates"));
  result.unknown = boolean_of(member(json, "unknown"));
  result.untyped_writes_anywhere =
    boolean_of(member(json, "untypedWritesAnywhere"));
  result.written_arguments = indices_of(member(json, "writesArguments"));
  result.written_arguments_from =
    optional_index(member(json, "writesArgumentsFrom"));
  result.written_fields = fields_of(member(json, "writesFields"));
  for(const auto &g : array_of(member(json, "writesGlobals")))
    result.written_globals.insert(g.value);
  return result;
}

perf_traversalt traversal_of(const jsont &json)
{
  perf_traversalt result;
  result.comparison = boolean_of(member(json, "comparison"));
  result.list = boolean_of(member(json, "list"));
  for(const auto &a : array_of(member(json, "arguments")))
  {
    perf_traversed_argumentt argument{index_of(member(a, "argument"))};
    argument.length = optional_index(member(a, "length"));
    argument.list = boolean_of(member(a, "list"));
    argument.path = steps_of(member(a, "steps"));
    if(!member(a, "link").is_null())
      argument.link = field_of(member(a, "link"));
    argument.read_fields = fields_of(member(a, "readsFields"));
    argument.reads_untyped = boolean_of(member(a, "readsUntyped"));
    result.arguments.push_back(argument);
  }
  return result;
}
} // namespace

/// \return the summary in \p json, or an empty optional if \p json is
///   malformed
static perf_aspace_opt address_space_op_of(const jsont &json)
{
  perf_aspace_opt op;
  const auto kind = perf_aspace_kind_of(member(json, "kind").value);
  if(!kind.has_value())
    throw malformedt{};
  op.kind = *kind;
  op.primitive = member(json, "primitive").value;
  for(const auto &s : array_of(member(json, "chain")))
  {
    perf_aspace_stept step;
    step.function = member(s, "function").value;
    step.callee = member(s, "callee").value;
    step.location = member(s, "location").value;
    step.through_pointer = boolean_of(member(s, "throughPointer"));
    op.chain.push_back(std::move(step));
  }
  op.size_parameter = optional_index(member(json, "sizeParameter"));
  const jsont &lower = member(json, "lower");
  if(!lower.is_null())
    op.lower = string2integer(lower.value);
  const jsont &upper = member(json, "upper");
  if(!upper.is_null())
    op.upper = string2integer(upper.value);
  op.size_text = member(json, "sizeText").value;
  for(const auto &g : array_of(member(json, "guards")))
    op.guards.push_back(g.value);
  op.file_backed = boolean_of(member(json, "fileBacked"));
  for(const auto &n : array_of(member(json, "notes")))
    op.notes.push_back(n.value);
  return op;
}

/// \return the X1 operation in \p json
static perf_x1_opt library_op_of(const jsont &json)
{
  perf_x1_opt op;
  const auto family = perf_x1_family_of(member(json, "family").value);
  if(!family.has_value())
    throw malformedt{};
  op.family = *family;
  const std::string &tier = member(json, "tier").value;
  op.tier = tier == "A"   ? perf_x1_tiert::A
            : tier == "C" ? perf_x1_tiert::C
                          : perf_x1_tiert::B;
  op.primitive = member(json, "primitive").value;
  for(const auto &s : array_of(member(json, "chain")))
  {
    perf_aspace_stept step;
    step.function = member(s, "function").value;
    step.callee = member(s, "callee").value;
    step.location = member(s, "location").value;
    step.through_pointer = boolean_of(member(s, "throughPointer"));
    op.chain.push_back(std::move(step));
  }
  const jsont &key = member(json, "key");
  for(const auto &p : array_of(member(key, "parameters")))
  {
    const auto index = optional_index(p);
    if(!index.has_value())
      throw malformedt{};
    op.key.parameters.insert(*index);
  }
  for(const auto &g : array_of(member(key, "globals")))
    op.key.globals.insert(g.value);
  for(const auto &l : array_of(member(key, "literals")))
    op.key.literals.insert(l.value);
  op.key.input = boolean_of(member(key, "input"));
  op.key.unknown = boolean_of(member(key, "unknown"));
  op.key.restore = boolean_of(member(key, "restore"));
  op.key.text = member(key, "text").value;
  for(const auto &n : array_of(member(json, "notes")))
    op.notes.push_back(n.value);
  return op;
}

/// \return the memory facts in \p json (a `memoryOps` member, written by
///   json_memory_ops)
static perf_memory_summaryt memory_ops_of(const jsont &json)
{
  perf_memory_summaryt ops;
  if(json.is_null())
    return ops;
  const auto strings = [](const jsont &x, std::size_t n)
  {
    if(!x.is_array() || to_json_array(x).size() != n)
      throw malformedt{};
    std::vector<std::string> v;
    for(const auto &e : to_json_array(x))
    {
      if(!e.is_string())
        throw malformedt{};
      v.push_back(e.value);
    }
    return v;
  };
  const auto index = [](const std::string &text) -> std::optional<std::size_t>
  {
    if(text.empty())
      return {};
    if(text.find_first_not_of("0123456789") != std::string::npos)
      throw malformedt{};
    return std::stoul(text);
  };
  for(const auto &x : optional_array_of(member(json, "fates")))
  {
    const auto v = strings(x, 5);
    const auto parameter = index(v[0]);
    if(!parameter.has_value())
      throw malformedt{};
    perf_memory_fatet f;
    if(v[1] == "free")
      f.kind = perf_memory_fatet::kindt::FREE;
    else if(v[1] == "store")
      f.kind = perf_memory_fatet::kindt::STORE;
    else if(v[1] == "insert")
      f.kind = perf_memory_fatet::kindt::INSERT;
    else if(v[1] == "return")
      f.kind = perf_memory_fatet::kindt::RETURN;
    else if(v[1] == "escape")
      f.kind = perf_memory_fatet::kindt::ESCAPE;
    else
      throw malformedt{};
    f.key = v[2];
    f.root = index(v[3]);
    f.where = v[4];
    ops.parameter_fates[*parameter].insert(f);
  }
  const auto effects = [&](const jsont &list)
  {
    std::set<perf_container_effectt> set;
    for(const auto &x : optional_array_of(list))
    {
      const auto v = strings(x, 5);
      perf_container_effectt e;
      e.key = v[0];
      e.root = index(v[1]);
      e.how = v[2];
      e.where = v[3];
      e.capped = v[4].find("capped") != std::string::npos;
      e.evicts = v[4].find("evicts") != std::string::npos;
      const auto guard = v[4].find("guard-");
      if(guard != std::string::npos)
      {
        const auto end = v[4].find(',', guard);
        e.guard = v[4].substr(
          guard + 6, end == std::string::npos ? end : end - guard - 6);
      }
      const auto element = v[4].find("element-");
      if(element != std::string::npos)
      {
        const auto end = v[4].find(',', element);
        e.element = v[4].substr(
          element + 8, end == std::string::npos ? end : end - element - 8);
      }
      set.insert(e);
    }
    return set;
  };
  ops.inserts = effects(member(json, "inserts"));
  ops.removes = effects(member(json, "removes"));
  for(const auto &x : optional_array_of(member(json, "freshSites")))
    ops.fresh_sites.push_back(x.value);
  ops.fresh_tag = member(json, "freshTag").value;
  ops.fresh_size = member(json, "freshSize").value;
  for(const auto &x : optional_array_of(member(json, "freshOut")))
  {
    const auto p = optional_index(x);
    if(!p.has_value())
      throw malformedt{};
    ops.fresh_out.insert(*p);
  }
  for(const auto &x : optional_array_of(member(json, "loads")))
  {
    const auto v = strings(x, 2);
    const auto root = index(v[1]);
    if(!root.has_value())
      throw malformedt{};
    ops.returned_loads.insert({v[0], *root});
  }
  return ops;
}

static std::optional<function_summaryt> from_json(const jsont &json)
{
  try
  {
    function_summaryt result;
    result.fingerprint = member(json, "fingerprint").value;
    result.file = member(json, "file").value;
    result.effects = effects_of(member(json, "effects"));
    result.traversal = traversal_of(member(json, "traversal"));
    result.returns_argument = optional_index(member(json, "returnsArgument"));
    result.returns_fresh = boolean_of(member(json, "returnsFresh"));
    const jsont &last = member(json, "returnsLast");
    if(!last.is_null())
    {
      result.returns_last = std::make_pair(
        path_of(member(last, "start")), field_of(member(last, "link")));
    }
    const jsont &accumulator = member(json, "accumulator");
    if(!accumulator.is_null())
    {
      perf_accumulatort a{
        kind_of(member(accumulator, "kind")),
        index_of(member(accumulator, "target")),
        {}};
      for(const auto &i : array_of(member(accumulator, "sizeArguments")))
        a.size_arguments.push_back(index_of(i));
      a.in_place = boolean_of(member(accumulator, "inPlace"));
      result.accumulator = a;
    }
    for(const auto &a : array_of(member(json, "accumulations")))
    {
      perf_accumulation_factt fact;
      fact.kind = kind_of(member(a, "kind"));
      fact.object = path_of(member(a, "object"));
      if(!member(a, "link").is_null())
        fact.link = field_of(member(a, "link"));
      if(!member(a, "counter").is_null())
        fact.counter = path_of(member(a, "counter"));
      fact.increment = member(a, "increment").value;
      fact.via = member(a, "via").value;
      result.accumulations.push_back(fact);
    }
    const jsont &cost = member(json, "cost");
    const std::string &cost_class = member(cost, "class").value;
    result.cost.cost_class =
      cost_class == "constant" ? perf_costt::classt::CONSTANT
      : cost_class == "linear" ? perf_costt::classt::LINEAR
                               : perf_costt::classt::UNKNOWN;
    for(const auto &p : array_of(member(cost, "paths")))
      result.cost.paths.insert(path_of(p));
    result.cost.parameters = indices_of(member(cost, "parameters"));
    for(const auto &g : array_of(member(json, "grownFields")))
      result.grown_fields[path_of(member(g, "path"))] = member(g, "by").value;
    for(const auto &pair :
        {std::make_pair("resetFields", &result.reset_fields),
         std::make_pair("shrunkFields", &result.shrunk_fields),
         std::make_pair("truncatedFields", &result.truncated_fields),
         std::make_pair("netGrownFields", &result.net_grown_fields),
         std::make_pair("emptiedFields", &result.emptied_fields),
         std::make_pair("consumedPaths", &result.consumed_paths),
         std::make_pair("scaledFields", &result.scaled_fields),
         std::make_pair("boundedFields", &result.bounded_fields),
         std::make_pair("grownLists", &result.grown_lists),
         std::make_pair("resetLists", &result.reset_lists)})
    {
      for(const auto &p : optional_array_of(member(json, pair.first)))
        pair.second->insert(path_of(p));
    }
    for(const auto &step : optional_array_of(member(json, "steps")))
      result.steps[path_of(member(step, "path"))] = member(step, "by").value;
    for(const auto &r : optional_array_of(member(json, "removals")))
    {
      perf_removalt removal;
      const std::size_t kind = index_of(member(r, "kind"));
      if(kind > static_cast<std::size_t>(perf_removal_kindt::INSERT_FRONT))
        throw malformedt{};
      removal.kind = static_cast<perf_removal_kindt>(kind);
      const jsont &position = member(r, "position");
      if(!position.is_null())
        removal.position = index_of(position);
      removal.operation = member(r, "operation").value;
      removal.where = member(r, "where").value;
      result.removals[path_of(member(r, "path"))] = removal;
    }
    for(const auto &bucket : optional_array_of(member(json, "buckets")))
    {
      result.buckets[path_of(member(bucket, "path"))] = perf_buckett{
        path_of(member(bucket, "array")), boolean_of(member(bucket, "fixed"))};
    }
    for(const auto &tail : optional_array_of(member(json, "tailWalks")))
    {
      result.tail_walks.emplace(
        std::make_pair(
          path_of(member(tail, "collection")), path_of(member(tail, "cursor"))),
        member(tail, "origin").value);
    }
    for(const auto &f : optional_array_of(member(json, "ownWritesFields")))
      result.own_written_fields.insert(field_of(f));
    const jsont &load = member(json, "returnsLoad");
    if(!load.is_null())
      result.returns_load = path_of(load);
    for(const auto &c : optional_array_of(member(json, "caps")))
    {
      perf_capt cap;
      cap.counter = path_of(member(c, "counter"));
      const jsont &value = member(c, "value");
      if(!value.is_null())
        cap.value = string2integer(value.value);
      const jsont &field = member(c, "field");
      if(!field.is_null())
        cap.field = field_of(field);
      const jsont &index = member(c, "index");
      if(!index.is_null())
        cap.index = string2integer(index.value);
      cap.text = member(c, "text").value;
      cap.function = member(c, "function").value;
      result.caps[path_of(member(c, "path"))].insert(cap);
    }
    for(const auto &b : optional_array_of(member(json, "boundedValues")))
    {
      result.bounded_values[path_of(member(b, "path"))] =
        string2integer(member(b, "value").value);
    }
    result.returns_scaled = optional_index(member(json, "returnsScaled"));
    for(const auto &e : optional_array_of(member(json, "emptyGrowth")))
      result.empty_growth.insert(path_of(e));
    // Version 3: conditional growth (older files have none: every growth
    // may then happen only on some paths).
    for(const auto &c : optional_array_of(member(json, "growthConditions")))
    {
      perf_growth_conditiont condition;
      const std::string kind = member(c, "kind").value;
      if(kind == "unconditional")
        condition.kind = perf_growth_conditiont::kindt::UNCONDITIONAL;
      else if(kind == "new key")
        condition.kind = perf_growth_conditiont::kindt::NEW_KEY;
      else if(kind != "guarded")
        throw malformedt{};
      for(const auto &k : optional_array_of(member(c, "key")))
        condition.key_parameters.insert(index_of(k));
      condition.key_other = boolean_of(member(c, "keyOther"));
      condition.also_guarded = boolean_of(member(c, "alsoGuarded"));
      condition.text = member(c, "text").value;
      result.growth_conditions[path_of(member(c, "path"))] = condition;
    }
    for(const auto &f : optional_array_of(member(json, "switchedFields")))
      result.switched_fields.insert(field_of(f));
    // Since round 7 (F8); older files have none.
    for(const auto &c : optional_array_of(member(json, "cachedAppends")))
    {
      perf_cached_appendt fact;
      fact.target = path_of(member(c, "target"));
      fact.cache = fields_of(member(c, "cache"));
      const jsont &invalid = member(c, "invalid");
      if(!invalid.is_null())
      {
        fact.invalid = string2integer(invalid.value);
        fact.invalid_field = field_of(member(c, "invalidField"));
      }
      fact.function = member(c, "function").value;
      fact.slow = member(c, "slow").value;
      result.cached_appends.push_back(fact);
    }
    for(const auto &f : optional_array_of(member(json, "flagGrowth")))
    {
      perf_flag_conditiont condition;
      condition.parameter = optional_index(member(f, "parameter"));
      condition.mask = string2integer(member(f, "mask").value);
      result.flag_growth[path_of(member(f, "path"))] = condition;
    }
    for(const auto &o : optional_array_of(member(json, "addressSpaceOps")))
      result.address_space_ops.push_back(address_space_op_of(o));
    for(const auto &o : optional_array_of(member(json, "libraryOps")))
      result.library_ops.push_back(library_op_of(o));
    // Since the memory facts (perf_memory_facts.h); older files have none.
    result.memory_ops = memory_ops_of(member(json, "memoryOps"));
    result.source = perf_summary_sourcet::FILE;
    return result;
  }
  catch(const malformedt &)
  {
    return {};
  }
}

bool perf_summary_databaset::load(const std::string &file, messaget &log)
{
  const auto start = std::chrono::steady_clock::now();
  const auto elapsed = [this, &start]()
  {
    seconds +=
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
        .count();
  };
  ++files;
  {
    std::ifstream in{file, std::ios::binary | std::ios::ate};
    if(in)
      bytes += static_cast<std::size_t>(in.tellg());
  }
  jsont json;
  if(parse_json(file, log.get_message_handler(), json))
  {
    log.error() << "failed to read summary file '" << file << "'"
                << messaget::eom;
    elapsed();
    return false;
  }
  try
  {
    if(member(json, "format").value != format_name)
      throw malformedt{};
    const std::size_t version = index_of(member(json, "version"));
    if(version < oldest_format_version || version > format_version)
      throw malformedt{};
    // Version 4: what the file describes.
    irep_idt origin = file;
    bool alternative = false;
    bool converged = true;
    const jsont &library = member(json, "library");
    if(!library.is_null())
    {
      const jsont &soname = member(library, "soname");
      if(soname.is_string() && !soname.value.empty())
        origin = soname.value;
      alternative = member(library, "flavour").value == "alternative";
      converged = member(library, "converged").value != "false";
    }
    std::vector<perf_fieldt> fields;
    for(const auto &f : array_of(member(json, "fields")))
      fields.push_back(pair_of(f));
    fields_read = &fields;
    type_facts.address_taken.merge(
      fields_of(member(json, "addressTakenFields")));
    for(const auto &pair : array_of(member(json, "mergedTags")))
    {
      const perf_fieldt tags = pair_of(pair);
      type_facts.merge(tags.tag, tags.member);
    }
    for(const auto &f : optional_array_of(member(json, "selfUpdatedFields")))
      type_facts.self_updated.insert(field_of(f));
    for(const auto &c : optional_array_of(member(json, "fieldConstants")))
    {
      const perf_fieldt field = field_of(member(c, "field"));
      const mp_integer index = string2integer(member(c, "index").value);
      for(const auto &v : array_of(member(c, "values")))
        type_facts.add_constant(field, index, string2integer(v.value));
    }
    std::size_t malformed = 0;
    for(const auto &f : array_of(member(json, "functions")))
    {
      auto summary = from_json(f);
      if(!summary.has_value() || !member(f, "name").is_string())
      {
        ++malformed;
        continue;
      }
      cached_appends.insert(
        summary->cached_appends.begin(), summary->cached_appends.end());
      summary->origin = origin;
      summary->alternative = alternative;
      if(!converged)
      {
        // A library of a dependency cycle whose summaries still changed in
        // the last round: what it writes and costs is not known.
        summary->effects.unknown = true;
        summary->cost.cost_class = perf_costt::classt::UNKNOWN;
      }
      summaries.emplace(member(f, "name").value, std::move(*summary));
    }
    fields_read = nullptr;
    if(malformed != 0)
    {
      log.warning() << "summary file '" << file << "': ignoring " << malformed
                    << " malformed summaries" << messaget::eom;
    }
  }
  catch(const malformedt &)
  {
    fields_read = nullptr;
    log.error() << "summary file '" << file << "' is malformed"
                << messaget::eom;
    elapsed();
    return false;
  }
  elapsed();
  return true;
}

const function_summaryt *perf_summary_databaset::find(
  const irep_idt &name,
  const std::string &fingerprint) const
{
  const auto range = summaries.equal_range(name);
  for(auto it = range.first; it != range.second; ++it)
  {
    if(it->second.fingerprint == fingerprint)
      return &it->second;
  }
  return nullptr;
}

/// \return \p fingerprint without the directory of its file: builds of
///   the same code in different directories (libxml2's
///   `../../xmlstring.c:133:35:500128085` and
///   `xmlstring.c:133:35:500128085`) agree
static std::string same_code(const std::string &fingerprint)
{
  const std::size_t colon = fingerprint.find(':');
  const std::size_t slash = fingerprint.rfind('/', colon);
  if(slash == std::string::npos)
    return fingerprint;
  return fingerprint.substr(slash + 1);
}

/// \return the summary that the summaries in [\p begin, \p end) agree on,
///   preferring those not from alternative flavours, or nullptr
template <typename iteratort>
static const function_summaryt *agreed(iteratort begin, iteratort end)
{
  // Copies of the same code (in several libraries) have the same
  // fingerprint; different code of the same name is ambiguous, unless only
  // one of them is from a file that is not an alternative flavour (a debug,
  // test or installer build of the library).
  for(const bool preferred_only : {false, true})
  {
    const function_summaryt *first = nullptr;
    bool agree = true;
    for(auto it = begin; it != end && agree; ++it)
    {
      if(preferred_only && it->second.alternative)
        continue;
      if(first == nullptr)
        first = &it->second;
      else
        agree =
          same_code(it->second.fingerprint) == same_code(first->fingerprint);
    }
    if(agree && first != nullptr)
      return first;
  }
  return nullptr;
}

const function_summaryt *
perf_summary_databaset::find(const irep_idt &name) const
{
  const auto range = summaries.equal_range(name);
  return agreed(range.first, range.second);
}

perf_summary_databaset::lookupt
perf_summary_databaset::lookup(const irep_idt &name) const
{
  const auto range = summaries.equal_range(name);
  if(range.first == range.second)
    return lookupt::ABSENT;
  return agreed(range.first, range.second) != nullptr ? lookupt::FOUND
                                                      : lookupt::AMBIGUOUS;
}

/// \return \p header as the `library` member of a summary file
static json_objectt json_header(const perf_summary_headert &header)
{
  json_objectt result;
  for(const auto &entry : header.values)
    result[entry.first] = json_stringt{entry.second};
  result["kind"] = json_stringt{header.kind};
  return result;
}

/// \return the summary file of \p functions (with fields as indices into
///   \p table) and \p type_facts
static json_objectt json_report(
  json_arrayt functions,
  const perf_type_factst &type_facts,
  const perf_summary_headert &header,
  field_tablet &table)
{
  json_objectt report;
  report["format"] = json_stringt{format_name};
  report["version"] = json_numbert{std::to_string(format_version)};
  report["library"] = json_header(header);
  report["addressTakenFields"] = json_fields(type_facts.address_taken, table);
  json_arrayt merged;
  for(const auto &entry : type_facts.merged())
    merged.push_back(json_pair(perf_fieldt{entry.first, entry.second}));
  report["mergedTags"] = std::move(merged);
  json_arrayt constants;
  for(const auto &field : type_facts.assigned_constants)
  {
    for(const auto &index : field.second)
    {
      json_objectt c;
      c["field"] = json_index(table(field.first));
      c["index"] = json_stringt{integer2string(index.first)};
      json_arrayt values;
      for(const auto &value : index.second)
        values.push_back(json_stringt{integer2string(value)});
      c["values"] = std::move(values);
      constants.push_back(std::move(c));
    }
  }
  report["fieldConstants"] = std::move(constants);
  report["selfUpdatedFields"] = json_fields(type_facts.self_updated, table);
  json_arrayt fields;
  for(const auto &field : table.fields)
    fields.push_back(json_pair(field));
  report["fields"] = std::move(fields);
  report["functions"] = std::move(functions);
  return report;
}

/// Write \p report to \p file (standard output if \p file is "-").
/// \return false if the file cannot be written
static bool write_report(const std::string &file, const json_objectt &report)
{
  if(file == "-")
  {
    std::cout << report << '\n';
    return true;
  }
  std::ofstream out{file};
  if(!out)
    return false;
  out << report << '\n';
  return static_cast<bool>(out);
}

bool perf_write_summaries(
  const std::string &file,
  const summariest &summaries,
  const perf_type_factst &type_facts,
  const perf_summary_headert &header)
{
  field_tablet table;
  json_arrayt functions;
  for(const auto &entry : summaries)
  {
    // Summaries read from other files (or tables, or copied from an
    // alias) are not repeated.
    if(!entry.second.from_model())
      continue;
    json_objectt f = to_json(entry.second, table);
    f["name"] = json_stringt{entry.first};
    functions.push_back(std::move(f));
  }
  return write_report(
    file, json_report(std::move(functions), type_facts, header, table));
}

/// Add the struct and union tags that objects of \p type can reach (through
/// pointers, arrays, members and the parameters of function pointers) to
/// \p tags.
static void reachable_tags(
  const typet &type,
  const namespacet &ns,
  std::set<irep_idt> &tags)
{
  if(type.id() == ID_struct_tag || type.id() == ID_union_tag)
  {
    const irep_idt &tag = to_tag_type(type).get_identifier();
    const symbolt *symbol = nullptr;
    if(!tags.insert(tag).second || ns.lookup(tag, symbol))
      return;
    if(symbol->type.id() == ID_struct || symbol->type.id() == ID_union)
    {
      for(const auto &component :
          to_struct_union_type(symbol->type).components())
      {
        reachable_tags(component.type(), ns, tags);
      }
    }
  }
  else if(type.id() == ID_code)
  {
    const code_typet &code = to_code_type(type);
    reachable_tags(code.return_type(), ns, tags);
    for(const auto &parameter : code.parameters())
      reachable_tags(parameter.type(), ns, tags);
  }
  else if(type.has_subtype())
    reachable_tags(to_type_with_subtype(type).subtype(), ns, tags);
}

bool perf_write_interface_summaries(
  const std::string &file,
  const summariest &summaries,
  const perf_type_factst &type_facts,
  const std::set<irep_idt> &exported,
  const std::set<irep_idt> &objects,
  const std::map<irep_idt, std::set<irep_idt>> &aliases,
  const namespacet &ns,
  perf_summary_headert header,
  perf_interface_statisticst &statistics)
{
  header.kind = "interface";
  field_tablet table;
  json_arrayt functions;
  std::set<irep_idt> tags;
  const auto reach = [&ns, &tags](const irep_idt &name)
  {
    const symbolt *symbol = nullptr;
    if(!ns.lookup(name, symbol))
      reachable_tags(symbol->type, ns, tags);
  };
  for(const auto &name : exported)
  {
    ++statistics.exported;
    // The body may be under another name at the same address (an alias
    // attribute, a versioned implementation).
    irep_idt found;
    if(summaries.count(name) != 0)
      found = name;
    else if(const auto other = aliases.find(name); other != aliases.end())
    {
      for(const auto &alias : other->second)
      {
        if(summaries.count(alias) != 0)
        {
          found = alias;
          break;
        }
      }
    }
    if(found.empty())
      continue;
    ++statistics.written;
    if(found != name)
      ++statistics.aliased;
    reach(found);
    json_objectt f = to_json(summaries.at(found), table);
    f["name"] = json_stringt{name};
    functions.push_back(std::move(f));
  }
  for(const auto &name : objects)
    reach(name);
  // The types that the written summaries refer to.
  for(const auto &field : table.fields)
    tags.insert(field.tag);
  statistics.tags = tags.size();
  return write_report(
    file,
    json_report(
      std::move(functions), type_facts.restricted(tags), header, table));
}
