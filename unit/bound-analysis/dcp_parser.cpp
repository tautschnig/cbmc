/*******************************************************************\

Module: Unit tests for difference constraint programs and their parser

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Unit tests for difference constraint programs and their parser

#include <util/message.h>

#include <bound-analysis/dcp_parser.h>
#include <testing-utils/use_catch.h>

#include "dcp_test_utils.h"

#include <sstream>

// [T] Fig. 3.1 (c), p. 38: Example tarjan
static const char *const tarjan = R"(
var i j
const n
entry lb
exit le
t0: lb -> l1 { i' <= n, j' <= 0 }
t1: l1 -> l2 { i' <= i - 1, j' <= j + 1 }
t2: l2 -> l2 { i' <= i, j' <= j - 1 }
t3: l2 -> l1 { i' <= i, j' <= j }
t4: l1 -> le { }
)";

TEST_CASE("DCP parser reads tarjan", "[core][bound-analysis]")
{
  const dcpt dcp = parse_test_dcp(tarjan);

  REQUIRE(dcp.number_of_locations() == 4);
  REQUIRE(dcp.transitions().size() == 5);
  REQUIRE(dcp.location_name(dcp.entry()) == "lb");
  REQUIRE(dcp.location_name(dcp.exit()) == "le");

  const dcp_atomt i = atom(dcp, "i");
  const dcp_atomt j = atom(dcp, "j");
  const dcp_atomt n = atom(dcp, "n");
  const dcp_atomt zero = atom(dcp, "0");
  REQUIRE(dcp.is_variable(i));
  REQUIRE(dcp.is_variable(j));
  REQUIRE(dcp.atom(n).kind == dcp_atom_infot::kindt::SYMBOLIC_CONSTANT);
  REQUIRE(dcp.atom(zero).kind == dcp_atom_infot::kindt::LITERAL);
  REQUIRE(dcp.atom_expr(zero).is_zero());

  const auto &t1 = dcp.transition(transition(dcp, "t1"));
  REQUIRE(t1.constraints.size() == 2);
  REQUIRE(dcp.to_string(t1.constraints[0]) == "i' <= i - 1");
  REQUIRE(dcp.to_string(t1.constraints[1]) == "j' <= j + 1");

  // [T] Def. 6: def(l2) = {i, j} plus constants; use(l2) = {i, j}
  const std::set<dcp_atomt> def_l2 = dcp.defined_at(location(dcp, "l2"));
  REQUIRE(def_l2.count(i) == 1);
  REQUIRE(def_l2.count(j) == 1);
  REQUIRE(def_l2.count(n) == 1);
  REQUIRE(dcp.used_at(location(dcp, "l2")) == std::set<dcp_atomt>{i, j});
  // only constants are used on transitions leaving the entry
  REQUIRE(dcp.used_at(dcp.entry()) == std::set<dcp_atomt>{n, zero});

  const dcp_updatest updates{dcp};
  REQUIRE(updates.resets(j).size() == 1);
  REQUIRE(updates.resets(j)[0].atom == zero);
  REQUIRE(updates.increments(j).size() == 1);
  REQUIRE(updates.decrements(j).size() == 1);
  REQUIRE(updates.decrements(i).size() == 1);
  // i' <= i is neither a reset, nor an increment, nor a decrement
  REQUIRE(updates.increments(i).empty());
}

TEST_CASE("DCP output round trip", "[core][bound-analysis]")
{
  const dcpt dcp = parse_test_dcp(tarjan);
  std::ostringstream out;
  dcp.output(out);
  const std::string printed = out.str();
  REQUIRE(
    printed ==
    "var i j\n"
    "const n\n"
    "entry lb\n"
    "exit le\n"
    "t0: lb -> l1 { i' <= n, j' <= 0 }\n"
    "t1: l1 -> l2 { i' <= i - 1, j' <= j + 1 }\n"
    "t2: l2 -> l2 { i' <= i, j' <= j - 1 }\n"
    "t3: l2 -> l1 { i' <= i, j' <= j }\n"
    "t4: l1 -> le {}\n");

  const dcpt reparsed = parse_test_dcp(printed);
  std::ostringstream out2;
  reparsed.output(out2);
  REQUIRE(out2.str() == printed);
}

TEST_CASE("DCP parser extended syntax", "[core][bound-analysis]")
{
  // bracketed names, literal plus offset, symbolic increments
  const dcpt dcp = parse_test_dcp(R"(
var [i+1] i   # names as in [T] Fig. 4.2
const n c
entry lb
exit le
t0: lb -> l1 { [i+1]' <= 0 + 1, i' <= 0 }
t1: l1 -> l1 { [i+1]' <= [i+1] + 1, i' <= i + c }
t2: l1 -> le {}
)");

  const auto &t0 = dcp.transition(transition(dcp, "t0"));
  REQUIRE(dcp.to_string(t0.constraints[0]) == "[i+1]' <= 0 + 1");
  const auto &t1 = dcp.transition(transition(dcp, "t1"));
  REQUIRE(t1.constraints[1].symbolic_offset == atom(dcp, "c"));
  REQUIRE(dcp.to_string(t1.constraints[1]) == "i' <= i + c");

  const dcp_updatest updates{dcp};
  REQUIRE(updates.increments(atom(dcp, "i")).size() == 1);
  REQUIRE(
    updates.offset_expr(updates.increments(atom(dcp, "i"))[0]) ==
    bound_exprt::symbol("c"));
}

/// \return the error message of parsing \p text, which must fail
static std::string parse_error(const std::string &text)
{
  std::ostringstream errors;
  stream_message_handlert message_handler{errors};
  REQUIRE_FALSE(parse_dcp(text, message_handler).has_value());
  return errors.str();
}

TEST_CASE("DCP parser errors", "[core][bound-analysis]")
{
  REQUIRE_THAT(
    parse_error("var x\nt: a -> b { y' <= x }\n"),
    Catch::Matchers::Contains("line 2: 'y' is not a declared variable"));
  REQUIRE_THAT(
    parse_error("var x\nconst n\nt: a -> b { n' <= x }\n"),
    Catch::Matchers::Contains("'n' is not a declared variable"));
  REQUIRE_THAT(
    parse_error("var x\nt: a -> b { x' <= y }\n"),
    Catch::Matchers::Contains("'y' is not declared"));
  REQUIRE_THAT(
    parse_error("var x x\n"), Catch::Matchers::Contains("declared twice"));
  REQUIRE_THAT(
    parse_error("var x\nt: a -> b { x' <= x }\nt: a -> b {}\n"),
    Catch::Matchers::Contains("transition 't' is declared twice"));
  REQUIRE_THAT(
    parse_error("var x\nconst c\nt: a -> b { x' <= x + c + 1 }\n"),
    Catch::Matchers::Contains("cannot be combined"));
  REQUIRE_THAT(
    parse_error("var x\nt: a -> b { x' <= x - x }\n"),
    Catch::Matchers::Contains("single declared symbolic constant"));
  REQUIRE_THAT(
    parse_error("var x\nt: a -> b { x' <= x ; }\n"),
    Catch::Matchers::Contains("unexpected character ';'"));
  REQUIRE_THAT(
    parse_error("loop l1\n"),
    Catch::Matchers::Contains("unknown declaration 'loop'"));
}

TEST_CASE("DCP well-formedness checks", "[core][bound-analysis]")
{
  null_message_handlert message_handler;

  SECTION("fan-in freedom ([T] Def. 4)")
  {
    const auto dcp = parse_dcp(
      "var x\nconst n\nentry lb\nexit le\n"
      "t0: lb -> le { x' <= n, x' <= 0 }\n",
      message_handler);
    REQUIRE(dcp.has_value());
    REQUIRE(
      dcp->check_well_formed() ==
      std::vector<std::string>{"transition t0 has several constraints for x"});
  }

  SECTION("well-definedness ([T] Def. 6)")
  {
    // x is defined at l1 on t0 but not on t2, and used on t1
    const auto dcp = parse_dcp(
      "var x y\nconst n\nentry lb\nexit le\n"
      "t0: lb -> l1 { x' <= n, y' <= n }\n"
      "t1: l1 -> l1 { x' <= x - 1, y' <= y }\n"
      "t2: l1 -> l1 { y' <= y - 1 }\n"
      "t3: l1 -> le { }\n",
      message_handler);
    REQUIRE(dcp.has_value());
    REQUIRE(
      dcp->check_well_formed() ==
      std::vector<std::string>{"x is used but not defined at l1"});
  }

  SECTION("entry without incoming transitions")
  {
    const auto dcp = parse_dcp(
      "var x\nentry lb\nexit le\nt0: lb -> lb { x' <= 0 }\n", message_handler);
    REQUIRE(dcp.has_value());
    REQUIRE(
      dcp->check_well_formed() ==
      std::vector<std::string>{"entry location lb has incoming transitions"});
  }

  SECTION("missing entry and exit")
  {
    const auto dcp = parse_dcp("var x\n", message_handler);
    REQUIRE(dcp.has_value());
    REQUIRE(dcp->check_well_formed().size() == 2);
  }
}
