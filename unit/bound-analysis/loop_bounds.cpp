/*******************************************************************\

Module: Unit tests for loop bounds of GOTO functions

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Unit tests for loop bounds of GOTO functions: the C examples of
/// loopus-spec Sect. 5.1 end to end, and the programmatic interface

#include <util/arith_tools.h>
#include <util/bitvector_types.h>
#include <util/json.h>
#include <util/message.h>
#include <util/namespace.h>
#include <util/pointer_expr.h>
#include <util/replace_symbol.h>
#include <util/simplify_expr.h>
#include <util/std_expr.h>

#include <bound-analysis/loop_bounds.h>
#include <testing-utils/get_goto_model_from_c.h>
#include <testing-utils/use_catch.h>

#include <algorithm>
#include <sstream>

static const char *examples = R"(
_Bool nondet_bool(void);
typedef unsigned int uint;

void tarjan(uint n)
{
  uint i = n, j = 0;
  while(i > 0)
  {
    i--;
    j++;
    while(j > 0 && nondet_bool())
      j--;
  }
}

void twoSCCs(uint n, uint m1, uint m2)
{
  int y = n;
  int x;
  if(nondet_bool())
    x = m1;
  else
    x = m2;
  while(y > 0)
  {
    y--;
    x = x + 2;
  }
  int z = x;
  while(z > 0)
    z--;
}

void xnuSimple(uint n)
{
  int x = n;
  int r = 0;
  while(x > 0)
  {
    x = x - 1;
    r = r + 1;
    if(nondet_bool())
    {
      int p = r;
      while(p > 0)
        p--;
      r = 0;
    }
  }
}

void fig3_7(uint n)
{
  int x = n;
  int r = n;
  while(x > 0)
  {
    x = x - 1;
    if(nondet_bool())
    {
      int p = r;
      while(p > 0)
        p--;
      r = 0;
    }
  }
}

void xnu(int len)
{
  int beg = 0, end = 0, i = 0;
  while(i < len)
  {
    i++;
    if(nondet_bool())
      end = i;
    if(nondet_bool())
    {
      int k = beg;
      while(k < end)
        k++;
      end = i;
      beg = end;
    }
    else if(nondet_bool())
    {
      end = i;
      beg = end;
    }
  }
}

void s_SFD_process(uint n)
{
  uint p = n;
  uint m = 0;
  while(p > 0)
  {
    p--;
    if(nondet_bool())
      m++;
    else if(m > 0)
    {
      do
      {
        m--;
      } while(m > 0 && nondet_bool());
      p++;
    }
  }
}

void fig1_5(int n)
{
  int i = n;
  int x = n + 1;
  while(i > 0)
  {
    x--;
    while(x > 0 && nondet_bool())
      x--;
    x++;
    i--;
  }
}

void unknown_start(int *p, int k)
{
  int n = p[k];
  for(int i = 0; i < n; i++)
    ;
}

int main()
{
  return 0;
}
)";

/// The bound of the loop whose header is on \p line.
static const loop_boundt &loop_at(const function_boundst &result, unsigned line)
{
  for(const auto &loop : result.loops)
  {
    if(loop.source_location.get_line() == std::to_string(line))
      return loop;
  }
  UNREACHABLE;
}

TEST_CASE(
  "Loop bounds of the examples of loopus-spec Sect. 5.1",
  "[core][bound-analysis][loop-bounds]")
{
  const goto_modelt goto_model = get_goto_model_from_c(examples);
  null_message_handlert message_handler;
  loop_bound_analysist analysis{goto_model, {}, message_handler};

  SECTION("E1 tarjan: 2n, as [T] Table 3.1")
  {
    const function_boundst &r = analysis.analyse("tarjan");
    REQUIRE(r.error.empty());
    REQUIRE(r.loops.size() == 2);
    REQUIRE(loop_at(r, 8).bound.to_string() == "n");
    REQUIRE(loop_at(r, 12).bound.to_string() == "n");
    REQUIRE(r.cost.to_string() == "2 * n");
    REQUIRE(complexity_class(r.cost) == "O(n)");
    // j++ needs no unsigned wrap-around
    REQUIRE(r.assumptions.size() == 1);
    REQUIRE(r.assumptions.front().category == "unsigned overflow");
    REQUIRE(
      r.assumptions.front().description.find("j <= 4294967294") !=
      std::string::npos);
  }

  SECTION("E2 twoSCCs: max(m1, m2) + 2n, as [T] Table 3.3")
  {
    const function_boundst &r = analysis.analyse("twoSCCs");
    REQUIRE(loop_at(r, 25).bound.to_string() == "n");
    REQUIRE(loop_at(r, 31).bound.to_string() == "2 * n + max(m1, m2)");
  }

  SECTION("E3 xnuSimple: linear with reset chains ([T] Table 3.6: n)")
  {
    const function_boundst &r = analysis.analyse("xnuSimple");
    REQUIRE(loop_at(r, 39).bound.to_string() == "n");
    // the last-iteration offsets of large-block encoding cost precision
    REQUIRE(loop_at(r, 46).bound.to_string() == "2 * n + min(n, 1)");
    REQUIRE(complexity_class(r.cost) == "O(n)");
  }

  SECTION("E4 Fig. 3.7: n, as [T] Table 3.5")
  {
    const function_boundst &r = analysis.analyse("fig3_7");
    REQUIRE(loop_at(r, 57).bound.to_string() == "n");
    REQUIRE(loop_at(r, 63).bound.to_string() == "n");
  }

  SECTION("E5 xnu: linear ([T] Table 3.9: max(len, 0) per loop)")
  {
    const function_boundst &r = analysis.analyse("xnu");
    REQUIRE(loop_at(r, 73).bound.to_string() == "max(len, 0)");
    REQUIRE(complexity_class(loop_at(r, 81).bound) == "O(n)");
    REQUIRE(complexity_class(r.cost) == "O(n)");
  }

  SECTION("E6 s_SFD_process: linear with path-sensitive bounds ([T] 2n)")
  {
    const function_boundst &r = analysis.analyse("s_SFD_process");
    REQUIRE(r.loops.size() == 2);
    REQUIRE(loop_at(r, 98).bound.to_string() == "4 * n");
    // the do-while loop
    const loop_boundt &inner =
      &r.loops.front() == &loop_at(r, 98) ? r.loops.back() : r.loops.front();
    REQUIRE(inner.bound.to_string() == "n");
  }

  SECTION("E7 Fig. 1.5: linear ([T] p. 17: n for the inner loop)")
  {
    const function_boundst &r = analysis.analyse("fig1_5");
    REQUIRE(loop_at(r, 118).bound.to_string() == "max(n, 0)");
    REQUIRE(loop_at(r, 121).bound.to_string() == "2 * max(n, 0) + 1");
  }

  SECTION("A bound over values at loop entry")
  {
    // n is read through a pointer at a variable offset, so the loop has no
    // bound over the function's inputs, but one per entry of the loop
    const function_boundst &r = analysis.analyse("unknown_start");
    REQUIRE(r.loops.size() == 1);
    const loop_boundt &loop = r.loops.front();
    REQUIRE_FALSE(loop.is_bounded());
    REQUIRE(loop.reason.find("no local bound") != std::string::npos);
    REQUIRE(loop.losses.at("pointer") == 1);
    REQUIRE(loop.per_entry_bound.has_value());
    REQUIRE(loop.per_entry_bound->to_string() == "max(n - i, 0)");
    REQUIRE(loop.per_entry_symbols.at("max(n - i, 0)").norm == "n - i");
  }
}

TEST_CASE(
  "Loop bounds for complete runs only",
  "[core][bound-analysis][loop-bounds]")
{
  const goto_modelt goto_model = get_goto_model_from_c(examples);
  null_message_handlert message_handler;
  loop_bound_optionst options;
  options.complete_runs_only = true;
  loop_bound_analysist analysis{goto_model, options, message_handler};
  const function_boundst &r = analysis.analyse("tarjan");
  REQUIRE(r.cost.to_string() == "2 * n");
  REQUIRE(std::any_of(
    r.assumptions.begin(),
    r.assumptions.end(),
    [](const bound_assumptiont &a)
    { return a.kind == bound_assumptiont::kindt::COMPLETE_RUNS; }));
}

TEST_CASE(
  "Trip counts of loops by GOTO instruction",
  "[core][bound-analysis][loop-bounds]")
{
  const goto_modelt goto_model = get_goto_model_from_c(examples);
  const namespacet ns{goto_model.symbol_table};
  null_message_handlert message_handler;
  loop_bound_analysist analysis{goto_model, {}, message_handler};

  const goto_programt &body =
    goto_model.goto_functions.function_map.at("tarjan").body;
  std::vector<goto_programt::const_targett> backward_jumps;
  for(auto it = body.instructions.begin(); it != body.instructions.end(); ++it)
  {
    if(it->is_backwards_goto())
      backward_jumps.push_back(it);
  }
  REQUIRE(backward_jumps.size() == 2);

  for(const auto &jump : backward_jumps)
  {
    // the header and the backward jump name the same loop
    const loop_boundt *by_header =
      analysis.loop_bound("tarjan", jump->get_target());
    const loop_boundt *by_jump = analysis.loop_bound("tarjan", jump);
    REQUIRE(by_header != nullptr);
    REQUIRE(by_header == by_jump);
    REQUIRE(by_header->is_bounded());
    REQUIRE(by_header->loop_ids.size() == 1);
    REQUIRE(
      by_header->loop_ids.front() == goto_programt::loop_id("tarjan", *jump));
  }
  // not a loop header
  REQUIRE(analysis.loop_bound("tarjan", body.instructions.begin()) == nullptr);

  // the bound as an expression over the parameter, evaluated for n = 5
  const loop_boundt *loop =
    analysis.loop_bound("tarjan", backward_jumps.front());
  const auto expr =
    bound_to_expr(loop->bound, analysis.analyse("tarjan").symbols);
  REQUIRE(expr.has_value());
  replace_symbolt replace;
  const symbolt &n = ns.lookup("tarjan::n");
  replace.insert(n.symbol_expr(), from_integer(5, n.type));
  exprt value = *expr;
  replace(value);
  REQUIRE(numeric_cast<mp_integer>(simplify_expr(value, ns)) == mp_integer{5});
  // no expression for an unknown bound
  REQUIRE_FALSE(bound_to_expr(bound_exprt::infinity(), {}).has_value());
}

static const char *memory_examples = R"(
struct buffer
{
  int n;
  int *data;
};

unsigned long length(const char *s)
{
  const char *p = s;
  while(*p != 0)
    p++;
  return p - s;
}

int sum(struct buffer *b)
{
  int total = 0;
  for(int i = 0; i < b->n; i++)
    total += b->data[i];
  return total;
}

void clear(int *a, int *end)
{
  for(int *p = a; p < end; p++)
    *p = 0;
}

void zero(int *count, int *dst)
{
  for(int i = 0; i < *count; i++)
    dst[i] = 0;
}

int main()
{
  return 0;
}
)";

/// Whether \p loop lists an assumption of category \p category.
static bool has_assumption(const loop_boundt &loop, const std::string &category)
{
  return std::any_of(
    loop.assumptions.begin(),
    loop.assumptions.end(),
    [&category](const bound_assumptiont &a)
    {
      return a.kind == bound_assumptiont::kindt::MEMORY &&
             a.category == category;
    });
}

TEST_CASE(
  "Loop bounds with the memory abstraction",
  "[core][bound-analysis][loop-bounds]")
{
  const goto_modelt goto_model = get_goto_model_from_c(memory_examples);
  null_message_handlert message_handler;

  SECTION("Sound mode")
  {
    loop_bound_analysist analysis{goto_model, {}, message_handler};

    // a scan to the terminating zero is bounded by the distance of the
    // pointer from its terminator; that bound has no C expression
    const function_boundst &l = analysis.analyse("length");
    REQUIRE(l.loops.size() == 1);
    const loop_boundt &scan = l.loops.front();
    REQUIRE(scan.bound.to_string() == "max(-s + term(s), 0)");
    REQUIRE(has_assumption(scan, "valid pointer"));
    REQUIRE_FALSE(has_assumption(scan, "no alias"));
    REQUIRE_FALSE(has_assumption(scan, "strict aliasing"));
    REQUIRE_FALSE(bound_to_expr(scan.bound, l.symbols).has_value());

    // a counter bounded by a field read through a parameter; its expression
    // is the field
    const function_boundst &s = analysis.analyse("sum");
    REQUIRE(s.loops.size() == 1);
    const loop_boundt &field = s.loops.front();
    REQUIRE(field.bound.to_string() == "max(b->n, 0)");
    REQUIRE(has_assumption(field, "valid pointer"));
    const auto expr = bound_to_expr(field.bound, s.symbols);
    REQUIRE(expr.has_value());
    bool mentions_field = false;
    expr->visit_pre(
      [&mentions_field](const exprt &e)
      {
        if(e.id() == ID_member && to_member_expr(e).get_component_name() == "n")
          mentions_field = true;
      });
    REQUIRE(mentions_field);

    // pointers are addresses: (end - a) / sizeof(int) iterations
    const function_boundst &c = analysis.analyse("clear");
    REQUIRE(c.loops.size() == 1);
    REQUIRE(
      c.loops.front().bound.to_string() == "floor((max(-a + end, 0) + 3) / 4)");
    REQUIRE(has_assumption(c.loops.front(), "valid pointer"));

    // the write through dst may modify *count
    const function_boundst &z = analysis.analyse("zero");
    REQUIRE(z.loops.size() == 1);
    const loop_boundt &unbounded = z.loops.front();
    REQUIRE_FALSE(unbounded.is_bounded());
    REQUIRE(unbounded.control_losses.size() == 1);
    REQUIRE(
      unbounded.control_losses.front().kind ==
      its_reasont::kindt::MEMORY_WRITE);
    REQUIRE_FALSE(has_assumption(unbounded, "no alias"));
  }

  SECTION("Optimistic no-alias assumption")
  {
    loop_bound_optionst options;
    options.its.assume_no_alias = true;
    loop_bound_analysist analysis{goto_model, options, message_handler};
    const function_boundst &z = analysis.analyse("zero");
    REQUIRE(z.loops.size() == 1);
    REQUIRE(z.loops.front().bound.to_string() == "max(*count, 0)");
    REQUIRE(has_assumption(z.loops.front(), "no alias"));
    REQUIRE(z.loops.front().control_losses.empty());
  }
}

TEST_CASE("Loop bounds as text and JSON", "[core][bound-analysis][loop-bounds]")
{
  const goto_modelt goto_model = get_goto_model_from_c(examples);
  null_message_handlert message_handler;
  loop_bound_analysist analysis{goto_model, {}, message_handler};
  const function_boundst &r = analysis.analyse("xnu");

  std::ostringstream text;
  output_function_bounds(text, r);
  REQUIRE(
    text.str().find("Loop bounds of function xnu\n") != std::string::npos);
  REQUIRE(
    text.str().find("    bound: max(len, 0) [O(n)]\n") != std::string::npos);
  REQUIRE(
    text.str().find("signed overflow: i <= 2147483646") != std::string::npos);

  const json_objectt json = to_json(r);
  REQUIRE(json["function"].value == "xnu");
  REQUIRE(json["analysed"].is_true());
  REQUIRE(json["loops"].is_array());
  REQUIRE(to_json_array(json["loops"]).size() == 2);
  const json_objectt &loop =
    to_json_object(*to_json_array(json["loops"]).begin());
  REQUIRE(loop["bounded"].is_true());
  REQUIRE(loop["class"].value == "O(n)");
  REQUIRE(loop["loopIds"].is_array());
  REQUIRE(loop["perEntry"].is_object());
  REQUIRE(json["cost"]["class"].value == "O(n)");
  REQUIRE(json["assumptions"].is_array());
}
