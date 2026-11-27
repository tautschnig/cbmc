/*******************************************************************\

Module: Unit tests for reset graphs, reset chains and renaming

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Unit tests for reset graphs, reset chains and variable renaming

#include <bound-analysis/dcp_renaming.h>
#include <bound-analysis/reset_graph.h>
#include <testing-utils/use_catch.h>

#include "dcp_test_utils.h"
#include "paper_dcps.h"

#include <sstream>

/// Renders a reset chain as in [T], e.g. "0 -t4-> r -t2-> p".
static std::string chain_to_string(const dcpt &dcp, const reset_chaint &chain)
{
  std::ostringstream out;
  out << dcp.atom(chain.in()).name;
  for(const auto &edge : chain.edges)
    out << " -" << dcp.transition(edge.transition).name << "-> "
        << dcp.atom(edge.to).name;
  return out.str();
}

static std::set<std::string>
optimal_chains(const dcpt &dcp, const std::string &variable)
{
  const dcp_updatest updates{dcp};
  const reset_grapht graph{dcp};
  std::set<std::string> result;
  for(const auto &chain :
      optimal_reset_chains(dcp, updates, graph, atom(dcp, variable)))
  {
    result.insert(chain_to_string(dcp, chain));
  }
  return result;
}

TEST_CASE("Reset chains of Fig. 3.7", "[core][bound-analysis]")
{
  // [T] p. 53: R̄([p]) = {[0] -τ4-> [r] -τ2-> [p], [n] -τ0-> [r] -τ2-> [p]}
  const dcpt dcp = parse_test_dcp(paper_dcpst::reset_chain_example);
  const reset_grapht graph{dcp};
  REQUIRE(graph.is_dag());
  REQUIRE(graph.is_forest());
  REQUIRE(
    optimal_chains(dcp, "p") ==
    std::set<std::string>{"0 -t4-> r -t2-> p", "n -t0-> r -t2-> p"});
  REQUIRE(optimal_chains(dcp, "x") == std::set<std::string>{"n -t0-> x"});

  // with a limit, the enumeration stops and reports that it is incomplete
  const dcp_updatest updates{dcp};
  bool complete = true;
  optimal_reset_chains(dcp, updates, graph, atom(dcp, "p"), 1, &complete);
  REQUIRE_FALSE(complete);
  optimal_reset_chains(dcp, updates, graph, atom(dcp, "p"), 2, &complete);
  REQUIRE(complete);
}

TEST_CASE("Unsound reset chains are not extended", "[core][bound-analysis]")
{
  // [T] p. 54: if r is not reset to 0 on τ4, then [r] -τ2-> [p] is optimal
  // because r is not reset between two executions of τ2
  dcpt dcp = parse_test_dcp(R"(
var x r p
const n
entry lb
exit le
t0: lb -> l1 { x' <= n, r' <= n }
t1: l1 -> l2 { x' <= x - 1, r' <= r }
t2: l2 -> l3 { x' <= x, r' <= r, p' <= r }
t3: l3 -> l3 { x' <= x, r' <= r, p' <= p - 1 }
t4: l3 -> l4 { x' <= x, r' <= r }
t5: l2 -> l4 { x' <= x, r' <= r }
t6: l4 -> l1 { x' <= x, r' <= r }
tx: l1 -> le { }
)");
  REQUIRE(optimal_chains(dcp, "p") == std::set<std::string>{"r -t2-> p"});
}

TEST_CASE("Reset chains and the empty path", "[core][bound-analysis]")
{
  // loopus-spec Q7: if the target of τ1 is the source of τ_i, the empty path
  // does not reset a_i, so the chain is not extended. Here τ1 = t1 is a
  // self loop resetting p to r: between two executions of t1, r is not
  // reset, so 0 -t0-> r -t1-> p would be unsound.
  const dcpt dcp = parse_test_dcp(R"(
var r p
const n
entry lb
exit le
t0: lb -> l1 { r' <= 0, p' <= 0 }
t1: l1 -> l1 { r' <= r + 1, p' <= r }
t2: l1 -> le { }
)");
  REQUIRE(
    optimal_chains(dcp, "p") ==
    std::set<std::string>{"0 -t0-> p", "r -t1-> p"});
}

TEST_CASE("Reset DAG of Fig. 3.9", "[core][bound-analysis]")
{
  // [T] Table 3.8, p. 59: R̄([p]) = {κ1, κ2, κ3}; two paths from [r] to [p]
  const dcpt dcp = parse_test_dcp(paper_dcpst::reset_dag);
  const reset_grapht graph{dcp};
  REQUIRE(graph.is_dag());
  REQUIRE_FALSE(graph.is_forest());
  REQUIRE(
    optimal_chains(dcp, "p") ==
    std::set<std::string>{
      "0 -t0-> p", "0 -t1-> r -t7-> p", "0 -t1-> r -t5-> p"});
  REQUIRE(graph.number_of_paths(atom(dcp, "r"), atom(dcp, "p")) == 2);
  REQUIRE(graph.number_of_paths(atom(dcp, "p"), atom(dcp, "p")) == 1);
  REQUIRE(graph.number_of_paths(atom(dcp, "x"), atom(dcp, "p")) == 0);
}

TEST_CASE("Reset forest of xnu", "[core][bound-analysis]")
{
  // [T] Table 3.9 and Fig. 3.13, p. 64: six optimal chains ending in p
  const dcpt dcp = parse_test_dcp(paper_dcpst::xnu);
  const reset_grapht graph{dcp};
  REQUIRE(graph.is_forest());
  REQUIRE(
    optimal_chains(dcp, "p") == std::set<std::string>{
                                  "0 -t0-> r -t2a-> q -t3a-> p",
                                  "0 -t3c-> r -t2a-> q -t3a-> p",
                                  "0 -t5-> r -t2a-> q -t3a-> p",
                                  "0 -t0-> q -t3a-> p",
                                  "0 -t3c-> q -t3a-> p",
                                  "0 -t5-> q -t3a-> p"});
}

/// Prints a DCP in the textual format.
static std::string to_string(const dcpt &dcp)
{
  std::ostringstream out;
  dcp.output(out);
  return out.str();
}

TEST_CASE("Variable renaming", "[core][bound-analysis]")
{
  SECTION("Fig. 3.6: flow sensitivity")
  {
    // [T] Fig. 3.6 (b), p. 50: z at l1 and l2 become z1 and z2
    const dcpt dcp = parse_test_dcp(paper_dcpst::flow_sensitivity);
    const dcp_renaming_resultt renamed = rename_variables(dcp);
    REQUIRE(renamed.stratifiable);
    REQUIRE(renamed.dcp.check_well_formed().empty());
    REQUIRE(
      to_string(renamed.dcp) ==
      "var z@l1 z@l2 y@l1 y@l2\n"
      "const n\n"
      "entry lb\n"
      "exit le\n"
      "t0: lb -> l1 { z@l1' <= n, y@l1' <= n }\n"
      "t1: l1 -> l1 { z@l1' <= z@l1 - 1, y@l1' <= y@l1 }\n"
      "t2: l1 -> l2 { z@l2' <= z@l1, y@l2' <= y@l1 }\n"
      "t3: l2 -> l2 { z@l2' <= z@l2 + 1, y@l2' <= y@l2 - 1 }\n"
      "tx: l2 -> le {}\n");
  }

  SECTION("Fig. 3.10: cyclic reset graph becomes acyclic")
  {
    // [T] Fig. 3.10 (d), p. 60: ς(x, l1) = ς(y, l2) = z
    const dcpt dcp = parse_test_dcp(paper_dcpst::cyclic_reset_graph);
    REQUIRE_FALSE(reset_grapht{dcp}.is_dag());
    const dcp_renaming_resultt renamed = rename_variables(dcp);
    REQUIRE(renamed.stratifiable);
    REQUIRE(reset_grapht{renamed.dcp}.is_dag());
    REQUIRE(
      to_string(renamed.dcp) ==
      "var x@l1\n"
      "const n\n"
      "entry lb\n"
      "exit le\n"
      "t0: lb -> l1 { x@l1' <= n }\n"
      "t1: l1 -> l2 { x@l1' <= x@l1 - 1 }\n"
      "t2: l2 -> l2 { x@l1' <= x@l1 - 1 }\n"
      "t3: l2 -> l1 { x@l1' <= x@l1 }\n"
      "tx: l1 -> le {}\n");
  }

  SECTION("Fig. 3.11: not stratifiable")
  {
    const dcpt dcp = parse_test_dcp(paper_dcpst::not_stratifiable);
    const dcp_renaming_resultt renamed = rename_variables(dcp);
    REQUIRE_FALSE(renamed.stratifiable);
    REQUIRE(to_string(renamed.dcp) == to_string(dcp));
  }

  SECTION("Fig. 3.12: stratifiable after splitting l2")
  {
    // [T] Fig. 3.12 (c), p. 62, with x = i@l1, y = j@l2a, z = i@l2b
    const dcpt dcp = parse_test_dcp(paper_dcpst::stratified);
    REQUIRE_FALSE(reset_grapht{dcp}.is_dag());
    const dcp_renaming_resultt renamed = rename_variables(dcp);
    REQUIRE(renamed.stratifiable);
    REQUIRE(reset_grapht{renamed.dcp}.is_dag());
    REQUIRE(
      to_string(renamed.dcp) ==
      "var i@l1 i@l2b j@l2a\n"
      "const n\n"
      "entry lb\n"
      "exit le\n"
      "t0: lb -> l1 { i@l1' <= n }\n"
      "t1a: l1 -> l2a { i@l1' <= i@l1, j@l2a' <= i@l1 }\n"
      "t1b: l1 -> l2b { i@l2b' <= i@l1, i@l1' <= i@l1 }\n"
      "t2: l2a -> l1 { i@l1' <= i@l1 - 1 }\n"
      "t3: l2b -> l1 { i@l1' <= i@l1 - 1 }\n"
      "t4a: l2a -> l2a { i@l1' <= i@l1, j@l2a' <= j@l2a - 1 }\n"
      "t4b: l2b -> l2b { i@l2b' <= i@l2b, i@l1' <= i@l1 - 1 }\n"
      "tx: l1 -> le {}\n");
  }
}
