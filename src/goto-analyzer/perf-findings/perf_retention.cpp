/*******************************************************************\

Module: Performance findings: growth and retention with per-request roots

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: growth and retention with per-request roots (RT)

#include "perf_retention.h"

#include <util/arith_tools.h>
#include <util/json.h>
#include <util/message.h>
#include <util/namespace.h>

#include <goto-programs/goto_model.h>

#include "perf_address_space.h"
#include "perf_findings.h"
#include "perf_memory_facts.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <sstream>
#include <tuple>

namespace
{
/// How a removal from a container bears on its growth per request.
enum class removal_classt
{
  /// At set-up or shutdown, or in a destroy function at the end of the
  /// owner's life: does not bound the growth while the process runs.
  END_OF_LIFE,
  /// Only expired entries are removed (a time or expiry test).
  EXPIRY,
  /// An entry with the same key is replaced.
  REPLACE,
  /// A clearing function that only clients call (exported).
  API,
  /// Removal under a count compared with a limit: an eviction that caps.
  CAPPED,
  /// Removal of elements at request frequency: bounds the container.
  BALANCING
};

std::string as_string(removal_classt c)
{
  switch(c)
  {
  case removal_classt::END_OF_LIFE:
    return "end-of-life";
  case removal_classt::EXPIRY:
    return "expiry";
  case removal_classt::REPLACE:
    return "replace";
  case removal_classt::API:
    return "api";
  case removal_classt::CAPPED:
    return "capped";
  case removal_classt::BALANCING:
    return "balancing";
  }
  UNREACHABLE;
}

/// \return true if insertions or allocations of frequency \p k happen per
///   request or item (not at set-up)
bool repeated(perf_instance_kindt k)
{
  return k == perf_instance_kindt::EVENT_LOOP ||
         k == perf_instance_kindt::PER_REQUEST ||
         k == perf_instance_kindt::CLIENT_LOOP ||
         k == perf_instance_kindt::LOOP || k == perf_instance_kindt::CALLBACK ||
         k == perf_instance_kindt::EXPORTED;
}

/// \return true if \p k is evidence of a request path (an event loop, a
///   per-request root, client loops)
bool request_frequency(perf_instance_kindt k)
{
  return k == perf_instance_kindt::EVENT_LOOP ||
         k == perf_instance_kindt::PER_REQUEST ||
         k == perf_instance_kindt::CLIENT_LOOP;
}

/// \return the score of the frequency \p k: request paths first
double frequency_score(perf_instance_kindt k)
{
  switch(k)
  {
  case perf_instance_kindt::EVENT_LOOP:
  case perf_instance_kindt::PER_REQUEST:
    return 300;
  case perf_instance_kindt::CLIENT_LOOP:
    return 250;
  case perf_instance_kindt::LOOP:
    return 200;
  case perf_instance_kindt::CALLBACK:
    return 100;
  case perf_instance_kindt::EXPORTED:
    return 80;
  case perf_instance_kindt::NONE:
  case perf_instance_kindt::ONE_OFF:
    return 0;
  }
  UNREACHABLE;
}

/// \return the score of \p bytes per insertion or allocation, if known
double bytes_score(const std::optional<mp_integer> &bytes)
{
  if(!bytes.has_value() || *bytes <= 0)
    return 20;
  const double b = std::stod(integer2string(*bytes));
  return std::min(100.0, 10.0 * std::log2(b));
}

/// \return true if the name of \p function says that it replaces an entry
///   with the same key (replace, existing, dedup, update, supersede,
///   overwrite)
bool is_replace_name(const irep_idt &function)
{
  for(const auto &w :
      perf_aspace_name_words(perf_aspace_display_name(function)))
  {
    if(
      w == "replace" || w == "replaces" || w == "existing" || w == "dedup" ||
      w == "duplicate" || w == "update" || w == "supersede" ||
      w == "overwrite" || w == "overlay" || w == "upsert")
    {
      return true;
    }
  }
  return false;
}

/// \return true if \p how removes elements (rather than clearing or
///   destroying the whole container)
bool element_removal(const std::string &how)
{
  return how == "remove" || how == "unlink" || how == "unlink-middle" ||
         how == "pop" || how == "free";
}

/// \return true if the evidence text \p text names a timer registrar (a
///   callback passed to g_timeout_add, evtimer_new, uv_timer_start, ...)
bool timer_callback(const std::string &text)
{
  const auto at = text.find("passed to ");
  if(at == std::string::npos)
    return false;
  const auto end = text.find(')', at);
  const std::string registrar = text.substr(
    at + 10, end == std::string::npos ? std::string::npos : end - at - 10);
  for(const auto &w : perf_aspace_name_words(registrar))
  {
    if(
      w == "timeout" || w == "timer" || w == "evtimer" || w == "time" ||
      w == "alarm" || w == "interval" || w == "periodic" || w == "schedule" ||
      w == "tick" || w == "cron" || w == "idle")
    {
      return true;
    }
  }
  return false;
}

/// \return the class of the removal \p op
removal_classt classify(const perf_container_opt &op)
{
  // how often the removing function runs (a loop in it walks the
  // container, it does not repeat the removal per request)
  const perf_instance_kindt frequency = op.entry;
  if(frequency == perf_instance_kindt::ONE_OFF)
    return removal_classt::END_OF_LIFE;
  if(op.guard == perf_removal_guardt::EXPIRY)
    return removal_classt::EXPIRY;
  if(op.guard == perf_removal_guardt::COUNT)
    return removal_classt::CAPPED;
  if(is_replace_name(op.function))
    return removal_classt::REPLACE;
  const bool element = element_removal(op.how);
  if(frequency == perf_instance_kindt::EXPORTED)
    return op.paired && !element ? removal_classt::END_OF_LIFE
                                 : removal_classt::API;
  if(frequency == perf_instance_kindt::NONE)
  {
    // a close or destroy function whose callers are not known: removing
    // elements there is how connections and sessions end; destroying the
    // container is its end of life
    return op.paired && element ? removal_classt::BALANCING
                                : removal_classt::END_OF_LIFE;
  }
  if(frequency == perf_instance_kindt::CALLBACK)
  {
    // a timer that expires or clears entries bounds the container, and so
    // does an element's destructor (a callback named for freeing or closing
    // that removes the element, as the value destroy function of a hash
    // table: it runs as often as elements end, as a close or destroy
    // function whose callers are not known); other callbacks (dispatch
    // tables of an API, iteration callbacks) run when the program or its
    // clients ask
    if(timer_callback(op.entry_evidence) || (op.paired && element))
      return removal_classt::BALANCING;
    return op.paired ? removal_classt::END_OF_LIFE : removal_classt::API;
  }
  return removal_classt::BALANCING;
}

/// \return true if \p style is a keyed table
bool keyed_style(const std::string &style)
{
  return style == "glib-hash" || style == "glib-tree" || style == "apr-hash" ||
         style == "apr-table" || style == "tsearch" || style == "hsearch" ||
         style == "openssl-lhash" || style == "avl" || style == "hash";
}

/// \return true if \p registrar registers httpd hooks that run once per
///   connection, not per request (also the protocol hooks: mod_http2's
///   protocol_switch runs once per connection that switches)
bool connection_hook(const std::string &registrar)
{
  return registrar == "ap_hook_create_connection" ||
         registrar == "ap_hook_pre_connection" ||
         registrar == "ap_hook_process_connection" ||
         registrar == "ap_hook_pre_close_connection" ||
         registrar == "ap_hook_pre_read_request" ||
         registrar == "ap_hook_protocol_switch" ||
         registrar == "ap_hook_protocol_propose" ||
         registrar == "ap_hook_protocol_get";
}

/// \return true if the name of \p function says that it works on a request
///   (a request, a handler, a filter, a response, a stream, a query)
bool request_level(const irep_idt &function)
{
  for(const auto &w :
      perf_aspace_name_words(perf_aspace_display_name(function)))
  {
    if(
      w == "request" || w == "req" || w == "handler" || w == "filter" ||
      w == "response" || w == "reply" || w == "body" || w == "header" ||
      w == "headers" || w == "transaction" || w == "txn" || w == "stream" ||
      w == "query" || w == "message" || w == "msg")
    {
      return true;
    }
  }
  return false;
}

/// \return true if the name \p name says that the function removes,
///   rebalances, relinks (`__rb_change_child`) or frees (an insertion seen
///   there relinks nodes)
bool removal_function_name(const std::string &name)
{
  for(const auto &w : perf_aspace_name_words(name))
  {
    if(
      w == "remove" || w == "rm" || w == "del" || w == "delete" ||
      w == "rotate" || w == "rebalance" || w == "unlink" || w == "pop" ||
      w == "free" || w == "destroy" || w == "clear" || w == "flush" ||
      w == "erase" || w == "take" || w == "steal" || w == "dequeue" ||
      w == "prune" || w == "purge" || w == "evict" || w == "expire" ||
      w == "cleanup" || w == "reap" || w == "deinit" || w == "fini" ||
      w == "change" || w == "swap" || w == "transplant" || w == "relink")
    {
      return true;
    }
  }
  return false;
}

/// \return true if the insertion \p op happens in a function that removes
///   (its own name, the callee through which it is seen, or the innermost
///   function of the origin)
bool in_removal(const perf_container_opt &op)
{
  if(removal_function_name(perf_aspace_display_name(op.function)))
    return true;
  if(op.via.empty())
    return false;
  const auto paren = op.via.find(" (");
  if(removal_function_name(op.via.substr(0, paren)))
    return true;
  if(paren != std::string::npos)
  {
    const std::string origin = op.via.substr(paren + 2);
    if(removal_function_name(origin.substr(0, origin.find(' '))))
      return true;
  }
  return false;
}

/// \return true if the struct named \p tag holds the state of one request
///   (request_rec, ngx_http_request_t, a stream, a transaction)
bool request_object(const std::string &tag)
{
  for(const auto &w : perf_aspace_name_words(tag))
  {
    if(
      w == "request" || w == "req" || w == "stream" || w == "transaction" ||
      w == "txn" || w == "subrequest")
    {
      return true;
    }
  }
  return false;
}

/// The kind of model.
enum class programt
{
  DAEMON,
  LIBRARY,
  TOOL
};

std::string as_string(programt p)
{
  switch(p)
  {
  case programt::DAEMON:
    return "daemon";
  case programt::LIBRARY:
    return "library";
  case programt::TOOL:
    return "tool";
  }
  UNREACHABLE;
}

double program_score(programt p)
{
  switch(p)
  {
  case programt::DAEMON:
    return 100;
  case programt::LIBRARY:
    return 60;
  case programt::TOOL:
    return 0;
  }
  UNREACHABLE;
}

/// \return \p n bytes as text
std::string bytes_text(const mp_integer &n)
{
  return integer2string(n) + " bytes";
}

/// The evidence of \p op that RT weighs highest (request paths before
/// loops), and its text.
std::pair<perf_instance_kindt, std::string>
best_evidence(const perf_container_opt &op)
{
  std::pair<perf_instance_kindt, std::string> best{op.frequency, op.evidence};
  for(const auto &e : op.evidence_list)
  {
    if(frequency_score(e.kind) > frequency_score(best.first))
      best = {e.kind, e.text};
  }
  return best;
}

class retention_detectort
{
public:
  retention_detectort(
    const perf_memory_factst &facts,
    std::vector<perf_findingt> &findings,
    std::vector<perf_findingt> &dropped)
    : facts{facts}, findings{findings}, dropped{dropped}
  {
    program = facts.long_running() ? programt::DAEMON
              : facts.program()    ? programt::TOOL
                                   : programt::LIBRARY;
  }

  void containers();
  void pools();
  void allocators();
  void capacities();

  std::size_t counts[4] = {0, 0, 0, 0};

private:
  const perf_memory_factst &facts;
  std::vector<perf_findingt> &findings;
  std::vector<perf_findingt> &dropped;
  programt program = programt::TOOL;

  perf_findingt record(
    const std::string &pattern,
    const irep_idt &function,
    const source_locationt &site,
    const std::string &operation) const
  {
    perf_findingt f;
    f.finding_class = "RT";
    f.pattern = pattern;
    f.function = perf_aspace_display_name(function);
    f.site_location = site;
    if(const auto l = facts.function_location(function))
      f.loop_location = *l;
    else
      f.loop_location = site;
    f.operation = operation;
    return f;
  }

  void drop(perf_findingt f, const std::string &reason)
  {
    f.reason = reason;
    dropped.push_back(std::move(f));
  }

  /// The size gate of a finding of frequency \p k.
  perf_size_gatet gate(perf_instance_kindt k, bool partial) const
  {
    perf_size_gatet g;
    g.saving = "O(requests) -> O(live requests)";
    g.trip_count = "the requests or events of the process (n)";
    g.work = "the bytes retained per request (m)";
    if(program == programt::TOOL)
    {
      g.category = perf_size_categoryt::SMALL;
      g.reason =
        "the program has no event loop or request roots: what it keeps "
        "lives as long as one run (a question of peak memory, M1)";
    }
    else if(request_frequency(k))
    {
      g.category = perf_size_categoryt::LARGE;
      if(partial)
        g.reason = "some entries are removed (see the removal notes)";
    }
    else
    {
      g.category = perf_size_categoryt::UNKNOWN;
      g.reason = "the frequency is " + as_string(k) +
                 ", not a request path (event loop, per-request root, client "
                 "loops)";
    }
    return g;
  }

  /// The bytes of the allocations that an insertion at \p where stores,
  /// the number of those whose size is not known, and their text.
  void element_bytes(
    const std::string &where,
    const std::string &key,
    std::optional<mp_integer> &bytes,
    std::size_t &unknown,
    std::string &text) const;
};

void retention_detectort::element_bytes(
  const std::string &where,
  const std::string &key,
  std::optional<mp_integer> &bytes,
  std::size_t &unknown,
  std::string &text) const
{
  std::set<irep_idt> tags;
  std::set<std::size_t> seen;
  for(const auto &site : facts.sites())
  {
    bool element = false;
    for(const auto &s : site.stores)
    {
      element |= (s.kind == perf_memory_fatet::kindt::INSERT ||
                  s.kind == perf_memory_fatet::kindt::STORE) &&
                 (s.where == where ||
                  (s.kind == perf_memory_fatet::kindt::INSERT && s.key == key));
    }
    if(!element || !seen.insert(site.id).second)
      continue;
    if(site.tag.has_value())
      tags.insert(*site.tag);
    if(site.bytes.has_value())
      bytes = bytes.value_or(0) + *site.bytes;
    else
      ++unknown;
    if(text.size() < 200)
    {
      text += (text.empty() ? "" : ", ") + site.allocator + " at " +
              site.location +
              (site.bytes.has_value() ? " (" + bytes_text(*site.bytes) + ")"
                                      : " (size not known)");
    }
  }
  // the allocations owned by the elements (stored into their members)
  for(const auto &site : facts.sites())
  {
    if(seen.count(site.id) != 0)
      continue;
    bool owned = false;
    for(const auto &s : site.stores)
    {
      if(s.kind != perf_memory_fatet::kindt::STORE)
        continue;
      for(const auto &t : tags)
      {
        const std::string prefix =
          perf_aspace_display_name(t).rfind("tag-", 0) == 0
            ? perf_aspace_display_name(t).substr(4) + "."
            : perf_aspace_display_name(t) + ".";
        owned |= s.key.rfind(prefix, 0) == 0;
      }
    }
    if(!owned || !repeated(site.instance_kind()))
      continue;
    seen.insert(site.id);
    if(site.bytes.has_value())
      bytes = bytes.value_or(0) + *site.bytes;
    else
      ++unknown;
  }
}

void retention_detectort::containers()
{
  // the type-based keys of generic container types whose instances are
  // reported by the member or global that holds them
  std::set<std::string> generic;
  // the removals from the lists of each node type: a container keyed by a
  // node type's own link member (`T.next`, filled through a pointer to the
  // link that walks a list) gets the removals of the lists of that type
  std::map<std::string, std::vector<const perf_container_opt *>> by_node;
  for(const auto &entry : facts.containers())
  {
    if(!entry.second.generic.empty())
      generic.insert(entry.second.generic);
    if(!entry.second.node.empty())
    {
      for(const auto &r : entry.second.removals)
        by_node[entry.second.node].push_back(&r);
    }
  }
  for(const auto &entry : facts.containers())
  {
    const perf_containert &c = entry.second;
    if(c.inserts.empty() || generic.count(c.key) != 0)
      continue;
    // a node type's own link member (`T.next`): the list is reported by
    // its head, which gets the insertions too
    if(!c.node.empty() && c.key.rfind(c.node + ".", 0) == 0)
      continue;
    // the insertions per request or item, not the relinking inside
    // removals and rebalancing
    std::vector<const perf_container_opt *> inserts;
    for(const auto &op : c.inserts)
    {
      if(repeated(op.frequency) && !in_removal(op))
        inserts.push_back(&op);
    }
    if(inserts.empty())
      continue;
    std::stable_sort(
      inserts.begin(),
      inserts.end(),
      [](const perf_container_opt *a, const perf_container_opt *b)
      {
        return frequency_score(best_evidence(*a).first) >
               frequency_score(best_evidence(*b).first);
      });
    const perf_container_opt &main = *inserts.front();
    const auto best = best_evidence(main);
    const perf_instance_kindt frequency = best.first;
    bool lookup = false;
    for(const auto &op : c.lookups)
      lookup |= repeated(op.frequency);
    const bool cache = keyed_style(c.style) && lookup;
    const std::string pattern = cache ? "RT-cache" : "RT-ins";
    const std::string how = main.via.empty() ? main.how : main.via;
    perf_findingt f = record(
      pattern,
      main.function,
      main.location,
      "insertion into " + c.key + " (" + c.style + ") by " + how);
    // roots
    const std::string owner = c.key.rfind("global:", 0) == 0
                                ? std::string{}
                                : c.key.substr(0, c.key.find('.'));
    if(!owner.empty() && request_object(owner))
    {
      drop(f, "the container is a member of a request object (" + owner + ")");
      continue;
    }
    // reached from a parameter that points to a request object in every
    // insertion per request (nginx's r->headers_out.headers)
    const bool in_request = std::all_of(
      inserts.begin(),
      inserts.end(),
      [](const perf_container_opt *op)
      { return !op->request_parameter.empty(); });
    if(in_request)
    {
      drop(
        f,
        "the container is reached from a request object (a parameter of "
        "type " +
          main.request_parameter + ")");
      continue;
    }
    if(c.root != "global" && c.root != "long-lived")
    {
      if(!(program == programt::LIBRARY && c.root == "parameter"))
      {
        drop(
          f,
          "the container is reached from a " +
            (c.root.empty() ? std::string{"local"} : c.root) +
            " object that is not known to outlive a request");
        continue;
      }
    }
    // registries of names
    const bool constant = std::all_of(
      inserts.begin(),
      inserts.end(),
      [](const perf_container_opt *op) { return op->constant_key; });
    if(constant)
    {
      drop(
        f,
        "every insertion per request has a constant key (" + main.key_text +
          "): a registry bounded by its names");
      continue;
    }
    // caps
    const bool capped = std::all_of(
      inserts.begin(),
      inserts.end(),
      [](const perf_container_opt *op) { return !op->cap.empty(); });
    if(capped)
    {
      drop(f, "every insertion per request is capped: " + main.cap);
      continue;
    }
    // removals
    std::map<removal_classt, std::vector<const perf_container_opt *>> classes;
    for(const auto &op : c.removals)
      classes[classify(op)].push_back(&op);
    if(!c.node.empty() && c.key.rfind(c.node + ".", 0) == 0)
    {
      const auto n = by_node.find(c.node);
      if(n != by_node.end())
      {
        for(const auto *op : n->second)
          classes[classify(*op)].push_back(op);
      }
    }
    // element removals first in each class, for the reports
    for(auto &entry : classes)
    {
      std::stable_partition(
        entry.second.begin(),
        entry.second.end(),
        [](const perf_container_opt *op) { return element_removal(op->how); });
    }
    const auto bounded = [&](removal_classt k) -> const perf_container_opt *
    {
      const auto e = classes.find(k);
      return e == classes.end() || e->second.empty() ? nullptr
                                                     : e->second.front();
    };
    if(const auto *r = bounded(removal_classt::BALANCING))
    {
      drop(
        f,
        "removed at " + as_string(r->entry) + " frequency: " + r->how + " in " +
          r->where + (r->via.empty() ? "" : " via " + r->via) +
          (r->entry_evidence.empty() ? "" : " (" + r->entry_evidence + ")") +
          (r->registration.empty() ? "" : ", " + r->registration));
      continue;
    }
    if(const auto *r = bounded(removal_classt::CAPPED))
    {
      drop(
        f,
        "evicted under a count compared with a limit: " + r->how + " in " +
          r->where);
      continue;
    }
    std::vector<std::string> partial;
    for(const auto k :
        {removal_classt::EXPIRY, removal_classt::REPLACE, removal_classt::API})
    {
      if(classes.count(k) != 0)
        partial.push_back(as_string(k));
    }
    // the finding
    std::optional<mp_integer> bytes;
    std::size_t unknown = 0;
    std::string elements;
    element_bytes(main.where, c.key, bytes, unknown, elements);
    std::string per_insertion =
      bytes.has_value()
        ? "at least " + bytes_text(*bytes) + " per insertion (allocator model)"
        : "the bytes per insertion are not known";
    if(bytes.has_value() && unknown != 0)
    {
      per_insertion +=
        ", plus " + std::to_string(unknown) + " allocations of unknown size";
    }
    f.size_expression =
      "one insertion per " +
      (request_frequency(frequency) ? std::string{"request"}
                                    : as_string(frequency) + " event") +
      " into " + c.key + ", which " +
      (partial.empty() ? "nothing removes while it runs"
                       : "removes only some entries") +
      "; " + per_insertion;
    f.fix = cache ? "bound the cache: limit its size and evict the least "
                    "recently used entries, or expire entries"
                  : "remove the entries when the request or connection that "
                    "added them ends, or bound the container (a cap with "
                    "eviction of the oldest entries)";
    f.callee = main.via.empty() ? irep_idt{} : irep_idt{main.via};
    f.evidence = c.root == "global" && partial.empty()
                   ? perf_evidencet::PROVEN
                   : perf_evidencet::ASSUMED;
    f.size = gate(frequency, !partial.empty());
    f.notes.push_back(
      "frequency: " + as_string(frequency) +
      (best.second.empty() ? "" : ": " + best.second));
    f.notes.push_back(
      "container: " + c.key + " (" + c.style + ", root " + c.root +
      (c.generic.empty()
         ? ""
         : ", a " + c.generic.substr(0, c.generic.find('.')) + " held there") +
      ")");
    {
      std::set<std::string> listed{main.where};
      for(std::size_t i = 1; i < inserts.size() && listed.size() < 4; ++i)
      {
        if(!listed.insert(inserts[i]->where).second)
          continue;
        f.notes.push_back(
          "insertion: " + inserts[i]->where + " (" +
          as_string(best_evidence(*inserts[i]).first) + ")");
      }
    }
    for(const auto &e : main.evidence_list)
    {
      if(e.text != best.second)
        f.notes.push_back("also: " + as_string(e.kind) + ": " + e.text);
    }
    if(!main.key_text.empty())
      f.notes.push_back("key: " + main.key_text);
    if(!elements.empty())
      f.notes.push_back("elements: " + elements);
    if(c.removals.empty())
      f.notes.push_back("removals: none in the model or its summaries");
    for(const auto &entry : classes)
    {
      std::set<std::string> listed;
      for(const auto *r : entry.second)
      {
        if(listed.size() >= 3 || !listed.insert(r->where).second)
          continue;
        f.notes.push_back(
          "removal (" + as_string(entry.first) + "): " + r->how + " in " +
          r->where + " (" + as_string(r->entry) + ")" +
          (r->registration.empty() ? "" : ", " + r->registration));
      }
    }
    if(cache)
    {
      f.notes.push_back(
        "lookup: " + c.lookups.front().where + " (" +
        as_string(c.lookups.front().frequency) + ")");
    }
    if(!main.capped_callers.empty())
    {
      f.notes.push_back(
        "cap: in " + std::to_string(main.capped_callers.size()) +
        " callers, not in " + std::to_string(main.uncapped_callers));
    }
    double removal = 300;
    if(!partial.empty())
      removal = 150 - 25.0 * static_cast<double>(partial.size() - 1);
    else if(!c.removals.empty())
      removal = 250;
    const double root = c.root == "global"       ? 100
                        : c.root == "long-lived" ? 80
                                                 : 40;
    f.score = frequency_score(frequency) + removal + root + bytes_score(bytes) +
              program_score(program);
    json_objectt d;
    d["rule"] = json_stringt{pattern};
    d["container"] = json_stringt{c.key};
    if(!c.generic.empty())
      d["generic"] = json_stringt{c.generic};
    d["root"] = json_stringt{c.root};
    d["style"] = json_stringt{c.style};
    d["frequency"] = json_stringt{as_string(frequency)};
    d["program"] = json_stringt{as_string(program)};
    if(bytes.has_value())
      d["bytesPerInsertion"] = json_numbert{integer2string(*bytes)};
    d["unknownSizeAllocations"] = json_numbert{std::to_string(unknown)};
    json_arrayt removals;
    for(const auto &entry : classes)
    {
      for(const auto *r : entry.second)
      {
        if(removals.size() >= 12)
          break;
        json_objectt x;
        x["where"] = json_stringt{r->where};
        x["how"] = json_stringt{r->how};
        x["frequency"] = json_stringt{as_string(r->entry)};
        x["class"] = json_stringt{as_string(entry.first)};
        removals.push_back(std::move(x));
      }
    }
    d["removals"] = std::move(removals);
    json_arrayt p;
    for(const auto &x : partial)
      p.push_back(json_stringt{x});
    d["partialRemovals"] = std::move(p);
    f.details = std::move(d);
    std::ostringstream rank;
    rank.precision(1);
    rank << std::fixed << f.score;
    f.notes.push_back("rank: " + rank.str());
    ++counts[cache ? 1 : 0];
    findings.push_back(std::move(f));
  }
}

void retention_detectort::pools()
{
  for(const auto &site : facts.sites())
  {
    if(
      site.pool_class != perf_pool_classt::CONNECTION &&
      site.pool_class != perf_pool_classt::SERVER &&
      site.pool_class != perf_pool_classt::PROCESS)
    {
      continue;
    }
    const perf_instance_kindt kind = site.instance_kind();
    if(!repeated(kind))
      continue;
    perf_findingt f = record(
      "RT-pool",
      site.function,
      site.at->source_location(),
      site.allocator + "(" + site.pool_text + ", " + site.size_text + ")");
    // the main function of a child process or thread (httpd's child_main)
    // runs once per process, also when its caller forks in a loop
    bool main_function = false;
    for(const auto &w :
        perf_aspace_name_words(perf_aspace_display_name(site.function)))
    {
      main_function |= w == "main";
    }
    if(main_function)
    {
      drop(f, "in the main function of a process or thread (once per process)");
      continue;
    }
    if(site.lazy)
    {
      drop(
        f,
        "a lazy initialisation: the member or global it is stored into is "
        "tested for null before");
      continue;
    }
    // talloc objects are freed one by one (with their children)
    if(site.family == perf_allocatort::TALLOC)
    {
      if(site.own_free_every_path)
      {
        drop(
          f,
          "freed on every path of its function (" + site.own_free +
            "): talloc objects are freed one by one");
        continue;
      }
      if(!site.type_free.empty())
      {
        drop(
          f, "objects of its type are freed one by one at " + site.type_free);
        continue;
      }
      const perf_container_opt *freed = nullptr;
      for(const auto &s : site.stores)
      {
        if(s.kind != perf_memory_fatet::kindt::STORE || s.key.empty())
          continue;
        const perf_containert *c = facts.container(s.key);
        if(c == nullptr)
          continue;
        for(const auto &r : c->removals)
        {
          if(
            r.how == "free" && repeated(r.entry) &&
            !(r.paired && r.entry == perf_instance_kindt::EXPORTED))
          {
            freed = &r;
          }
        }
      }
      if(freed != nullptr)
      {
        drop(
          f,
          "the member it is stored into is freed at " +
            as_string(freed->entry) + " frequency in " + freed->where);
        continue;
      }
      if(!site.own_free.empty())
      {
        f.notes.push_back(
          "freed in " + site.own_free +
          ", but not on every path to the end of its function (an error "
          "path)");
      }
    }
    if(site.pool_class == perf_pool_classt::CONNECTION)
    {
      // per request within the connection: a loop, or a request hook or
      // filter (not a connection hook)
      bool per_request = false;
      std::string why;
      for(const auto &e : site.evidence)
      {
        if(e.setup)
          continue;
        // a loop in a function that works on requests (not the loop of a
        // worker or listener that takes connections)
        if(
          (e.kind == perf_instance_kindt::LOOP ||
           e.kind == perf_instance_kindt::EVENT_LOOP) &&
          (request_level(e.function) || request_level(site.function)))
        {
          per_request = true;
          why = e.text;
          break;
        }
        if(
          e.kind == perf_instance_kindt::PER_REQUEST && !e.registrar.empty() &&
          !connection_hook(e.registrar))
        {
          per_request = true;
          why = e.text;
          break;
        }
      }
      if(!per_request)
      {
        drop(
          f,
          "one allocation per connection from the connection's pool (no "
          "request hook, filter or loop of a request function on the way)");
        continue;
      }
      f.notes.push_back("per request: " + why);
    }
    const perf_instance_evidencet *e =
      site.evidence.empty() ? nullptr : &site.evidence.front();
    const std::string lives =
      site.pool_class == perf_pool_classt::CONNECTION
        ? "until the connection closes, so a keep-alive connection grows "
          "with its requests"
        : "as long as the process";
    f.size_expression =
      "one allocation per " +
      (request_frequency(kind) ? std::string{"request"}
                               : as_string(kind) + " event") +
      " from the " + as_string(site.pool_class) + " pool, which lives " +
      lives + "; " +
      (site.bytes.has_value()
         ? bytes_text(*site.bytes) + " per allocation (allocator model)"
         : "size " + site.size_text);
    f.fix =
      "allocate from the request's pool (or a subpool destroyed after "
      "the work) instead of the " +
      as_string(site.pool_class) + " pool";
    f.callee = site.allocator;
    f.evidence = perf_evidencet::ASSUMED;
    f.size = gate(kind, false);
    if(site.pool_class == perf_pool_classt::CONNECTION)
      f.size->reason =
        "per connection: grows with the requests of a "
        "keep-alive connection";
    f.notes.push_back(
      "frequency: " + as_string(kind) + (e == nullptr ? "" : ": " + e->text));
    f.notes.push_back(
      "pool: " + as_string(site.pool_class) + ": " + site.pool_text);
    const double pool_score =
      site.pool_class == perf_pool_classt::CONNECTION ? 50 : 100;
    f.score = frequency_score(kind) + 250 + pool_score +
              bytes_score(site.bytes) + program_score(program);
    json_objectt d;
    d["rule"] = json_stringt{"RT-pool"};
    d["pool"] = json_stringt{as_string(site.pool_class)};
    d["poolText"] = json_stringt{site.pool_text};
    d["frequency"] = json_stringt{as_string(kind)};
    d["program"] = json_stringt{as_string(program)};
    if(site.bytes.has_value())
      d["bytesPerAllocation"] = json_numbert{integer2string(*site.bytes)};
    f.details = std::move(d);
    std::ostringstream rank;
    rank.precision(1);
    rank << std::fixed << f.score;
    f.notes.push_back("rank: " + rank.str());
    ++counts[2];
    findings.push_back(std::move(f));
  }
}

void retention_detectort::allocators()
{
  // APR's boundary (4 KiB) and the limit below which a kept peak is small
  static const mp_integer small_limit = 64 * 1024;
  for(const auto &a : facts.allocators())
  {
    const perf_instance_kindt kind = a.instance_kind();
    perf_findingt f = record(
      "RT-pool",
      a.function,
      a.at->source_location(),
      "apr_allocator_create per " + (request_frequency(kind)
                                       ? std::string{"connection or request"}
                                       : as_string(kind) + " event"));
    if(!repeated(kind))
      continue;
    if(
      a.limit_source == "constant" && a.limit.has_value() &&
      *a.limit < small_limit)
    {
      drop(f, "the free limit is small: " + a.limit_text);
      continue;
    }
    std::string limit;
    if(a.limit_source == "unlimited")
      limit = "every freed block (no free limit)";
    else if(a.limit.has_value())
      limit = "up to " + bytes_text(*a.limit) + " of freed blocks";
    else
      limit =
        "freed blocks up to a free limit whose value is not in the "
        "model";
    f.size_expression =
      "an allocator per " +
      (request_frequency(kind) ? std::string{"connection"}
                               : as_string(kind) + " event") +
      " that keeps " + limit +
      " after a request, so that an idle connection (or a recycled pool) "
      "holds the peak of its last request";
    f.fix =
      "lower the free limit of the per-connection allocators "
      "(apr_allocator_max_free_set, httpd's MaxMemFree) or return "
      "the pool's free blocks when the connection becomes idle";
    f.callee = "apr_allocator_create";
    f.evidence = perf_evidencet::ASSUMED;
    f.size = gate(kind, false);
    if(
      f.size->category == perf_size_categoryt::LARGE && !a.limit.has_value() &&
      a.limit_source != "unlimited")
    {
      f.size->category = perf_size_categoryt::UNKNOWN;
      f.size->reason = "the free limit is not known in this model";
    }
    if(!a.evidence.empty())
      f.notes.push_back(
        "frequency: " + as_string(kind) + ": " + a.evidence.front().text);
    f.notes.push_back("free limit: " + a.limit_source + ": " + a.limit_text);
    for(const auto &p : a.pools)
      f.notes.push_back("pool: " + p + " uses the allocator");
    f.notes.push_back(
      "allocator model: APR allocates nodes of at least 8 KiB "
      "(MIN_ALLOC) in 4 KiB steps and returns freed nodes to the allocator, "
      "not to malloc, up to the free limit");
    double bytes = 50;
    if(a.limit_source == "unlimited")
      bytes = 100;
    else if(a.limit.has_value())
      bytes = bytes_score(a.limit);
    f.score =
      frequency_score(kind) + 250 + 100 + bytes + program_score(program);
    json_objectt d;
    d["rule"] = json_stringt{"RT-pool"};
    d["allocator"] = jsont::json_boolean(true);
    d["limitSource"] = json_stringt{a.limit_source};
    if(a.limit.has_value())
      d["limit"] = json_numbert{integer2string(*a.limit)};
    d["frequency"] = json_stringt{as_string(kind)};
    d["program"] = json_stringt{as_string(program)};
    f.details = std::move(d);
    std::ostringstream rank;
    rank.precision(1);
    rank << std::fixed << f.score;
    f.notes.push_back("rank: " + rank.str());
    ++counts[2];
    findings.push_back(std::move(f));
  }
}

void retention_detectort::capacities()
{
  // the members that sites store into at request frequency, and whether
  // a store has a constant size (a reset)
  std::map<std::string, std::vector<const perf_allocation_sitet *>> stored;
  for(const auto &site : facts.sites())
  {
    if(!repeated(site.instance_kind()))
      continue;
    for(const auto &s : site.stores)
    {
      if(
        s.kind == perf_memory_fatet::kindt::STORE && !s.key.empty() &&
        s.key.rfind("global:", 0) != 0 && s.key.find('.') != std::string::npos)
      {
        stored[s.key].push_back(&site);
      }
    }
  }
  std::set<std::string> reported;
  for(const auto &site : facts.sites())
  {
    if(!site.resize || site.size.has_value())
      continue;
    const perf_instance_kindt kind = site.instance_kind();
    if(!repeated(kind))
      continue;
    if(
      site.lifetime != perf_lifetimet::LONG_LIVED &&
      site.lifetime != perf_lifetimet::GLOBAL)
    {
      continue;
    }
    std::string member;
    for(const auto &s : site.stores)
    {
      if(
        s.kind == perf_memory_fatet::kindt::STORE && !s.key.empty() &&
        s.key.rfind("global:", 0) != 0 && s.key.find('.') != std::string::npos)
      {
        member = s.key;
        break;
      }
    }
    if(member.empty() || site.lazy || !reported.insert(member).second)
      continue;
    perf_findingt f = record(
      "RT-cap",
      site.function,
      site.at->source_location(),
      site.allocator + " of " + member + " to " + site.size_text);
    // a store of a fixed size, or a free at request frequency, shrinks it
    const perf_allocation_sitet *reset = nullptr;
    for(const auto *other : stored[member])
    {
      if(other != &site && (!other->resize || other->size.has_value()))
        reset = other;
    }
    if(reset != nullptr)
    {
      drop(
        f,
        "also allocated with " + reset->allocator + " at " + reset->location +
          " at request frequency");
      continue;
    }
    if(const perf_containert *c = facts.container(member))
    {
      const perf_container_opt *freed = nullptr;
      for(const auto &r : c->removals)
      {
        if(
          r.how == "free" && repeated(r.entry) &&
          !(r.paired && r.entry == perf_instance_kindt::EXPORTED))
        {
          freed = &r;
        }
      }
      if(freed != nullptr)
      {
        drop(f, "freed at request frequency in " + freed->where);
        continue;
      }
    }
    f.size_expression =
      "the buffer " + member + " of a long-lived object grows per " +
      (request_frequency(kind) ? std::string{"request"}
                               : as_string(kind) + " event") +
      " to the size needed (" + site.size_text +
      ") and is never shrunk: it keeps the largest message seen";
    f.fix =
      "shrink the buffer after a large message (reallocate it to the "
      "usual size, or free it, when the connection is idle)";
    f.callee = site.allocator;
    f.evidence = perf_evidencet::ASSUMED;
    f.size = gate(kind, false);
    if(f.size->category == perf_size_categoryt::LARGE)
    {
      f.size->category = perf_size_categoryt::UNKNOWN;
      f.size->reason = "the size of the largest message is not known";
    }
    if(!site.evidence.empty())
    {
      f.notes.push_back(
        "frequency: " + as_string(kind) + ": " + site.evidence.front().text);
    }
    f.notes.push_back(
      "lifetime: " + as_string(site.lifetime) + " (" + member + ")");
    f.score = frequency_score(kind) + 200 +
              (site.lifetime == perf_lifetimet::GLOBAL ? 100 : 80) + 20 +
              program_score(program);
    json_objectt d;
    d["rule"] = json_stringt{"RT-cap"};
    d["member"] = json_stringt{member};
    d["frequency"] = json_stringt{as_string(kind)};
    d["program"] = json_stringt{as_string(program)};
    f.details = std::move(d);
    std::ostringstream rank;
    rank.precision(1);
    rank << std::fixed << f.score;
    f.notes.push_back("rank: " + rank.str());
    ++counts[3];
    findings.push_back(std::move(f));
  }
}

/// \return the file and line of \p l, for a stable order
std::pair<std::string, long> position_of(const source_locationt &l)
{
  return {
    id2string(l.get_file()),
    std::strtol(id2string(l.get_line()).c_str(), nullptr, 10)};
}

int category_rank(const perf_findingt &f)
{
  if(!f.size.has_value())
    return 1;
  switch(f.size->category)
  {
  case perf_size_categoryt::LARGE:
    return 0;
  case perf_size_categoryt::UNKNOWN:
    return 1;
  case perf_size_categoryt::SMALL:
    return 2;
  }
  UNREACHABLE;
}
} // namespace

void perf_retention_findings(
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
  perf_memory_facts_optionst options;
  options.loop_bounds = false;
  options.client_loops_file = client_loops_file;
  const perf_memory_factst facts{
    goto_model, ns, function_pointers, database, exported, options, log};
  const std::size_t before = findings.size();
  const std::size_t dropped_before = dropped.size();
  retention_detectort detector{facts, findings, dropped};
  detector.containers();
  detector.pools();
  detector.allocators();
  detector.capacities();
  log.status() << "perf-findings: retention: " << findings.size() - before
               << " RT findings (" << detector.counts[0] << " RT-ins, "
               << detector.counts[1] << " RT-cache, " << detector.counts[2]
               << " RT-pool, " << detector.counts[3] << " RT-cap), "
               << dropped.size() - dropped_before << " dropped"
               << messaget::eom;
}

void perf_retention_rank(std::vector<perf_findingt> &findings)
{
  std::vector<perf_findingt> result;
  std::vector<perf_findingt> ranked;
  for(auto &f : findings)
  {
    if(f.finding_class == "RT")
      ranked.push_back(std::move(f));
    else
      result.push_back(std::move(f));
  }
  std::stable_sort(
    ranked.begin(),
    ranked.end(),
    [](const perf_findingt &a, const perf_findingt &b)
    {
      if(category_rank(a) != category_rank(b))
        return category_rank(a) < category_rank(b);
      if(a.score != b.score)
        return a.score > b.score;
      return position_of(a.site_location) < position_of(b.site_location);
    });
  for(auto &f : ranked)
    result.push_back(std::move(f));
  findings = std::move(result);
}
