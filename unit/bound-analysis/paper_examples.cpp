/*******************************************************************\

Module: Unit tests for the bound algorithm on examples from the literature

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// The DCP-level examples of loopus-spec Sect. 5 (D1-D20, and the DCPs of
/// E1-E7). Each expected bound is the one stated in the cited source. Every
/// computed bound is also checked against an explicit-state exploration of
/// the DCP for small values of the symbolic constants.

#include <bound-analysis/bound_algorithm.h>
#include <bound-analysis/dcp_renaming.h>
#include <testing-utils/use_catch.h>

#include "dcp_test_utils.h"
#include "paper_dcps.h"

#include <sstream>

static bound_exprt c(int value)
{
  return bound_exprt::constant(mp_integer{value});
}

static bound_exprt s(const char *name)
{
  return bound_exprt::symbol(name);
}

/// Runs the bound algorithm with local bounds inferred to match the
/// variant (path-sensitive local bounds for path-sensitive variants).
class analysist
{
public:
  analysist(
    const dcpt &dcp,
    const bound_algorithm_optionst &options,
    std::size_t max_set_size = 1)
    : dcp(dcp),
      options(options),
      algorithm(dcp, infer(dcp, options, max_set_size), options)
  {
  }

  analysist(
    const dcpt &dcp,
    const bound_algorithm_optionst &options,
    local_bound_mappingt zeta)
    : dcp(dcp), options(options), algorithm(dcp, std::move(zeta), options)
  {
  }

  /// TB of the transition named \p name, checked for soundness against the
  /// explicit-state exploration of complete runs (the local bounds of [T]
  /// Sect. 3.6 are valid for complete runs only)
  bound_exprt tb(const std::string &name, unsigned max_value = 3)
  {
    const dcp_transitiont t = transition(dcp, name);
    const bound_exprt bound = algorithm.transition_bound(t);
    check_transition_bound(dcp, t, bound, true, max_value);
    return bound;
  }

  /// VB of the variable named \p name, checked for soundness
  bound_exprt vb(const std::string &name, unsigned max_value = 3)
  {
    const dcp_atomt v = atom(dcp, name);
    const bound_exprt bound = algorithm.variable_bound(v);
    check_variable_bound(dcp, v, bound, true, max_value);
    return bound;
  }

  bound_exprt vb(const std::string &name, const std::string &l)
  {
    return algorithm.variable_bound(atom(dcp, name), location(dcp, l));
  }

  std::string zeta(const std::string &name) const
  {
    return local_bound_set_to_string(
      dcp, algorithm.local_bounds()[transition(dcp, name)]);
  }

private:
  const dcpt &dcp;
  const bound_algorithm_optionst options;
  bound_algorithmt algorithm;

  static local_bound_mappingt infer(
    const dcpt &dcp,
    const bound_algorithm_optionst &options,
    std::size_t max_set_size)
  {
    local_bound_optionst lb_options;
    lb_options.path_sensitive = options.path_sensitive;
    lb_options.max_set_size = max_set_size;
    return find_local_bounds(dcp, lb_options);
  }
};

/// The local bound mapping inferred for \p dcp, with the transitions in
/// \p overrides mapped to the given variables instead.
static local_bound_mappingt with_local_bounds(
  const dcpt &dcp,
  const std::map<std::string, std::vector<std::string>> &overrides,
  bool path_sensitive = false)
{
  local_bound_optionst options;
  options.path_sensitive = path_sensitive;
  local_bound_mappingt zeta = find_local_bounds(dcp, options);
  for(const auto &entry : overrides)
  {
    local_bound_sett set;
    for(const auto &v : entry.second)
      set.push_back(local_boundt::of_variable(atom(dcp, v)));
    zeta[transition(dcp, entry.first)] = set;
  }
  return zeta;
}

static const auto def27 = bound_algorithm_optionst::definition_27();
static const auto def31 = bound_algorithm_optionst::definition_31();
static const auto def40 = bound_algorithm_optionst::definition_40();
static const auto def42 = bound_algorithm_optionst::definition_42();

TEST_CASE("E1 tarjan", "[core][bound-analysis]")
{
  // [T] Fig. 3.1, Table 3.1, p. 42: TB(τ1) = TB(τ2) = [n] (Def. 22)
  const dcpt dcp = parse_test_dcp(paper_dcpst::tarjan);
  const bound_exprt n = s("n");
  for(const auto &options : {def27, def31, def40, def42})
  {
    analysist a{dcp, options};
    REQUIRE(a.tb("t1") == n);
    REQUIRE(a.tb("t2") == n);
    REQUIRE(a.tb("t0") == c(1));
    REQUIRE(complexity_class(a.tb("t1") + a.tb("t2")) == "O(n)");
  }
}

TEST_CASE("D1 SingleLinkSimple", "[core][bound-analysis]")
{
  // [T] Fig. 3.2, Table 3.2, p. 45: TB(τ5) = [n] × max([n] − 1, 0)
  // (Def. 24, precise)
  const dcpt dcp = parse_test_dcp(paper_dcpst::single_link_simple);
  const bound_exprt n = s("n");
  for(const auto &options : {def27, def31, def40, def42})
  {
    analysist a{dcp, options};
    REQUIRE(a.tb("t5") == n * max(n - c(1), c(0)));
    REQUIRE(a.tb("t5").to_string() == "n * max(n - 1, 0)");
    REQUIRE(a.tb("t2") == n);
    REQUIRE(a.tb("t4") == n);
  }
}

TEST_CASE("D2 exponential bound expression", "[core][bound-analysis]")
{
  // [T] Fig. 3.3, p. 46. The thesis states
  // TB(τn) = Σ_{S ⊆ {1..n}} m0 × Π_{i ∈ S} m_i; its own expansion on p. 45
  // (TB(τ4) = m0 + m0 m1 + (m0 + m0 m1) m2 + (...) m3) and Def. 24 give the
  // product over i < n: TB(τn) = m0 × Π_{1 ≤ i < n} (1 + m_i), i.e., the sum
  // ranges over S ⊆ {1..n-1} (see loopus-spec errata).
  const dcpt dcp = parse_test_dcp(paper_dcpst::exponential);
  const bound_exprt m0 = s("m0"), m1 = s("m1"), m2 = s("m2"), m3 = s("m3");
  analysist a{dcp, def27};
  REQUIRE(a.tb("t1", 2) == m0);
  REQUIRE(a.tb("t2", 2) == m0 * (c(1) + m1));
  REQUIRE(a.tb("t3", 2) == m0 * (c(1) + m1) * (c(1) + m2));
  const bound_exprt tb4 = a.tb("t4", 2);
  REQUIRE(tb4 == m0 * (c(1) + m1) * (c(1) + m2) * (c(1) + m3));
  REQUIRE(tb4.polynomial().size() == 8);
  REQUIRE(complexity_class(tb4) == "O(n^4)");
}

TEST_CASE("E2 twoSCCs", "[core][bound-analysis]")
{
  // [T] Fig. 3.4, Table 3.3, p. 50:
  // VB([x]) = [n] × 2 + max([m1], [m2]) = TB(τ5) (Def. 27, precise)
  const dcpt dcp = parse_test_dcp(paper_dcpst::two_sccs);
  const bound_exprt n = s("n"), m1 = s("m1"), m2 = s("m2");
  const bound_exprt expected = c(2) * n + max(m1, m2);
  for(const auto &options : {def27, def31, def40, def42})
    REQUIRE(analysist{dcp, options}.vb("x", 2) == expected);
  for(const auto &options : {def27, def40})
  {
    analysist a{dcp, options};
    REQUIRE(a.tb("t5", 2) == expected);
    REQUIRE(a.tb("t5", 2).to_string() == "2 * n + max(m1, m2)");
  }
  // Not stated in [T]: with reset chains, [x] -τ4-> [z] extends to the two
  // optimal chains [m1] -τ1-> [x] -τ4-> [z] and [m2] -τ2-> [x] -τ4-> [z],
  // whose contributions are summed (each with TB(trn(κ)) = 1), so Defs. 31
  // and 42 are less precise than Def. 27 here.
  for(const auto &options : {def31, def42})
    REQUIRE(analysist{dcp, options}.tb("t5", 2) == c(2) * n + m1 + m2);
}

TEST_CASE("D3 exponential loop bound", "[core][bound-analysis]")
{
  // [T] Fig. 3.5, p. 48: TB(τ2) and VB([a]) call each other; the
  // computation is cyclic and returns inf
  const dcpt dcp = parse_test_dcp(paper_dcpst::exponential_loop);
  for(const auto &options : {def27, def31, def40, def42})
  {
    analysist a{dcp, options};
    REQUIRE(a.tb("t2").is_infinity());
    REQUIRE(a.tb("t1") == s("n"));
  }
}

TEST_CASE("D4 flow sensitivity by renaming", "[core][bound-analysis]")
{
  // [T] Fig. 3.6, p. 51: TB(τ1) = 2n before, n after variable renaming
  const dcpt dcp = parse_test_dcp(paper_dcpst::flow_sensitivity);
  const bound_exprt n = s("n");
  REQUIRE(analysist{dcp, def27}.tb("t1") == c(2) * n);

  const dcp_renaming_resultt renamed = rename_variables(dcp);
  REQUIRE(renamed.stratifiable);
  REQUIRE(analysist{renamed.dcp, def27}.tb("t1") == n);
  REQUIRE(analysist{renamed.dcp, def31}.tb("t1") == n);
}

TEST_CASE("E4 reset chains, Fig. 3.7", "[core][bound-analysis]")
{
  // [T] Table 3.4, p. 52: [n] × [n] by Def. 27;
  // Table 3.5, p. 54: min(1, [n]) × [n] = [n] by Def. 29
  const dcpt dcp = parse_test_dcp(paper_dcpst::reset_chain_example);
  const bound_exprt n = s("n");
  REQUIRE(analysist{dcp, def27}.tb("t3") == n * n);
  REQUIRE(analysist{dcp, def31}.tb("t3") == n);
  REQUIRE(analysist{dcp, def42}.tb("t3") == n);
  REQUIRE(analysist{dcp, def40}.tb("t3") == n * n);
}

TEST_CASE("E3 xnuSimple", "[core][bound-analysis]")
{
  // [T] Fig. 3.8, Table 3.6, p. 56: TB(τ3) = [n] by Def. 29; Def. 27 gives a
  // quadratic bound (loopus-spec E3)
  const dcpt dcp = parse_test_dcp(paper_dcpst::xnu_simple);
  const bound_exprt n = s("n");
  REQUIRE(analysist{dcp, def27}.tb("t3") == n * n);
  analysist chains{dcp, def31};
  REQUIRE(chains.tb("t3") == n);
  REQUIRE(chains.tb("t1") == n);
  // total complexity 2n (back edges τ3 and τ6)
  REQUIRE(chains.tb("t3") + chains.tb("t6") == c(2) * n);
  // Not stated in [T]: the path-sensitive Incr([r]) of Def. 42 sums over
  // the two simple cycles through the increment τ1 (τ1 τ2 τ4 τ6 and
  // τ1 τ5 τ6), each bounded by [n], so Def. 42 gives 2 [n].
  REQUIRE(analysist{dcp, def42}.tb("t3") == c(2) * n);
}

TEST_CASE("D5 reset DAG, Fig. 3.9", "[core][bound-analysis]")
{
  // [T] Table 3.8, p. 59: TB(τ6) = [n] + [n] by Def. 31 (precise 2n)
  const dcpt dcp = parse_test_dcp(paper_dcpst::reset_dag);
  const bound_exprt n = s("n");
  REQUIRE(analysist{dcp, def31}.tb("t6") == c(2) * n);
  REQUIRE(analysist{dcp, def42}.tb("t6") == c(2) * n);
  // context-free (not stated in [T]): TB(τ5) × VB([r]) + TB(τ7) × VB([r])
  REQUIRE(analysist{dcp, def27}.tb("t6") == c(2) * n * n);
}

TEST_CASE("D6 cyclic reset graph, Fig. 3.10", "[core][bound-analysis]")
{
  // [T] p. 59-60: the cyclic reset graph makes VB cycle; after renaming
  // (Fig. 3.10 (d)) the reset graph is a DAG
  const dcpt dcp = parse_test_dcp(paper_dcpst::cyclic_reset_graph);
  REQUIRE(analysist{dcp, def27}.tb("t2").is_infinity());
  // reset chains need a DAG; the context-free term is used instead
  REQUIRE(analysist{dcp, def31}.tb("t2").is_infinity());

  const dcp_renaming_resultt renamed = rename_variables(dcp);
  REQUIRE(renamed.stratifiable);
  const bound_exprt n = s("n");
  analysist a{renamed.dcp, def31};
  REQUIRE(a.tb("t2") == n);
  REQUIRE(a.tb("t3") == n);
}

TEST_CASE("D7 stratification, Figs. 3.11-3.12", "[core][bound-analysis]")
{
  // [T] p. 62: on Fig. 3.12 (c), TB(τ2) = TB(τ3) = [n] by Def. 27, hence 2n
  // for the loop at l1 (precise n)
  REQUIRE_FALSE(rename_variables(parse_test_dcp(paper_dcpst::not_stratifiable))
                  .stratifiable);

  const dcp_renaming_resultt renamed =
    rename_variables(parse_test_dcp(paper_dcpst::stratified));
  REQUIRE(renamed.stratifiable);
  const bound_exprt n = s("n");
  analysist a{renamed.dcp, def27};
  REQUIRE(a.tb("t2") == n);
  REQUIRE(a.tb("t3") == n);
  REQUIRE(a.tb("t2") + a.tb("t3") == c(2) * n);
}

TEST_CASE("E5 xnu", "[core][bound-analysis]")
{
  // [T] Table 3.9, p. 64: TB(τ4) = [l] by Def. 29/31; complexity
  // 2 max(len, 0) for the back edges of the loops at l1 and l4
  const dcpt dcp = parse_test_dcp(paper_dcpst::xnu);
  const bound_exprt l = s("l");
  analysist a{dcp, def31};
  REQUIRE(a.tb("t4", 2) == l);
  REQUIRE(a.tb("t6", 2) == l);
  REQUIRE(a.tb("t4", 2) + a.tb("t6", 2) == c(2) * l);
  // Not stated in [T]: the path-sensitive Incr(r) of Def. 42 counts the
  // increment on τ1 once for each of the six simple cycles through τ1.
  REQUIRE(analysist{dcp, def42}.tb("t4", 2) == c(6) * l);
  // context-free (not stated in [T]): TB(τ3a) × VB(q) = [l] × [l]
  REQUIRE(analysist{dcp, def27}.tb("t4", 2) == l * l);
}

TEST_CASE("E6 s_SFD_process", "[core][bound-analysis]")
{
  const dcpt dcp = parse_test_dcp(paper_dcpst::s_sfd_process);
  const bound_exprt n = s("n");

  // [T] p. 66: Def. 22 (and Def. 27) returns inf for TB(τ8)
  REQUIRE(analysist{dcp, def27}.tb("t8").is_infinity());
  REQUIRE(analysist{dcp, def31}.tb("t8").is_infinity());

  // [T] Table 3.10, p. 69: TB(τ8) = [n] by Def. 36 (precise n - 2)
  analysist ps{dcp, def40};
  REQUIRE(ps.tb("t8") == n);
  REQUIRE(ps.zeta("t1") == "{inf}");
  REQUIRE(ps.tb("t3").is_infinity());
  REQUIRE(analysist{dcp, def42}.tb("t8") == n);

  // [T] Table 4.2, p. 100: TB(τ3) = [n] + [n] by Def. 47 with
  // ζ(τ3) = {[p], [m]} (precise 2n - 1)
  analysist sets{dcp, def40, 2};
  REQUIRE(sets.zeta("t3") == "{p, m}");
  REQUIRE(sets.tb("t3") == c(2) * n);
  REQUIRE(sets.tb("t8") == n);
  REQUIRE(analysist{dcp, def42, 2}.tb("t3") == c(2) * n);
}

TEST_CASE("D20 s_SFD_process global variable bound", "[core][bound-analysis]")
{
  // [T] Sect. 3.10.1, p. 79: max over l of VB([p], l) = [n]
  const dcpt dcp = parse_test_dcp(paper_dcpst::s_sfd_process);
  const bound_exprt n = s("n");
  analysist ps{dcp, def40};
  REQUIRE(ps.vb("p") == n);
  REQUIRE(ps.vb("p", "l6") == n);
  REQUIRE(ps.vb("p", "l2") == n - c(1));

  // [T] p. 79 says the path-insensitive algorithm infers 2n, "since it
  // ignores the decrement of p". Def. 27 alone gives inf: Incr([p]) needs
  // TB(τ9), whose local bound is increased by τ9 itself or by τ2, whose
  // bound needs Incr([p]) again. 2n results from the path-insensitive
  // VB([p]) = TB(τ9) + [n] with the path-sensitive TB(τ9) = [n].
  REQUIRE(analysist{dcp, def27}.vb("p").is_infinity());
  REQUIRE(ps.tb("t9") + n == c(2) * n);
}

TEST_CASE("D8 path sensitivity with constant resets", "[core][bound-analysis]")
{
  const bound_exprt n = s("n");

  SECTION("Fig. 3.15 (a)")
  {
    // [T] Table 3.11, p. 72: TB(τ4) = n × n + 1 by Def. 39 (precise n²)
    const dcpt dcp = parse_test_dcp(paper_dcpst::path_sensitive_constant_a);
    REQUIRE(analysist{dcp, def40}.tb("t4") == n * n + c(1));
    REQUIRE(analysist{dcp, def42}.tb("t4") == n * n + c(1));

    // [T] p. 71: Def. 24 gives (n × 1 + 1 × n) + n × n + 1 × 1. That
    // requires ζ(τ5) = {y, z} (TB(τ5) = 2n): the only single local bound of
    // τ5 is x, which τ5 increments, so the greedy choice cycles.
    REQUIRE(analysist{dcp, def27}.tb("t4").is_infinity());
    analysist with_set{
      dcp, def27, with_local_bounds(dcp, {{"t5", {"y", "z"}}})};
    REQUIRE(with_set.tb("t4") == n * n + c(2) * n + c(1));
  }

  SECTION("Fig. 3.15 (b)")
  {
    // [T] Table 3.11: TB(τ4) = n × n + 1 (precise)
    const dcpt dcp = parse_test_dcp(paper_dcpst::path_sensitive_constant_b);
    REQUIRE(analysist{dcp, def40}.tb("t4") == n * n + c(1));
    REQUIRE(analysist{dcp, def42}.tb("t4") == n * n + c(1));
  }
}

TEST_CASE("D9 D10 path sensitivity for DCPs", "[core][bound-analysis]")
{
  const bound_exprt n = s("n");

  SECTION("Fig. 3.16 (a)")
  {
    // [T] Table 3.12, p. 75: TB(τ4) = n × n by Def. 40 (precise)
    const dcpt dcp = parse_test_dcp(paper_dcpst::path_sensitive_a);
    analysist a{dcp, def40};
    REQUIRE(a.tb("t4") == n * n);
    REQUIRE(a.vb("x", "l3") == n);
    REQUIRE(analysist{dcp, def42}.tb("t4") == n * n);
  }

  SECTION("Fig. 3.16 (b)")
  {
    // [T] Table 3.13, p. 76: TB(τ4) = n × (n + 1), VB(x, l4) = n + 1
    const dcpt dcp = parse_test_dcp(paper_dcpst::path_sensitive_b);
    analysist a{dcp, def40};
    REQUIRE(a.tb("t4") == n * (n + c(1)));
    REQUIRE(a.vb("x", "l4") == n + c(1));
    REQUIRE(a.vb("x", "l3") == n);
    REQUIRE(analysist{dcp, def42}.tb("t4") == n * (n + c(1)));
  }
}

TEST_CASE("E7 minimal path-sensitive example", "[core][bound-analysis]")
{
  // [T] Fig. 1.5, p. 17 claims TB(τ2) = [n]. Def. 40 evaluates the reset
  // value [n] + 1 at the source of the reset and C+([x]) is empty, so it
  // yields [n] + 1 (loopus-spec Q12); we implement Def. 40 as stated. The
  // precise bound is n.
  const dcpt dcp = parse_test_dcp(paper_dcpst::minimal_path_sensitive);
  const bound_exprt n = s("n");
  REQUIRE(analysist{dcp, def40}.tb("t2") == n + c(1));
  REQUIRE(analysist{dcp, def42}.tb("t2") == n + c(1));
}

TEST_CASE("D11 local bound sets", "[core][bound-analysis]")
{
  // [T] Fig. 4.11, Table 4.1, p. 97: TB(τ3) = 2 × [n] by Def. 46 with
  // ζ(τ3) = {[x], [y]}. Table 4.1 swaps τ1 and τ2 with respect to the
  // figure (I([y]) = {(τ1, 1)}, ζ(τ1) = {[x]}); the bound is unaffected.
  const dcpt dcp = parse_test_dcp(paper_dcpst::local_bound_set);
  const bound_exprt n = s("n");
  analysist a{dcp, def27, 2};
  REQUIRE(a.zeta("t3") == "{x, y}");
  REQUIRE(a.tb("t3") == c(2) * n);
  REQUIRE(a.tb("t1") == n);
  REQUIRE(a.tb("t2") == n);
  // without sets, no local bound is found for τ3
  REQUIRE(analysist{dcp, def27}.tb("t3").is_infinity());
}

TEST_CASE("D12 break statement", "[core][bound-analysis]")
{
  // [T] Fig. 4.12, p. 98: ζ = {[x], 1} and TB = [n] + 1 (precise). The
  // thesis names the transition τ3, the exit transition; τ1 is meant.
  const dcpt dcp = parse_test_dcp(paper_dcpst::break_statement);
  const bound_exprt n = s("n");
  analysist a{dcp, def27, 2};
  REQUIRE(a.zeta("t1") == "{x, 1}");
  REQUIRE(a.tb("t1") == n + c(1));
  REQUIRE(a.tb("t2") == n);
  REQUIRE(a.tb("t3") == c(1));
}

TEST_CASE("D13 SingleLinkCluster", "[core][bound-analysis]")
{
  // [T] Fig. 4.13, Table 4.3, p. 102: TB(τ6) = 2 × [n] by Def. 27 (the
  // thesis says Def. 42 infers the same). Improvement II (Sect. 4.2.2,
  // giving [n]) is not implemented.
  const dcpt dcp = parse_test_dcp(paper_dcpst::single_link_cluster);
  const bound_exprt n = s("n");
  for(const auto &options : {def27, def31, def40, def42})
    REQUIRE(analysist{dcp, options}.tb("t6") == c(2) * n);
}

TEST_CASE("D14 decrement by two", "[core][bound-analysis]")
{
  // [T] Fig. 4.2, Table 4.5, p. 103: TB(τ3) = [n] + 1 with ζ(τ3) = [i+1],
  // TB(τ3) = [n] with ζ(τ3) = [i] (precise floor((n + 1) / 2)).
  const dcpt dcp = parse_test_dcp(paper_dcpst::decrement_by_two);
  const bound_exprt n = s("n");
  analysist greedy{dcp, def27};
  REQUIRE(greedy.zeta("t3") == "{i}");
  REQUIRE(greedy.tb("t3") == n);
  analysist shifted{dcp, def27, with_local_bounds(dcp, {{"t3", {"[i+1]"}}})};
  REQUIRE(shifted.tb("t3") == n + c(1));

  // Improvement I ([T] Sect. 4.2.3): τ3 decreases [i+1] by 2, so
  // floor(([n] + 1) / 2), the precise bound
  for(auto options : {def27, def31, def40, def42})
  {
    options.integer_division = true;
    analysist divided{
      dcp,
      options,
      with_local_bounds(dcp, {{"t3", {"[i+1]"}}}, options.path_sensitive)};
    REQUIRE(divided.tb("t3") == floor_div(n + c(1), mp_integer{2}));
  }
  // the largest decrement is preferred if requested
  local_bound_optionst large;
  large.prefer_large_decrements = true;
  REQUIRE(
    local_bound_set_to_string(
      dcp, find_local_bounds(dcp, large)[transition(dcp, "t3")]) == "{[i+1]}");
}

TEST_CASE("Joint bounds of transitions", "[core][bound-analysis]")
{
  // A loop with three paths that all decrement x (as large-block encoding
  // produces for if-then-else in a loop body). Each path alone is bounded
  // by [n]; jointly they are executed at most [n] times, and so is the
  // increment of y on two of them.
  const dcpt dcp = parse_test_dcp(R"(
var x y z
const n m
entry lb
exit le
t0: lb -> l1 { x' <= n, y' <= 0 }
t0b: lb -> l1 { x' <= m, y' <= 0 }
t1: l1 -> l1 { x' <= x - 1, y' <= y + 1 }
t2: l1 -> l1 { x' <= x - 1, y' <= y + 1 }
t3: l1 -> l1 { x' <= x - 1, y' <= y }
t4: l1 -> l2 { z' <= y }
t5: l2 -> l2 { z' <= z - 1 }
t6: l2 -> le { }
)");
  const bound_exprt n = s("n");
  const bound_exprt m = s("m");
  for(auto options : {def27, def31})
  {
    bound_algorithmt separate{dcp, find_local_bounds(dcp, {}), options};
    REQUIRE(
      separate.joint_bound(
        {transition(dcp, "t1"),
         transition(dcp, "t2"),
         transition(dcp, "t3")}) == c(3) * n + c(3) * m);
    options.joint_bounds = true;
    bound_algorithmt joint{dcp, find_local_bounds(dcp, {}), options};
    // the two entry transitions leave lb, which is visited once
    const bound_exprt x = max(n, m);
    REQUIRE(
      joint.joint_bound(
        {transition(dcp, "t1"),
         transition(dcp, "t2"),
         transition(dcp, "t3")}) == x);
    REQUIRE(joint.transition_bound(transition(dcp, "t5")) == x);
    check_transition_bound(
      dcp,
      transition(dcp, "t5"),
      joint.transition_bound(transition(dcp, "t5")),
      true);
  }
}

TEST_CASE("D15 D16 symbolic increments", "[core][bound-analysis]")
{
  const bound_exprt n = s("n");

  SECTION("Fig. 4.10 (c)")
  {
    // [T] Table 4.6, p. 105: TB(τ3) = [n] × [c] (precise)
    const dcpt dcp = parse_test_dcp(paper_dcpst::symbolic_increment);
    REQUIRE(analysist{dcp, def27}.tb("t3") == n * s("c"));
    REQUIRE(analysist{dcp, def31}.tb("t3") == n * s("c"));
    REQUIRE(analysist{dcp, def40}.tb("t3") == n * s("c"));
    REQUIRE(analysist{dcp, def42}.tb("t3") == n * s("c"));
  }

  SECTION("Fig. 4.14 (b)")
  {
    // [T] Table 4.7, p. 106: VB([i]) = 2 × [n]. The DCP does not
    // terminate (τ3 has no decrease), so there is no exploration check.
    const dcpt dcp = parse_test_dcp(paper_dcpst::variable_increment_b);
    bound_algorithmt a{dcp, find_local_bounds(dcp, {}), def27};
    REQUIRE(a.variable_bound(atom(dcp, "i")) == c(2) * n);
  }

  SECTION("Fig. 4.14 (c)")
  {
    // [T] Table 4.8, p. 106: TB(τ3) = [n] × [2 × n]
    const dcpt dcp = parse_test_dcp(paper_dcpst::variable_increment_c);
    REQUIRE(analysist{dcp, def27}.tb("t3", 2) == n * s("[2*n]"));
  }
}

TEST_CASE("D17 variable bound with resets", "[core][bound-analysis]")
{
  // [T] Fig. 4.15, Table 4.9, p. 108: VB([x]) = [n] × [n] by Def. 27
  // (precise n). Def. 49 (giving [n]) is not implemented (loopus-spec Q8).
  const dcpt dcp = parse_test_dcp(paper_dcpst::precise_variable_bound);
  const bound_exprt n = s("n");
  analysist a{dcp, def27};
  REQUIRE(a.vb("x") == n * n);
  REQUIRE(a.tb("t3") == n * n);
}

TEST_CASE("D18 FMCAD Example B", "[core][bound-analysis]")
{
  // [F] Fig. 2 (B): TB(τ1) = n, TB(τ2) = n, TB(τ3) = n² (Def. 9 = [T]
  // Def. 27); complexity 2n + n²
  const dcpt dcp = parse_test_dcp(paper_dcpst::fmcad_b);
  const bound_exprt n = s("n");
  for(const auto &options : {def27, def31, def40, def42})
  {
    analysist a{dcp, options};
    REQUIRE(a.tb("t1") == n);
    REQUIRE(a.tb("t2") == n);
    REQUIRE(a.tb("t3") == n * n);
  }
}

TEST_CASE("D19 FMCAD Example C", "[core][bound-analysis]")
{
  // [F] Fig. 2 (C): Def. 9: TB(τ2) = n²; Def. 11: TB(τ2) = n;
  // TB(τ1) = TB(τ3) = n
  const dcpt dcp = parse_test_dcp(paper_dcpst::fmcad_c);
  const bound_exprt n = s("n");
  analysist context_free{dcp, def27};
  REQUIRE(context_free.tb("t2") == n * n);
  REQUIRE(context_free.tb("t1") == n);
  REQUIRE(context_free.tb("t3") == n);
  analysist chains{dcp, def31};
  REQUIRE(chains.tb("t2") == n);
  REQUIRE(analysist{dcp, def42}.tb("t2") == n);
}

TEST_CASE("Bound algorithm output", "[core][bound-analysis]")
{
  const dcpt dcp = parse_test_dcp(paper_dcpst::tarjan);
  bound_algorithmt a{dcp, find_local_bounds(dcp, {}), def27};
  std::ostringstream out;
  a.output(out);
  REQUIRE(
    out.str() ==
    "TB(t0) = 1  [local bound {1}]\n"
    "TB(t1) = n  [local bound {i}]\n"
    "TB(t2) = n  [local bound {j}]\n"
    "TB(t3) = n  [local bound {i}]\n"
    "TB(t4) = 1  [local bound {1}]\n"
    "VB(i) = n\n"
    "VB(j) = n\n");
}

TEST_CASE("Local bounds on runs that stop early", "[core][bound-analysis]")
{
  // [T] Sect. 3.6 makes step 3 sound for the last execution of a
  // transition by adding an edge from the exit to the entry; this covers
  // runs that reach the exit only. In Fig. 4.15 (b), for n = 1, the run
  // τ0 τ1 τ3 τ4 τ1 τ3 stops at l2 (τ4 would make [i] negative) and executes
  // τ3 twice, while Def. 27 with ζ(τ1) = [i] gives TB(τ3) = [n]^2 = 1. On
  // complete runs the bound holds. See local_bound_optionst.
  const dcpt dcp = parse_test_dcp(paper_dcpst::precise_variable_bound);
  const bound_exprt n = s("n");
  const dcp_transitiont t3 = transition(dcp, "t3");
  const explorationt exploration = max_executions(dcp, t3, {{"n", 1}});
  REQUIRE(exploration.any_run == 2);
  REQUIRE(exploration.complete_run == mp_integer{1});

  local_bound_optionst all_runs;
  all_runs.complete_runs_only = false;
  const local_bound_mappingt zeta = find_local_bounds(dcp, all_runs);
  REQUIRE(
    local_bound_set_to_string(dcp, zeta[transition(dcp, "t1")]) == "{i, 1}");
  bound_algorithmt a{dcp, zeta, def27};
  REQUIRE(a.transition_bound(t3) == n * n + n);
  check_transition_bound(dcp, t3, a.transition_bound(t3), false);

  // [F] Fig. 2 (C) has the same issue for τ1 and n = 0
  const dcpt fmcad_c = parse_test_dcp(paper_dcpst::fmcad_c);
  const dcp_transitiont t1 = transition(fmcad_c, "t1");
  REQUIRE(max_executions(fmcad_c, t1, {{"n", 0}}).any_run == 1);
  bound_algorithmt b{fmcad_c, find_local_bounds(fmcad_c, all_runs), def31};
  REQUIRE(b.transition_bound(t1) == n + c(1));
  check_transition_bound(fmcad_c, t1, b.transition_bound(t1), false);
  const dcp_transitiont t2 = transition(fmcad_c, "t2");
  check_transition_bound(fmcad_c, t2, b.transition_bound(t2), false);
}
