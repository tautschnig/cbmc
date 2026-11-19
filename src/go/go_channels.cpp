/*******************************************************************\

Module: Go front-end: channels and select

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Channels (Go1.27 §Channel_types, §Send_statements, §Receive_operator,
/// §Close, §Select_statements). Goroutines are CBMC threads
/// (go_convertert::convert_go); a channel is a pointer to a header on the
/// heap (go_type_convertert::chan_type), which operations update in atomic
/// sections. An operation that cannot proceed blocks: it assumes, in its
/// atomic section, that it can (as the C library's pthread_mutex_lock
/// does), so that only the interleavings in which it can proceed continue.
///
/// Buffered channels keep a ring buffer of `cap` values. On an unbuffered
/// channel, a sender deposits its value in `buf[0]` (`count` is 1) with a
/// ticket (`sent`), and completes when a receiver has taken it (`recvd`
/// reaches the ticket); receivers count themselves in `waiting` while they
/// wait, so that a select can tell that a send can proceed.

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/config.h>
#include <util/cprover_prefix.h>
#include <util/expr_initializer.h>
#include <util/pointer_expr.h>
#include <util/std_code.h>
#include <util/symbol_table_base.h>

#include "go_convert.h"
#include "go_parse_tree.h"

/// Field \p name of the header of channel \p chan.
static member_exprt field(const exprt &chan, const char *name)
{
  const struct_typet &header =
    to_struct_type(to_pointer_type(chan.type()).base_type());
  return member_exprt{dereference_exprt{chan}, header.get_component(name)};
}

static codet atomic_begin(const source_locationt &location)
{
  codet result{ID_atomic_begin};
  result.add_source_location() = location;
  return result;
}

static codet atomic_end(const source_locationt &location)
{
  codet result{ID_atomic_end};
  result.add_source_location() = location;
  return result;
}

static exprt as_bool(const exprt &flag)
{
  return typecast_exprt::conditional_cast(flag, bool_typet{});
}

static exprt int_constant(int value, const exprt &like)
{
  return from_integer(value, like.type());
}

/// The element of the buffer of \p chan at index \p index.
static dereference_exprt buffer_at(const exprt &chan, const exprt &index)
{
  return dereference_exprt{plus_exprt{
    field(chan, "buf"),
    typecast_exprt::conditional_cast(index, c_index_type())}};
}

void go_convertert::block_until(
  const exprt &ready,
  bool may_park,
  const source_locationt &location,
  code_blockt &dest)
{
  block_until([&ready]() { return ready; }, may_park, location, dest);
}

void go_convertert::block_until(
  const std::function<exprt()> &condition,
  bool may_park,
  const source_locationt &location,
  code_blockt &dest)
{
  // Go's runtime reports `fatal error: all goroutines are asleep -
  // deadlock!` when all goroutines are blocked. A goroutine may instead
  // park (see park), and never continue; otherwise it blocks as before, by
  // assuming in the atomic section that it can proceed. The parking has
  // atomic sections of its own, before the operation's: goto-symex's
  // atomic sections must not span branches that leave and re-enter them.
  if(may_park && deadlock_check)
    park(condition, code_blockt{}, location, dest);
  dest.add(atomic_begin(location));
  dest.add(code_assumet{condition()});
}

/// The symbol of goto-symex's built-in function \p name (see
/// cprover_builtin_headers.h), added to \p symbol_table if needed.
static symbol_exprt builtin_function(
  const irep_idt &name,
  const code_typet &type,
  symbol_table_baset &symbol_table)
{
  if(!symbol_table.has_symbol(name))
  {
    symbolt symbol{name, type, ID_C};
    symbol.base_name = name;
    symbol.pretty_name = name;
    symbol_table.add(symbol);
  }
  return symbol_exprt{name, type};
}

void go_convertert::park(
  const std::function<exprt()> &condition,
  const code_blockt &announce,
  const source_locationt &location,
  code_blockt &dest)
{
  // The goroutine stops here, and is blocked if the condition is false
  // in the final state, after all goroutines (goto-symex's
  // __CPROVER_blocked_until); the program is deadlocked if main is
  // blocked and every other goroutine has ended or is blocked
  // (__CPROVER_deadlocked), which the property at each blocking operation
  // reports. A select first announces that it waits (as a receiver), in an
  // atomic section in which it cannot proceed, so that senders see it.
  code_blockt park;
  if(!announce.statements().empty())
  {
    park.add(atomic_begin(location));
    park.add(code_assumet{not_exprt{condition()}});
    for(const auto &statement : announce.statements())
      park.add(statement);
    park.add(atomic_end(location));
  }
  const symbol_exprt deadlocked_function = builtin_function(
    CPROVER_PREFIX "deadlocked", code_typet{{}, bool_typet{}}, symbol_table);
  const symbol_exprt deadlocked = new_temporary(bool_typet{}, location, park);
  code_frontend_assignt query{
    deadlocked,
    side_effect_expr_function_callt{
      deadlocked_function, {}, bool_typet{}, location}};
  query.add_source_location() = location;
  park.add(std::move(query));
  source_locationt property = location;
  property.set_property_class("deadlock");
  property.set_comment("all goroutines are asleep - deadlock!");
  code_assertt deadlock{not_exprt{deadlocked}};
  deadlock.add_source_location() = property;
  park.add(std::move(deadlock));
  const symbol_exprt blocked_until_function = builtin_function(
    CPROVER_PREFIX "blocked_until",
    code_typet{{code_typet::parametert{bool_typet{}}}, empty_typet{}},
    symbol_table);
  // In an atomic section, which the call makes final, so that the
  // condition's temporaries (e.g., of its nil checks) are computed in the
  // final state, too.
  park.add(atomic_begin(location));
  code_expressiont blocked{side_effect_expr_function_callt{
    blocked_until_function, {condition()}, empty_typet{}, location}};
  blocked.add_source_location() = location;
  park.add(std::move(blocked));
  park.add(atomic_end(location));
  dest.add(code_ifthenelset{
    side_effect_expr_nondett{bool_typet{}, location}, std::move(park)});
}

exprt go_convertert::make_chan(
  const typet &type,
  const exprt &size,
  const source_locationt &location,
  code_blockt &dest)
{
  // Go1.27 §Making_slices_maps_and_channels: make(T, n) makes a "buffered
  // channel of type T, buffer size n"; "For slices and channels, if n is
  // negative or larger than m at run time, a run-time panic occurs." The
  // message is gc's (makechan: size out of range).
  const typet int_type = signedbv_typet{config.go.int_width};
  const exprt n = evaluate_once(
    typecast_exprt::conditional_cast(size, int_type), location, dest);
  add_panic(
    dest,
    binary_relation_exprt{n, ID_ge, from_integer(0, int_type)},
    "makechan",
    "makechan: size out of range",
    location);
  const typet &header = to_pointer_type(type).base_type();
  const symbol_exprt chan = new_temporary(type, location, dest);
  dest.add(code_frontend_assignt{
    chan, typecast_exprt{allocation(header, location), type}});
  const struct_typet &components = to_struct_type(header);
  exprt::operandst values;
  for(const auto &component : components.components())
  {
    auto zero = zero_initializer(component.type(), location, ns);
    CHECK_RETURN(zero.has_value());
    values.push_back(*zero);
  }
  dest.add(code_frontend_assignt{
    dereference_exprt{chan}, struct_exprt{std::move(values), header}});
  dest.add(code_frontend_assignt{field(chan, "cap"), n});
  // At least one element: unbuffered channels hand over values in it.
  const typet element = to_pointer_type(field(chan, "buf").type()).base_type();
  const exprt elements = if_exprt{
    equal_exprt{n, from_integer(0, int_type)}, from_integer(1, int_type), n};
  dest.add(code_frontend_assignt{
    field(chan, "buf"),
    allocate_elements(element, elements, true, location, dest)});
  if(components.has_component("race"))
  {
    const typet ghost = to_pointer_type(field(chan, "race").type()).base_type();
    dest.add(code_frontend_assignt{
      field(chan, "race"),
      typecast_exprt::conditional_cast(
        allocation(ghost, location), field(chan, "race").type())});
  }
  return std::move(chan);
}

/// Whether a send on the non-nil channel \p chan can proceed now: Go1.27
/// §Send_statements: "A send on an unbuffered channel can proceed if a
/// receiver is ready. A send on a buffered channel can proceed if there is
/// room in the buffer. A send on a closed channel proceeds by causing a
/// run-time panic."
static exprt send_ready(const exprt &chan)
{
  const exprt cap = field(chan, "cap");
  const exprt count = field(chan, "count");
  return or_exprt{
    as_bool(field(chan, "closed")),
    if_exprt{
      binary_relation_exprt{cap, ID_gt, int_constant(0, cap)},
      binary_relation_exprt{count, ID_lt, cap},
      and_exprt{
        equal_exprt{count, int_constant(0, count)},
        binary_relation_exprt{
          field(chan, "waiting"), ID_gt, int_constant(0, count)}}}};
}

/// Whether a receive from the non-nil channel \p chan can proceed now:
/// §Receive_operator: "The expression blocks until a value is available."
/// "A receive operation on a closed channel can always proceed
/// immediately".
static exprt recv_ready(const exprt &chan)
{
  const exprt count = field(chan, "count");
  return or_exprt{
    as_bool(field(chan, "closed")),
    binary_relation_exprt{count, ID_gt, int_constant(0, count)}};
}

static exprt send_ready_blocking(const exprt &chan)
{
  // A blocking send on an unbuffered channel deposits its value as soon as
  // the slot is free; receivers then take it.
  const exprt cap = field(chan, "cap");
  const exprt count = field(chan, "count");
  return or_exprt{
    as_bool(field(chan, "closed")),
    if_exprt{
      binary_relation_exprt{cap, ID_gt, int_constant(0, cap)},
      binary_relation_exprt{count, ID_lt, cap},
      equal_exprt{count, int_constant(0, count)}}};
}

void go_convertert::chan_send_step(
  const exprt &chan,
  const exprt &value,
  const exprt &failed,
  const exprt &ticket,
  code_blockt &dest)
{
  // In an atomic section in which the send can proceed: record whether
  // the channel is closed, or else store the value.
  const exprt cap = field(chan, "cap");
  const exprt count = field(chan, "count");
  dest.add(code_frontend_assignt{failed, as_bool(field(chan, "closed"))});
  code_blockt buffered;
  buffered.add(code_frontend_assignt{
    buffer_at(chan, mod_exprt{plus_exprt{field(chan, "head"), count}, cap}),
    value});
  buffered.add(
    code_frontend_assignt{count, plus_exprt{count, int_constant(1, count)}});
  code_blockt unbuffered;
  unbuffered.add(code_frontend_assignt{
    buffer_at(chan, from_integer(0, c_index_type())), value});
  unbuffered.add(code_frontend_assignt{count, int_constant(1, count)});
  const exprt sent = field(chan, "sent");
  unbuffered.add(
    code_frontend_assignt{sent, plus_exprt{sent, int_constant(1, sent)}});
  unbuffered.add(code_frontend_assignt{ticket, sent});
  dest.add(code_ifthenelset{
    not_exprt{failed},
    code_ifthenelset{
      binary_relation_exprt{cap, ID_gt, int_constant(0, cap)},
      std::move(buffered),
      std::move(unbuffered)}});
}

void go_convertert::chan_send_finish(
  const exprt &chan,
  const exprt &failed,
  const exprt &ticket,
  const source_locationt &location,
  code_blockt &dest,
  bool may_park)
{
  // On an unbuffered channel, the send completes when a receiver has
  // taken the value; if the channel is closed before, it panics (and the
  // value is not received).
  const exprt cap = field(chan, "cap");
  const exprt recvd = field(chan, "recvd");
  code_blockt wait;
  const or_exprt taken{
    binary_relation_exprt{recvd, ID_ge, ticket},
    as_bool(field(chan, "closed"))};
  block_until(taken, may_park, location, wait);
  wait.add(
    code_frontend_assignt{failed, binary_relation_exprt{recvd, ID_lt, ticket}});
  wait.add(code_ifthenelset{
    failed,
    code_frontend_assignt{field(chan, "count"), int_constant(0, recvd)}});
  wait.add(atomic_end(location));
  dest.add(code_ifthenelset{
    and_exprt{not_exprt{failed}, equal_exprt{cap, int_constant(0, cap)}},
    std::move(wait)});
  add_panic(
    dest,
    not_exprt{failed},
    "closed-channel",
    "send on closed channel",
    location);
}

void go_convertert::chan_race_marker(
  const exprt &chan,
  bool write,
  const source_locationt &location,
  code_blockt &dest)
{
  const struct_typet &header =
    to_struct_type(to_pointer_type(chan.type()).base_type());
  if(!data_race_check || !header.has_component("race"))
    return;
  race_marker(write, field(chan, "race"), location, dest);
}

void go_convertert::chan_send(
  const exprt &chan,
  const exprt &value,
  const source_locationt &location,
  code_blockt &dest,
  bool may_park)
{
  // "A send on a nil channel blocks forever."
  const exprt not_nil =
    notequal_exprt{chan, null_pointer_exprt{to_pointer_type(chan.type())}};
  block_until(not_nil, may_park, location, dest);
  dest.add(atomic_end(location));
  // gc's race detector: a send reads the channel (runtime/chan.go)
  chan_race_marker(chan, false, location, dest);
  const symbol_exprt failed = new_temporary(bool_typet{}, location, dest);
  const symbol_exprt ticket =
    new_temporary(field(chan, "sent").type(), location, dest);
  dest.add(code_frontend_assignt{ticket, int_constant(0, ticket)});
  block_until(send_ready_blocking(chan), may_park, location, dest);
  chan_send_step(chan, value, failed, ticket, dest);
  dest.add(atomic_end(location));
  chan_send_finish(chan, failed, ticket, location, dest, may_park);
}

void go_convertert::chan_recv_step(
  const exprt &chan,
  const exprt &value,
  const exprt &ok,
  code_blockt &dest)
{
  // In an atomic section in which the receive can proceed: take the first
  // value, or the zero value if the channel is closed and empty.
  // §Receive_operator: "The value of ok is true if the value received was
  // delivered by a successful send operation to the channel, or false if
  // it is a zero value generated because the channel is closed and empty."
  const exprt cap = field(chan, "cap");
  const exprt count = field(chan, "count");
  const exprt head = field(chan, "head");
  const source_locationt location = value.source_location();
  code_blockt buffered;
  buffered.add(code_frontend_assignt{value, buffer_at(chan, head)});
  buffered.add(code_frontend_assignt{
    head, mod_exprt{plus_exprt{head, int_constant(1, head)}, cap}});
  buffered.add(
    code_frontend_assignt{count, minus_exprt{count, int_constant(1, count)}});
  buffered.add(code_frontend_assignt{ok, true_exprt{}});
  code_blockt unbuffered;
  unbuffered.add(code_frontend_assignt{
    value, buffer_at(chan, from_integer(0, c_index_type()))});
  unbuffered.add(code_frontend_assignt{count, int_constant(0, count)});
  const exprt recvd = field(chan, "recvd");
  unbuffered.add(
    code_frontend_assignt{recvd, plus_exprt{recvd, int_constant(1, recvd)}});
  unbuffered.add(code_frontend_assignt{ok, true_exprt{}});
  code_blockt closed;
  auto zero = zero_initializer(value.type(), location, ns);
  CHECK_RETURN(zero.has_value());
  closed.add(code_frontend_assignt{value, *zero});
  closed.add(code_frontend_assignt{ok, false_exprt{}});
  // On an unbuffered channel, a value deposited by a sender that has not
  // completed is not received once the channel is closed: that send
  // panics.
  const exprt is_buffered =
    binary_relation_exprt{cap, ID_gt, int_constant(0, cap)};
  dest.add(code_ifthenelset{
    and_exprt{
      is_buffered, binary_relation_exprt{count, ID_gt, int_constant(0, count)}},
    std::move(buffered),
    code_ifthenelset{
      and_exprt{
        not_exprt{is_buffered}, not_exprt{as_bool(field(chan, "closed"))}},
      std::move(unbuffered),
      std::move(closed)}});
}

void go_convertert::chan_recv(
  const exprt &chan,
  const exprt &value,
  const exprt &ok,
  const source_locationt &location,
  code_blockt &dest,
  bool may_park)
{
  // "Receiving from a nil channel blocks forever."
  const exprt not_nil =
    notequal_exprt{chan, null_pointer_exprt{to_pointer_type(chan.type())}};
  block_until(not_nil, may_park, location, dest);
  dest.add(atomic_end(location));
  const exprt cap = field(chan, "cap");
  const exprt waiting = field(chan, "waiting");
  const exprt unbuffered = equal_exprt{cap, int_constant(0, cap)};
  // A receiver on an unbuffered channel is ready while it waits.
  code_blockt announce;
  announce.add(atomic_begin(location));
  announce.add(code_frontend_assignt{
    waiting, plus_exprt{waiting, int_constant(1, waiting)}});
  announce.add(atomic_end(location));
  dest.add(code_ifthenelset{unbuffered, std::move(announce)});
  block_until(recv_ready(chan), may_park, location, dest);
  dest.add(code_ifthenelset{
    unbuffered,
    code_frontend_assignt{
      waiting, minus_exprt{waiting, int_constant(1, waiting)}}});
  chan_recv_step(chan, value, ok, dest);
  dest.add(atomic_end(location));
}

exprt go_convertert::chan_invariant_holds(
  const exprt &chan,
  const exprt &value,
  const source_locationt &location)
{
  // ch.$inv == nil || ch.$inv(value); the header is the channel's, not the
  // program's: go_ownership.cpp does not check the read.
  member_exprt inv = field(chan, "$inv");
  inv.set(ID_C_go_runtime_access, true);
  const auto &components = to_struct_type(inv.type()).components();
  const member_exprt code{inv, components[0]};
  const member_exprt env{inv, components[1]};
  const code_typet &code_type =
    to_code_type(to_pointer_type(code.type()).base_type());
  side_effect_expr_function_callt call{
    dereference_exprt{code}, {env, value}, code_type.return_type(), location};
  return or_exprt{
    equal_exprt{code, null_pointer_exprt{to_pointer_type(code.type())}},
    as_condition(call)};
}

exprt go_convertert::convert_receive(const irept &expr)
{
  const source_locationt location = location_of(expr);
  exprt chan = convert_expr(go_field(expr, "X"));
  if(chan.is_nil())
    return nil_exprt{};
  code_blockt block;
  chan = evaluate_once(chan, location, block);
  const typet element = to_pointer_type(field(chan, "buf").type()).base_type();
  symbol_exprt value = new_temporary(element, location, block);
  value.add_source_location() = location;
  const symbol_exprt ok = new_temporary(bool_typet{}, location, block);
  if(modular)
  {
    modular_recv(
      chan,
      value,
      ok,
      channel_closers.count(channel_element(go_field(expr, "X"))) != 0,
      location,
      block);
  }
  else
    chan_recv(chan, value, ok, location, block);
  // x, ok = <-ch "yields an additional untyped boolean result reporting
  // whether the communication succeeded."
  if(type_converter.underlying(expr.get("_t")).get("k") == "tuple")
  {
    const typet tuple = expr_type(expr);
    const auto &components = to_struct_type(tuple).components();
    return with_prefix(
      struct_exprt{
        {assign_cast(value, components[0].type()),
         typecast_exprt::conditional_cast(ok, components[1].type())},
        tuple},
      block,
      location);
  }
  return with_prefix(value, block, location);
}

void go_convertert::convert_send(const irept &stmt, code_blockt &dest)
{
  // §Send_statements: "Both the channel and the value expression are
  // evaluated before communication begins. Communication blocks until the
  // send can proceed."
  const source_locationt location = location_of(stmt);
  exprt chan = convert_expr(go_field(stmt, "Chan"));
  exprt value = convert_expr(go_field(stmt, "Value"));
  if(dropped(chan) || dropped(value))
    return;
  chan = evaluate_once(chan, location, dest);
  const typet element = to_pointer_type(field(chan, "buf").type()).base_type();
  value = evaluate_once(assign_cast(value, element), location, dest);
  check_send_invariant(chan, value, location, dest);
  if(modular)
  {
    modular_send(chan, sends_after_closes.count(&stmt) != 0, location, dest);
    return;
  }
  chan_send(chan, value, location, dest);
}

void go_convertert::check_send_invariant(
  const exprt &chan,
  const exprt &value,
  const source_locationt &location,
  code_blockt &dest)
{
  if(!go_type_convertert::chan_invariants)
    return;
  source_locationt property = location;
  property.set_property_class("concurrency");
  property.set_comment("the value sent satisfies the invariant of the channel");
  code_assertt check{or_exprt{
    equal_exprt{chan, null_pointer_exprt{to_pointer_type(chan.type())}},
    chan_invariant_holds(chan, value, location)}};
  check.add_source_location() = property;
  dest.add(std::move(check));
  // (ChanInvariant must come before the first send)
  member_exprt sent = field(chan, "$sent");
  sent.set(ID_C_go_runtime_access, true);
  code_frontend_assignt mark{sent, from_integer(1, sent.type())};
  mark.add_source_location() = location;
  dest.add(code_ifthenelset{
    notequal_exprt{chan, null_pointer_exprt{to_pointer_type(chan.type())}},
    std::move(mark)});
}

void go_convertert::modular_send(
  const exprt &chan,
  bool may_panic,
  const source_locationt &location,
  code_blockt &dest)
{
  // A receiver of another goroutine takes the value (the send does not
  // block, but on a nil channel). It panics on a channel that the
  // goroutine closed, or that another goroutine may have closed.
  dest.add(code_assumet{
    notequal_exprt{chan, null_pointer_exprt{to_pointer_type(chan.type())}}});
  member_exprt closed{
    dereference_exprt{chan},
    "closed",
    to_struct_type(to_pointer_type(chan.type()).base_type())
      .get_component("closed")
      .type()};
  closed.set(ID_C_go_runtime_access, true);
  exprt open = not_exprt{as_bool(closed)};
  if(may_panic)
  {
    const symbol_exprt other = new_temporary(bool_typet{}, location, dest);
    dest.add(code_frontend_assignt{
      other, side_effect_expr_nondett{bool_typet{}, location}});
    open = and_exprt{open, not_exprt{other}};
  }
  add_panic(dest, open, "closed-channel", "send on closed channel", location);
}

void go_convertert::modular_recv(
  const exprt &chan,
  const exprt &value,
  const exprt &ok,
  bool may_be_closed,
  const source_locationt &location,
  code_blockt &block)
{
  // The other goroutines do not run; the value is one any of them may have
  // sent (that satisfies the channel's invariant), or, if one of them may
  // close the channel, the zero value. A nil channel blocks forever.
  block.add(code_assumet{
    notequal_exprt{chan, null_pointer_exprt{to_pointer_type(chan.type())}}});
  const typet &element = value.type();
  code_blockt sent;
  const exprt any = nondet_value(element, location, sent);
  if(dropped(any))
    return;
  sent.add(code_frontend_assignt{value, any});
  sent.add(code_frontend_assignt{ok, true_exprt{}});
  mark_received(sent);
  if(go_type_convertert::chan_invariants)
    sent.add(code_assumet{chan_invariant_holds(chan, value, location)});
  if(!may_be_closed)
  {
    for(auto &statement : sent.statements())
      block.add(std::move(statement));
    return;
  }
  code_blockt closed;
  closed.add(
    code_frontend_assignt{value, *zero_initializer(element, location, ns)});
  closed.add(code_frontend_assignt{ok, false_exprt{}});
  block.add(code_ifthenelset{
    side_effect_expr_nondett{bool_typet{}, location},
    std::move(sent),
    std::move(closed)});
}

void go_convertert::mark_received(code_blockt &code)
{
  // The objects of the value (which the goroutine allocates in code, at
  // any depth) may have any owner but the goroutine: the sender may have
  // kept them, or given them to the channel. (Their initialisation here,
  // the value that the sender made, is no access of the goroutine.)
  code.visit_pre(
    [](exprt &e)
    {
      if(
        e.id() == ID_side_effect &&
        to_side_effect_expr(e).get_statement() == ID_allocate)
      {
        e.set(ID_C_go_received, true);
      }
      else if(
        e.id() == ID_code && to_code(e).get_statement() == ID_assign &&
        !e.operands().empty())
      {
        e.operands().front().set(ID_C_go_runtime_access, true);
      }
    });
}

irep_idt go_convertert::channel_element(const irept &chan)
{
  return type_converter.underlying(chan.get("_t")).get("elem");
}

void go_convertert::scan_channel_closes()
{
  // The functions (innermost FuncDecl or FuncLit) of the closes and of the
  // sends of each element type.
  std::map<irep_idt, std::vector<std::pair<const irept *, const irept *>>>
    sends;
  std::function<void(const irept &, const irept *)> scan =
    [&](const irept &node, const irept *function)
  {
    if(node.id() == "FuncDecl" || node.id() == "FuncLit")
      function = &node;
    if(
      node.id() == "CallExpr" && callee_object(node) == "close" &&
      go_list(node, "Args").size() == 1)
    {
      channel_closers[channel_element(go_list(node, "Args").front())].insert(
        function);
    }
    if(node.id() == "SendStmt")
    {
      sends[channel_element(go_field(node, "Chan"))].emplace_back(
        &node, function);
    }
    for(const auto &sub : node.get_sub())
      scan(sub, function);
    for(const auto &named : node.get_named_sub())
      scan(named.second, function);
  };
  for(const auto &file : parse_tree.asts)
    scan(file, nullptr);
  for(const auto &element : sends)
  {
    const auto closers = channel_closers.find(element.first);
    if(closers == channel_closers.end())
      continue;
    for(const auto &send : element.second)
    {
      for(const irept *closer : closers->second)
      {
        if(closer != send.second)
          sends_after_closes.insert(send.first);
      }
    }
  }
}

void go_convertert::convert_close(const irept &call, code_blockt &dest)
{
  const source_locationt location = location_of(call);
  exprt chan = convert_expr(go_list(call, "Args").front());
  if(dropped(chan))
    return;
  // (with --go-modular too: the goroutine's view of the channel; other
  // goroutines' receives may see it closed, see modular_recv)
  close_channel(evaluate_once(chan, location, dest), location, dest);
}

void go_convertert::close_channel(
  const exprt &chan,
  const source_locationt &location,
  code_blockt &dest)
{
  // §Close: "Sending to or closing a closed channel causes a run-time
  // panic. Closing the nil channel also causes a run-time panic."
  add_panic(
    dest,
    notequal_exprt{chan, null_pointer_exprt{to_pointer_type(chan.type())}},
    "closed-channel",
    "close of nil channel",
    location);
  const symbol_exprt was = new_temporary(bool_typet{}, location, dest);
  // gc's race detector: a close writes the channel (runtime/chan.go)
  chan_race_marker(chan, true, location, dest);
  dest.add(atomic_begin(location));
  dest.add(code_frontend_assignt{was, as_bool(field(chan, "closed"))});
  dest.add(code_frontend_assignt{
    field(chan, "closed"), from_integer(1, field(chan, "closed").type())});
  dest.add(atomic_end(location));
  add_panic(
    dest,
    not_exprt{was},
    "closed-channel",
    "close of closed channel",
    location);
}

exprt go_convertert::chan_len(
  const exprt &chan,
  bool is_cap,
  const typet &type,
  const source_locationt &location)
{
  // §Length_and_capacity: len(s) is the "number of elements queued in
  // channel buffer", cap(s) the "channel buffer capacity"; "The length of
  // a nil slice, map or channel is 0. The capacity of a nil slice or
  // channel is 0." (A value handed over on an unbuffered channel is not
  // queued.)
  code_blockt prefix;
  const exprt c = evaluate_once(chan, location, prefix);
  const exprt cap = field(c, "cap");
  if(!is_cap && modular)
  {
    // With --go-modular, the other goroutines send and receive: any number
    // of queued elements up to the capacity.
    const symbol_exprt length = new_temporary(type, location, prefix);
    prefix.add(
      code_frontend_assignt{length, side_effect_expr_nondett{type, location}});
    const exprt bound = if_exprt{
      equal_exprt{c, null_pointer_exprt{to_pointer_type(c.type())}},
      from_integer(0, type),
      typecast_exprt::conditional_cast(cap, type)};
    code_assumet range{and_exprt{
      binary_relation_exprt{length, ID_ge, from_integer(0, type)},
      binary_relation_exprt{length, ID_le, bound}}};
    range.add_source_location() = location;
    prefix.add(std::move(range));
    return with_prefix(length, prefix, location);
  }
  if(!is_cap && data_race_check)
  {
    // The length observes the channel's state without synchronising
    // (Go1.27 §Channel_types; the memory model has no edge for it).
    const symbol_exprt length = new_temporary(type, location, prefix);
    prefix.add(code_frontend_assignt{length, from_integer(0, type)});
    code_blockt observe;
    observe.add(atomic_begin(location));
    observe.add(code_frontend_assignt{
      length,
      typecast_exprt::conditional_cast(
        if_exprt{
          binary_relation_exprt{cap, ID_gt, int_constant(0, cap)},
          field(c, "count"),
          int_constant(0, cap)},
        type)});
    atomic_observe(true_exprt{}, location, observe);
    observe.add(atomic_end(location));
    prefix.add(code_ifthenelset{
      notequal_exprt{c, null_pointer_exprt{to_pointer_type(c.type())}},
      std::move(observe)});
    return with_prefix(length, prefix, location);
  }
  const exprt value =
    is_cap ? exprt{cap}
           : exprt{if_exprt{
               binary_relation_exprt{cap, ID_gt, int_constant(0, cap)},
               field(c, "count"),
               int_constant(0, cap)}};
  return with_prefix(
    if_exprt{
      equal_exprt{c, null_pointer_exprt{to_pointer_type(c.type())}},
      from_integer(0, type),
      typecast_exprt::conditional_cast(value, type)},
    prefix,
    location);
}

void go_convertert::convert_chan_range(
  const irept &stmt,
  const exprt &chan_value,
  code_blockt &dest,
  const irep_idt &label_object)
{
  // Go1.27 §For_range: "For channels, the iteration values produced are
  // the successive values sent on the channel until the channel is
  // closed. If the channel is nil, the range expression blocks forever."
  const source_locationt location = location_of(stmt);
  code_blockt scope;
  const symbol_exprt chan = new_temporary(chan_value.type(), location, scope);
  scope.add(code_frontend_assignt{chan, chan_value});
  const typet element = to_pointer_type(field(chan, "buf").type()).base_type();
  const std::string prefix =
    "$for" + std::to_string(state.label_counter++) + "$";

  code_blockt body;
  symbol_exprt value = new_temporary(element, location, body);
  value.add_source_location() = location;
  const symbol_exprt ok = new_temporary(bool_typet{}, location, body);
  if(modular)
  {
    modular_recv(
      chan,
      value,
      ok,
      channel_closers.count(channel_element(go_field(stmt, "X"))) != 0,
      location,
      body);
  }
  else
    chan_recv(chan, value, ok, location, body);
  body.add(code_ifthenelset{not_exprt{ok}, code_gotot{prefix + "break"}});
  const irept &key = go_field(stmt, "Key");
  if(key.is_not_nil() && !(key.id() == "Ident" && key.get("Name") == "_"))
  {
    exprt target;
    if(stmt.get("Tok") == ":=")
    {
      typet type =
        convert_type(parse_tree.object(key.get("_obj")).get("type"), key);
      if(dropped(type))
        return;
      target = declare_local(key.get("_obj"), type, location_of(key), body);
    }
    else
    {
      access_partst parts;
      target = convert_access(key, parts);
      if(dropped(target))
        return;
      for(auto &code : parts.operands.statements())
        body.add(std::move(code));
      for(auto &code : parts.checks.statements())
        body.add(std::move(code));
    }
    body.add(code_frontend_assignt{target, assign_cast(value, target.type())});
  }
  state.jump_targets.push_back(
    {label_object, true, prefix + "break", prefix + "next"});
  code_blockt statements = convert_block(go_field(stmt, "Body"));
  state.jump_targets.pop_back();
  for(auto &code : statements.statements())
    body.add(std::move(code));
  body.add(code_labelt{prefix + "next", code_skipt{}});
  code_whilet loop{true_exprt{}, std::move(body)};
  loop.add_source_location() = location;
  scope.add(std::move(loop));
  scope.add(code_labelt{prefix + "break", code_skipt{}});
  dest.add(std::move(scope));
}

void go_convertert::convert_select(
  const irept &stmt,
  code_blockt &dest,
  const irep_idt &label_object)
{
  if(modular)
    return convert_select_modular(stmt, dest, label_object);
  // Go1.27 §Select_statements: "For all the cases in the statement, the
  // channel operands of receive operations and the channel and
  // right-hand-side expressions of send statements are evaluated exactly
  // once, in source order, upon entering the "select" statement." "If one
  // or more of the communications can proceed, a single one that can
  // proceed is chosen via a uniform pseudo-random selection. Otherwise, if
  // there is a default case, that case is chosen. If there is no default
  // case, the "select" statement blocks until at least one of the
  // communications can proceed." The choice is nondeterministic. A select
  // without default case either waits for a case that can proceed, or
  // commits to one case and performs it as a single blocking operation:
  // that lets two goroutines in select statements communicate on an
  // unbuffered channel, where neither has a ready partner before the
  // other commits.
  const source_locationt location = location_of(stmt);
  const std::string prefix =
    "$select" + std::to_string(state.label_counter++) + "$";
  struct caset
  {
    const irept *clause;
    bool is_send = false;
    // Nil for the default case.
    exprt chan = nil_exprt{};
    exprt value = nil_exprt{};
    exprt ok = nil_exprt{};
    exprt failed = nil_exprt{};
    exprt ticket = nil_exprt{};
  };
  std::vector<caset> cases;
  bool has_default = false;
  code_blockt scope;
  for(const auto &clause : go_list(go_field(stmt, "Body"), "List"))
  {
    const irept &comm = go_field(clause, "Comm");
    if(comm.is_nil())
    {
      has_default = true;
      cases.push_back({&clause});
      continue;
    }
    caset c{&clause};
    const irept *recv = nullptr;
    if(comm.id() == "SendStmt")
    {
      c.is_send = true;
      exprt chan = convert_expr(go_field(comm, "Chan"));
      exprt value = convert_expr(go_field(comm, "Value"));
      if(dropped(chan) || dropped(value))
        return;
      c.chan = evaluate_once(chan, location, scope);
      const typet element =
        to_pointer_type(field(c.chan, "buf").type()).base_type();
      c.value = evaluate_once(assign_cast(value, element), location, scope);
      c.failed = new_temporary(bool_typet{}, location, scope);
      c.ticket = new_temporary(field(c.chan, "sent").type(), location, scope);
      scope.add(code_frontend_assignt{c.ticket, int_constant(0, c.ticket)});
    }
    else
    {
      recv = comm.id() == "ExprStmt" ? &go_field(comm, "X")
                                     : &go_list(comm, "Rhs").front();
      while(recv->id() == "ParenExpr")
        recv = &go_field(*recv, "X");
      exprt chan = convert_expr(go_field(*recv, "X"));
      if(dropped(chan))
        return;
      c.chan = evaluate_once(chan, location, scope);
      const typet element =
        to_pointer_type(field(c.chan, "buf").type()).base_type();
      symbol_exprt value = new_temporary(element, location, scope);
      value.add_source_location() = location;
      c.value = value;
      c.ok = new_temporary(bool_typet{}, location, scope);
    }
    cases.push_back(std::move(c));
  }

  // The choice: the index of the case, or -1 for the default case.
  const signedbv_typet index_type{32};
  const symbol_exprt choice = new_temporary(index_type, location, scope);
  const symbol_exprt commit = new_temporary(bool_typet{}, location, scope);
  const auto index = [&](std::size_t i) { return from_integer(i, index_type); };
  const auto not_nil = [](const exprt &chan)
  {
    return notequal_exprt{
      chan, null_pointer_exprt{to_pointer_type(chan.type())}};
  };
  exprt::operandst ready;
  exprt::operandst ready_choice;
  for(std::size_t i = 0; i < cases.size(); ++i)
  {
    const caset &c = cases[i];
    if(c.chan.is_nil())
      continue;
    // "Since communication on nil channels can never proceed".
    const and_exprt can{
      not_nil(c.chan), c.is_send ? send_ready(c.chan) : recv_ready(c.chan)};
    ready.push_back(can);
    ready_choice.push_back(and_exprt{equal_exprt{choice, index(i)}, can});
  }
  scope.add(code_frontend_assignt{
    choice, side_effect_expr_nondett{index_type, location}});
  scope.add(code_frontend_assignt{commit, false_exprt{}});
  // Without a default case, the select may be part of a deadlock if none
  // of its cases can proceed; then it waits on all of them, as a receiver
  // on its unbuffered channels.
  if(!has_default && deadlock_check)
  {
    code_blockt announce;
    for(const auto &c : cases)
    {
      if(c.chan.is_nil() || c.is_send)
        continue;
      const exprt cap = field(c.chan, "cap");
      const exprt waiting = field(c.chan, "waiting");
      announce.add(code_ifthenelset{
        and_exprt{not_nil(c.chan), equal_exprt{cap, int_constant(0, cap)}},
        code_frontend_assignt{
          waiting, plus_exprt{waiting, int_constant(1, waiting)}}});
    }
    const exprt any_ready = disjunction(ready);
    park([&any_ready]() { return any_ready; }, announce, location, scope);
  }
  scope.add(atomic_begin(location));
  if(has_default)
  {
    code_blockt none;
    std::size_t default_index = 0;
    for(std::size_t i = 0; i < cases.size(); ++i)
      if(cases[i].chan.is_nil())
        default_index = i;
    scope.add(code_ifthenelset{
      disjunction(ready),
      code_assumet{disjunction(ready_choice)},
      code_frontend_assignt{choice, index(default_index)}});
    // The default case observes that no case can proceed, without
    // synchronising with the operations that made it so.
    atomic_observe(equal_exprt{choice, index(default_index)}, location, scope);
  }
  else
  {
    // Either a case that can proceed now, or (commit) any case, performed
    // after the atomic section as a blocking operation (which then is not a
    // deadlock of its own).
    exprt::operandst any_case;
    for(std::size_t i = 0; i < cases.size(); ++i)
      any_case.push_back(equal_exprt{choice, index(i)});
    scope.add(code_frontend_assignt{
      commit, side_effect_expr_nondett{bool_typet{}, location}});
    scope.add(code_ifthenelset{
      commit,
      code_assumet{disjunction(any_case)},
      code_assumet{disjunction(ready_choice)}});
  }
  // The communication of the chosen case, if it can proceed now.
  for(std::size_t i = 0; i < cases.size(); ++i)
  {
    const caset &c = cases[i];
    if(c.chan.is_nil())
      continue;
    code_blockt step;
    if(c.is_send)
      chan_send_step(c.chan, c.value, c.failed, c.ticket, step);
    else
      chan_recv_step(c.chan, c.value, c.ok, step);
    scope.add(code_ifthenelset{
      and_exprt{not_exprt{commit}, equal_exprt{choice, index(i)}},
      std::move(step)});
  }
  scope.add(atomic_end(location));

  // Complete the communication and run the clause.
  state.jump_targets.push_back(
    {label_object, false, prefix + "break", irep_idt{}});
  if(cases.empty())
  {
    // "a select with only nil channels and no default case blocks
    // forever", as does select {} (block_until above).
  }
  for(std::size_t i = 0; i < cases.size(); ++i)
  {
    const caset &c = cases[i];
    code_blockt clause;
    if(!c.chan.is_nil())
    {
      code_blockt blocking;
      if(c.is_send)
      {
        code_blockt now;
        chan_send_finish(c.chan, c.failed, c.ticket, location, now, false);
        code_blockt later;
        chan_send(c.chan, c.value, location, later, false);
        clause.add(code_ifthenelset{commit, std::move(later), std::move(now)});
      }
      else
      {
        code_blockt later;
        chan_recv(c.chan, c.value, c.ok, location, later, false);
        clause.add(code_ifthenelset{commit, std::move(later)});
        // "If the selected case is a RecvStmt with a short variable
        // declaration or an assignment, the left-hand side expressions are
        // evaluated and the received value (or values) are assigned."
        const irept &comm = go_field(*c.clause, "Comm");
        if(comm.id() == "AssignStmt")
        {
          const auto &lhs = go_list(comm, "Lhs");
          const exprt values[] = {c.value, c.ok};
          for(std::size_t j = 0; j < lhs.size() && j < 2; ++j)
          {
            const irept &target_node = lhs[j];
            if(target_node.id() == "Ident" && target_node.get("Name") == "_")
              continue;
            exprt target;
            if(comm.get("Tok") == ":=")
            {
              typet type = convert_type(
                parse_tree.object(target_node.get("_obj")).get("type"),
                target_node);
              if(dropped(type))
                return;
              target = declare_local(
                target_node.get("_obj"),
                type,
                location_of(target_node),
                clause);
            }
            else
            {
              access_partst parts;
              target = convert_access(target_node, parts);
              if(dropped(target))
                return;
              for(auto &code : parts.operands.statements())
                clause.add(std::move(code));
              for(auto &code : parts.checks.statements())
                clause.add(std::move(code));
            }
            clause.add(code_frontend_assignt{
              target, assign_cast(values[j], target.type())});
          }
        }
      }
    }
    for(const auto &statement : go_list(*c.clause, "Body"))
      convert_statement(statement, clause);
    clause.add(code_gotot{prefix + "break"});
    scope.add(
      code_ifthenelset{equal_exprt{choice, index(i)}, std::move(clause)});
  }
  state.jump_targets.pop_back();
  scope.add(code_labelt{prefix + "break", code_skipt{}});
  dest.add(std::move(scope));
}

void go_convertert::convert_select_modular(
  const irept &stmt,
  code_blockt &dest,
  const irep_idt &label_object)
{
  // With --go-modular, the other goroutines do not run: any case on a
  // channel that is not nil may proceed (the sends do not block, the
  // receives yield what modular_recv yields), and so may the default case.
  const source_locationt location = location_of(stmt);
  const std::string prefix =
    "$select" + std::to_string(state.label_counter++) + "$";
  code_blockt scope;
  struct caset
  {
    const irept *clause;
    const irept *comm = nullptr;
    bool is_send = false;
    exprt chan = nil_exprt{};
    exprt value = nil_exprt{};
    exprt ok = nil_exprt{};
  };
  std::vector<caset> cases;
  // "the channel operands of receive operations and the channel and
  // right-hand-side expressions of send statements are evaluated exactly
  // once, in source order, upon entering the "select" statement"
  for(const auto &clause : go_list(go_field(stmt, "Body"), "List"))
  {
    caset c{&clause};
    const irept &comm = go_field(clause, "Comm");
    if(comm.is_not_nil())
    {
      c.comm = &comm;
      if(comm.id() == "SendStmt")
      {
        c.is_send = true;
        exprt chan = convert_expr(go_field(comm, "Chan"));
        exprt value = convert_expr(go_field(comm, "Value"));
        if(dropped(chan) || dropped(value))
          return;
        c.chan = evaluate_once(chan, location, scope);
        const typet element =
          to_pointer_type(field(c.chan, "buf").type()).base_type();
        c.value = evaluate_once(assign_cast(value, element), location, scope);
      }
      else
      {
        const irept *recv = comm.id() == "ExprStmt"
                              ? &go_field(comm, "X")
                              : &go_list(comm, "Rhs").front();
        while(recv->id() == "ParenExpr")
          recv = &go_field(*recv, "X");
        exprt chan = convert_expr(go_field(*recv, "X"));
        if(dropped(chan))
          return;
        c.chan = evaluate_once(chan, location, scope);
        const typet element =
          to_pointer_type(field(c.chan, "buf").type()).base_type();
        symbol_exprt value = new_temporary(element, location, scope);
        value.add_source_location() = location;
        c.value = value;
        c.ok = new_temporary(bool_typet{}, location, scope);
        // (for modular_recv below)
        c.comm = recv;
      }
    }
    cases.push_back(std::move(c));
  }
  const signedbv_typet index_type{32};
  const symbol_exprt choice = new_temporary(index_type, location, scope);
  scope.add(code_frontend_assignt{
    choice, side_effect_expr_nondett{index_type, location}});
  exprt::operandst allowed;
  for(std::size_t i = 0; i < cases.size(); ++i)
  {
    const exprt is_i = equal_exprt{choice, from_integer(i, index_type)};
    // "communication on nil channels can never proceed"
    allowed.push_back(
      cases[i].chan.is_nil()
        ? is_i
        : exprt{and_exprt{
            is_i,
            notequal_exprt{
              cases[i].chan,
              null_pointer_exprt{to_pointer_type(cases[i].chan.type())}}}});
  }
  // (none: a select {} or one of nil channels only blocks forever)
  scope.add(code_assumet{disjunction(allowed)});
  state.jump_targets.push_back(
    {label_object, false, prefix + "break", irep_idt{}});
  for(std::size_t i = 0; i < cases.size(); ++i)
  {
    const caset &c = cases[i];
    code_blockt clause;
    if(c.is_send)
    {
      check_send_invariant(c.chan, c.value, location, clause);
      modular_send(
        c.chan, sends_after_closes.count(c.comm) != 0, location, clause);
    }
    else if(!c.chan.is_nil())
    {
      modular_recv(
        c.chan,
        c.value,
        c.ok,
        channel_closers.count(channel_element(go_field(*c.comm, "X"))) != 0,
        location,
        clause);
      const irept &comm = go_field(*c.clause, "Comm");
      if(comm.id() == "AssignStmt")
      {
        const auto &lhs = go_list(comm, "Lhs");
        const exprt values[] = {c.value, c.ok};
        for(std::size_t j = 0; j < lhs.size() && j < 2; ++j)
        {
          const irept &target_node = lhs[j];
          if(target_node.id() == "Ident" && target_node.get("Name") == "_")
            continue;
          exprt target;
          if(comm.get("Tok") == ":=")
          {
            typet type = convert_type(
              parse_tree.object(target_node.get("_obj")).get("type"),
              target_node);
            if(dropped(type))
              return;
            target = declare_local(
              target_node.get("_obj"), type, location_of(target_node), clause);
          }
          else
          {
            access_partst parts;
            target = convert_access(target_node, parts);
            if(dropped(target))
              return;
            for(auto &code : parts.operands.statements())
              clause.add(std::move(code));
            for(auto &code : parts.checks.statements())
              clause.add(std::move(code));
          }
          clause.add(code_frontend_assignt{
            target, assign_cast(values[j], target.type())});
        }
      }
    }
    for(const auto &statement : go_list(*c.clause, "Body"))
      convert_statement(statement, clause);
    clause.add(code_gotot{prefix + "break"});
    scope.add(code_ifthenelset{
      equal_exprt{choice, from_integer(i, index_type)}, std::move(clause)});
  }
  state.jump_targets.pop_back();
  scope.add(code_labelt{prefix + "break", code_skipt{}});
  dest.add(std::move(scope));
}
