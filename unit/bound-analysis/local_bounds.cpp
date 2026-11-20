/*******************************************************************\

Module: Unit tests for local bounds and path enumeration

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Unit tests for local bounds and path enumeration

#include <bound-analysis/dcp_paths.h>
#include <bound-analysis/local_bounds.h>
#include <testing-utils/use_catch.h>

#include "dcp_test_utils.h"
#include "paper_dcps.h"

/// The local bound set of transition \p t as a string.
static std::string
zeta_of(const dcpt &dcp, const local_bound_mappingt &zeta, const std::string &t)
{
  return local_bound_set_to_string(dcp, zeta[transition(dcp, t)]);
}

TEST_CASE("Local bounds of tarjan", "[core][bound-analysis]")
{
  // [T] Sect. 3.2 and loopus-spec E1: ζ = {τ0: 1, τ1: [i], τ2: [j], τ3: [i]}
  const dcpt dcp = parse_test_dcp(paper_dcpst::tarjan);
  const local_bound_mappingt zeta = find_local_bounds(dcp, {});
  REQUIRE(zeta_of(dcp, zeta, "t0") == "{1}");
  REQUIRE(zeta_of(dcp, zeta, "t1") == "{i}");
  REQUIRE(zeta_of(dcp, zeta, "t2") == "{j}");
  REQUIRE(zeta_of(dcp, zeta, "t3") == "{i}");
  REQUIRE(zeta_of(dcp, zeta, "t4") == "{1}");
}

TEST_CASE("Local bounds of xnu", "[core][bound-analysis]")
{
  // [T] Sect. 3.7, p. 65: ζ(τ0) = 1, ζ(τ1) = x, ζ(τ4) = p, all others x
  const dcpt dcp = parse_test_dcp(paper_dcpst::xnu);
  const local_bound_mappingt zeta = find_local_bounds(dcp, {});
  REQUIRE(zeta_of(dcp, zeta, "t0") == "{1}");
  REQUIRE(zeta_of(dcp, zeta, "t1") == "{x}");
  REQUIRE(zeta_of(dcp, zeta, "t4") == "{p}");
  for(const char *t : {"t2a", "t2b", "t3a", "t3b", "t3c", "t5", "t6"})
    REQUIRE(zeta_of(dcp, zeta, t) == "{x}");
}

TEST_CASE("Local bounds and the last execution", "[core][bound-analysis]")
{
  // [T] Fig. 4.12, p. 98: without the edge le -> lb, x would be chosen for
  // τ1, which is unsound: τ1 runs n + 1 times. Step 1 uses the graph
  // without that edge (loopus-spec Q17), so τ0 and τ3 get 1.
  const dcpt dcp = parse_test_dcp(paper_dcpst::break_statement);

  const local_bound_mappingt single = find_local_bounds(dcp, {});
  REQUIRE(zeta_of(dcp, single, "t0") == "{1}");
  REQUIRE(zeta_of(dcp, single, "t1") == "{inf}");
  REQUIRE(zeta_of(dcp, single, "t2") == "{x}");
  REQUIRE(zeta_of(dcp, single, "t3") == "{1}");

  local_bound_optionst options;
  options.max_set_size = 2;
  const local_bound_mappingt sets = find_local_bounds(dcp, options);
  // [T] p. 98 writes ζ(τ3) = {[x], 1}; τ1 is meant (see loopus-spec errata)
  REQUIRE(zeta_of(dcp, sets, "t1") == "{x, 1}");
}

TEST_CASE("Local bound sets", "[core][bound-analysis]")
{
  // [T] Fig. 4.11, p. 96: ζ(τ3) = {[x], [y]}
  const dcpt dcp = parse_test_dcp(paper_dcpst::local_bound_set);
  local_bound_optionst options;
  options.max_set_size = 3;
  const local_bound_mappingt zeta = find_local_bounds(dcp, options);
  REQUIRE(zeta_of(dcp, zeta, "t0") == "{1}");
  REQUIRE(zeta_of(dcp, zeta, "t1") == "{y}");
  REQUIRE(zeta_of(dcp, zeta, "t2") == "{x}");
  REQUIRE(zeta_of(dcp, zeta, "t3") == "{x, y}");
}

TEST_CASE("Simple cycles and paths", "[core][bound-analysis]")
{
  // [T] p. 67, Example after Def. 33, for Fig. 3.14 (b)
  const dcpt dcp = parse_test_dcp(paper_dcpst::s_sfd_process);
  const dcp_path_sett cycles = simple_cycles(dcp, 100);
  REQUIRE(cycles.complete);

  std::set<std::vector<std::string>> names;
  for(const dcp_patht &path : cycles.paths)
  {
    std::vector<std::string> path_names;
    for(const dcp_transitiont t : path)
      path_names.push_back(id2string(dcp.transition(t).name));
    names.insert(path_names);
  }
  REQUIRE(
    names == std::set<std::vector<std::string>>{
               {"t1", "t2", "t3"},
               {"t1", "t4", "t5", "t3"},
               {"t1", "t4", "t6", "t7", "t9", "t3"},
               {"t7", "t8"}});

  const dcp_path_sett entry_exit =
    simple_paths(dcp, dcp.entry(), dcp.exit(), 100);
  REQUIRE(entry_exit.paths.size() == 1);
  REQUIRE(entry_exit.paths[0].size() == 2);

  // SumID ([T] Def. 35): C+([m]) = {τ1 τ2 τ3}, C−([m]) = {τ7 τ8}
  const dcp_atomt m = atom(dcp, "m");
  const dcp_atomt p = atom(dcp, "p");
  std::size_t incrementing = 0, decrementing = 0;
  for(const dcp_patht &path : cycles.paths)
  {
    const auto sum = sum_of_increments(dcp, path, m).constant_value();
    REQUIRE(sum.has_value());
    incrementing += *sum > 0;
    decrementing += *sum < 0;
  }
  REQUIRE(incrementing == 1);
  REQUIRE(decrementing == 2);

  // C−([p]) = {τ1 τ2 τ3, τ1 τ4 τ5 τ3}; the long cycle has SumID 0 for p
  std::size_t p_decrementing = 0;
  for(const dcp_patht &path : cycles.paths)
    p_decrementing += *sum_of_increments(dcp, path, p).constant_value() < 0;
  REQUIRE(p_decrementing == 2);

  // the enumeration stops at the limit
  REQUIRE_FALSE(simple_cycles(dcp, 2).complete);

  // S_a(l, l) is empty
  REQUIRE(acyclic_paths(dcp, location(dcp, "l1"), location(dcp, "l1"), 100)
            .paths.empty());
  REQUIRE(
    acyclic_paths(dcp, location(dcp, "l1"), location(dcp, "l6"), 100)
      .paths.size() == 3);
}

TEST_CASE("Path-sensitive local bounds", "[core][bound-analysis]")
{
  // [T] Table 3.10, p. 69: ζ(τ1) = ζ(τ3) = inf (p is a local bound of τ1 but
  // not a path-sensitive one), ζ(τ2) = [p], ζ(τ8) = [m]
  const dcpt dcp = parse_test_dcp(paper_dcpst::s_sfd_process);
  local_bound_optionst options;
  options.path_sensitive = true;
  const local_bound_mappingt zeta = find_local_bounds(dcp, options);
  REQUIRE(zeta_of(dcp, zeta, "t1") == "{inf}");
  REQUIRE(zeta_of(dcp, zeta, "t2") == "{p}");
  REQUIRE(zeta_of(dcp, zeta, "t3") == "{inf}");
  REQUIRE(zeta_of(dcp, zeta, "t8") == "{m}");
  REQUIRE(zeta_of(dcp, zeta, "t9") == "{m}");

  // [T] Table 4.2, p. 100: ζ(τ1) = ζ(τ3) = {[p], [m]}
  options.max_set_size = 2;
  const local_bound_mappingt sets = find_local_bounds(dcp, options);
  REQUIRE(zeta_of(dcp, sets, "t1") == "{p, m}");
  REQUIRE(zeta_of(dcp, sets, "t3") == "{p, m}");
  REQUIRE(zeta_of(dcp, sets, "t2") == "{p}");

  // without path sensitivity, p is chosen for τ1
  const local_bound_mappingt insensitive = find_local_bounds(dcp, {});
  REQUIRE(zeta_of(dcp, insensitive, "t1") == "{p}");
}
