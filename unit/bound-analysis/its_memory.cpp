/*******************************************************************\

Module: Unit tests for the memory abstraction of the ITS translation

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Unit tests for the memory abstraction of the ITS translation: alias
/// analysis, write summaries and the library table

#include <util/message.h>
#include <util/namespace.h>

#include <goto-programs/goto_model.h>

#include <bound-analysis/its_library.h>
#include <bound-analysis/its_memory.h>
#include <langapi/language_util.h>
#include <testing-utils/get_goto_model_from_c.h>
#include <testing-utils/use_catch.h>

#include <memory>

namespace
{
/// A C program with the analyses of its function \p function.
class fixturet
{
public:
  fixturet(const std::string &code, const irep_idt &function)
    : model(get_goto_model_from_c(code)),
      ns(model.symbol_table),
      facts(its_compute_model_facts(model.goto_functions, model.symbol_table)),
      summaries(model.goto_functions, ns, facts),
      function(function),
      goto_function(model.goto_functions.function_map.at(function)),
      points_to(
        goto_function.body,
        goto_function.parameter_identifiers,
        model.goto_functions,
        ns,
        facts,
        false)
  {
  }

  /// \return the first subexpression of the body of the function that is
  ///   printed as \p text
  exprt find(const std::string &text) const
  {
    exprt result = nil_exprt{};
    for(const auto &instruction : goto_function.body.instructions)
    {
      auto visit = [&](const exprt &e)
      {
        e.visit_pre(
          [&](const exprt &sub)
          {
            if(result.is_nil() && from_expr(ns, function, sub) == text)
              result = sub;
          });
      };
      if(instruction.has_condition())
        visit(instruction.condition());
      instruction.apply(visit);
    }
    INFO(text);
    REQUIRE(result.is_not_nil());
    return its_normalise_lvalue(result, ns);
  }

  /// \return the first instruction assigning to \p lhs, or calling the
  ///   function \p lhs
  const goto_programt::instructiont &instruction(const std::string &lhs) const
  {
    for(const auto &instruction : goto_function.body.instructions)
    {
      if(
        (instruction.is_assign() &&
         from_expr(ns, function, instruction.assign_lhs()) == lhs) ||
        (instruction.is_function_call() &&
         from_expr(ns, function, instruction.call_function()) == lhs))
      {
        return instruction;
      }
    }
    INFO(lhs);
    UNREACHABLE;
  }

  /// Whether the instruction \p writer may modify the location \p location.
  bool may_modify(const std::string &writer, const std::string &location)
  {
    const exprt l = find(location);
    const auto path = its_decompose_lvalue(l, ns);
    REQUIRE(path.has_value());
    bool result = false;
    its_instruction_writes(
      instruction(writer),
      points_to,
      &summaries,
      model.goto_functions,
      ns,
      [&](const its_memory_writet &w)
      { result |= its_may_modify(w, l, *path, points_to, ns); });
    return result;
  }

  goto_modelt model;
  const namespacet ns;
  const its_model_factst facts;
  const its_write_summariest summaries;
  const irep_idt function;
  const goto_functionst::goto_functiont &goto_function;
  const its_points_tot points_to;
};

its_object_roott root(its_object_roott::kindt kind, const irep_idt &id = {})
{
  its_object_roott r;
  r.kind = kind;
  r.identifier = id;
  return r;
}
} // namespace

TEST_CASE("ITS memory: decomposition", "[core][bound-analysis][its-memory]")
{
  fixturet fixture{
    R"(
struct S { int a; int b[4]; };
int f(struct S *s, int *p)
{
  int r = p[0];
  return s->a + s->b[2] + *p + *(p + 1) + r;
}
int main() { return 0; }
)",
    "f"};
  const exprt l = fixture.find("s->b[(signed long int)2]");
  const auto path = its_decompose_lvalue(l, fixture.ns);
  REQUIRE(path.has_value());
  REQUIRE(path->through_pointer);
  REQUIRE(path->steps.size() == 2);
  REQUIRE(path->steps[0].component == "b");
  // the index is normalised to a constant
  REQUIRE(path->steps[1].index.is_constant());
  // p[0] and *p are the same location
  REQUIRE(fixture.find("p[(signed long int)0]") == fixture.find("*p"));
}

TEST_CASE("ITS memory: points-to roots", "[core][bound-analysis][its-memory]")
{
  fixturet fixture{
    R"(
#include <stdlib.h>
struct S { int a; };
int g;
static int sg;
void ext(int *);
void f(struct S *s, int k)
{
  int buf[4];
  int x, y;
  int *q = buf;
  int *r = &x;
  int *h = malloc(16);
  ext(&y);
  q[1] = 0;
  *r = 0;
  *h = 0;
  s->a = 0;
  g = k;
  sg = k;
}
int main() { return 0; }
)",
    "f"};
  const auto &pt = fixture.points_to;
  using kindt = its_object_roott::kindt;
  const auto q = pt.roots(fixture.find("q"));
  REQUIRE(q == its_rootst{root(kindt::SYMBOL, "f::1::buf")});
  const auto h = pt.roots(fixture.find("h"));
  REQUIRE(h.size() == 1);
  REQUIRE(h.begin()->kind == kindt::HEAP);
  REQUIRE(
    pt.roots(fixture.find("s")) == its_rootst{root(kindt::PARAMETER, "f::s")});
  // y escapes (its address is passed to a function that may keep it), x and
  // buf do not
  REQUIRE(pt.escapes(root(kindt::SYMBOL, "f::1::y")));
  REQUIRE(!pt.escapes(root(kindt::SYMBOL, "f::1::x")));
  REQUIRE(!pt.escapes(root(kindt::SYMBOL, "f::1::buf")));
  const auto unknown = its_object_roott::unknown();
  REQUIRE(pt.may_alias(unknown, root(kindt::SYMBOL, "f::1::y")));
  REQUIRE(!pt.may_alias(unknown, root(kindt::SYMBOL, "f::1::x")));
  // a parameter cannot point to an object of this activation
  REQUIRE(!pt.may_alias(
    root(kindt::PARAMETER, "f::s"), root(kindt::SYMBOL, "f::1::y")));
  REQUIRE(!pt.may_alias(root(kindt::PARAMETER, "f::s"), *h.begin()));
  // globals with external linkage may be reached through unknown pointers,
  // file-local ones whose address is never taken may not
  REQUIRE(
    pt.may_alias(root(kindt::PARAMETER, "f::s"), root(kindt::SYMBOL, "g")));
  REQUIRE(!pt.may_alias(unknown, root(kindt::SYMBOL, "sg")));
  // errno only aliases errno
  REQUIRE(!pt.may_alias(unknown, root(kindt::ERRNO)));
  REQUIRE(pt.may_alias(root(kindt::ERRNO), root(kindt::ERRNO)));
}

TEST_CASE(
  "ITS memory: writes and locations",
  "[core][bound-analysis][its-memory]")
{
  fixturet fixture{
    R"(
struct S { int a; int b; short c; struct S *next; };
int *__errno_location(void);
void f(struct S *s, struct S *t, int **pp)
{
  int x;
  int buf[4];
  int *q = buf;
  struct S loc;
  *pp = &x;
  s->a = 1;
  t->a = 2;
  q[1] = 3;
  loc.a = 4;
  **pp = 5;
  *__errno_location() = 0;
  s->next->a = 6;
  int r = s->b + t->b + buf[0] + buf[1] + loc.b + x + s->next->b;
}
int main() { return 0; }
)",
    "f"};
  // the same pointer and different members do not overlap
  REQUIRE(fixture.may_modify("s->a", "s->a"));
  REQUIRE(!fixture.may_modify("s->a", "s->b"));
  // distinct parameters may alias
  REQUIRE(fixture.may_modify("t->a", "s->a"));
  REQUIRE(fixture.may_modify("t->a", "s->b"));
  // a write into a local array modifies that array only; the offset of q
  // within the array is not known, so any element may be written
  REQUIRE(
    fixture.may_modify("q[(signed long int)1]", "buf[(signed long int)1]"));
  REQUIRE(
    fixture.may_modify("q[(signed long int)1]", "buf[(signed long int)0]"));
  REQUIRE(!fixture.may_modify("q[(signed long int)1]", "s->b"));
  // a local struct whose address is not taken is only modified directly
  REQUIRE(fixture.may_modify("loc.a", "loc.a"));
  REQUIRE(!fixture.may_modify("loc.a", "loc.b"));
  REQUIRE(!fixture.may_modify("s->a", "loc.b"));
  // x escaped through *pp, so a write through a pointer read from memory
  // may modify it
  REQUIRE(fixture.may_modify("*(*pp)", "x"));
  REQUIRE(!fixture.may_modify("s->a", "x"));
  // errno does not alias the objects of the program
  REQUIRE(!fixture.may_modify("*return_value___errno_location", "s->b"));
  // a write through a pointer read from memory may modify the object that
  // a parameter points to
  REQUIRE(fixture.may_modify("s->next->a", "s->b"));
  REQUIRE(fixture.may_modify("s->a", "s->next->b"));
}

TEST_CASE(
  "ITS memory: write summaries of callees",
  "[core][bound-analysis][its-memory]")
{
  fixturet fixture{
    R"(
struct S { int a; int b; struct S *next; };
int g1, g2;
static int sg, sg2, sb;
void set_a(struct S *t) { t->a = 0; }
void set_next_a(struct S *t) { t->next->a = 0; }
void bump(void) { sb++; }
void walk(struct S *t) { while(t) { t->b = 0; t = t->next; } }
void rec(struct S *t, int n) { if(n > 0) { t->a = n; rec(t, n - 1); } }
void visible(void) { sg = 1; }
void ext(void);
void f(struct S *s)
{
  set_a(s);
  set_next_a(s);
  bump();
  walk(s);
  rec(s, 3);
  ext();
  int r = s->a + s->b + g1 + g2 + sg + sg2 + sb;
}
int main() { return 0; }
)",
    "f"};
  // the callee writes t->a only
  const auto *summary = fixture.summaries.find("set_a");
  REQUIRE(summary != nullptr);
  REQUIRE(!summary->unknown);
  REQUIRE(summary->parameter_lvalues.at(0).size() == 1);
  REQUIRE(fixture.may_modify("set_a", "s->a"));
  REQUIRE(!fixture.may_modify("set_a", "s->b"));
  // s may point to a global with external linkage, but not to one that is
  // file-local and whose address is not taken
  REQUIRE(fixture.may_modify("set_a", "g1"));
  REQUIRE(!fixture.may_modify("set_a", "sg2"));
  // writes through a pointer read from memory are unknown
  REQUIRE(fixture.summaries.find("set_next_a")->unknown);
  REQUIRE(fixture.may_modify("set_next_a", "s->b"));
  // a file-local global written by the callee; no pointer can point to it
  REQUIRE(fixture.may_modify("bump", "sb"));
  REQUIRE(!fixture.may_modify("bump", "g2"));
  REQUIRE(!fixture.may_modify("bump", "s->a"));
  // the parameter is reassigned: anywhere in its object, and unknown
  REQUIRE(fixture.summaries.find("walk")->parameter_objects.count(0) == 1);
  REQUIRE(fixture.may_modify("walk", "s->b"));
  // recursion terminates, and the summary is precise
  REQUIRE(!fixture.summaries.find("rec")->unknown);
  REQUIRE(fixture.may_modify("rec", "s->a"));
  REQUIRE(!fixture.may_modify("rec", "s->b"));
  // an unknown function may write globals with external linkage, and call
  // back into visible functions of the model, which write sg
  REQUIRE(fixture.may_modify("ext", "g2"));
  REQUIRE(fixture.may_modify("ext", "sg"));
  REQUIRE(!fixture.may_modify("ext", "sg2"));
  REQUIRE(fixture.summaries.callback_globals().count("sg") == 1);
}

TEST_CASE("ITS memory: library functions", "[core][bound-analysis][its-memory]")
{
  fixturet fixture{
    R"(
#include <string.h>
#include <stdio.h>
struct S { int a; char buf[8]; };
void f(struct S *s, char *p, char *d, FILE *fp, int *n)
{
  int len = strlen(p);
  memcpy(d, p, 4);
  memset(s->buf, 0, 8);
  printf("%d\n", len);
  printf(p, n);
  fputs(p, fp);
  int r = s->a + s->buf[1] + *n + d[0] + *fp->_IO_read_ptr;
}
int main() { return 0; }
)",
    "f"};
  REQUIRE(!fixture.may_modify("strlen", "s->a"));
  REQUIRE(!fixture.may_modify("strlen", "d[(signed long int)0]"));
  // memcpy writes the object of its destination, which may be anything a
  // parameter points to
  REQUIRE(fixture.may_modify("memcpy", "d[(signed long int)0]"));
  REQUIRE(fixture.may_modify("memcpy", "s->a"));
  // the object of s->buf is s's object
  REQUIRE(fixture.may_modify("memset", "s->a"));
  // printf writes through its arguments only with "%n"
  REQUIRE(!fixture.may_modify("printf", "s->a"));
  // FILE objects are only written by stream functions
  REQUIRE(fixture.may_modify("fputs", "fp->_IO_read_ptr"));
  REQUIRE(!fixture.may_modify("fputs", "s->a"));

  const auto memcpy_effects = its_library_effects("__builtin___memcpy_chk");
  REQUIRE(memcpy_effects.has_value());
  REQUIRE(memcpy_effects->written_arguments == std::set<std::size_t>{0});
  const auto chk = its_library_effects("__printf_chk");
  REQUIRE(chk.has_value());
  REQUIRE(chk->printf_format == std::size_t{1});
  REQUIRE(its_library_effects("__isoc99_sscanf")->written_arguments_from);
  REQUIRE(!its_library_effects("frobnicate").has_value());
}
