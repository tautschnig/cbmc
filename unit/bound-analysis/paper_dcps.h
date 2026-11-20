/*******************************************************************\

Module: Difference constraint programs from the literature

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Difference constraint programs transcribed from the literature, for the
/// unit tests of the bound analysis. [T] is Sinn, "Automated Complexity
/// Analysis for Imperative Programs", PhD thesis, TU Wien, 2016 (printed
/// page numbers); [F] is Sinn, Zuleger, Veith, "Difference Constraints: An
/// adequate Abstraction for Complexity Analysis of Imperative Programs",
/// FMCAD 2015 (arXiv 1508.04958). Transition names follow the figures;
/// unnamed exit transitions are called tx. Where a figure had to be
/// completed, the comment says so.

#ifndef CPROVER_BOUND_ANALYSIS_PAPER_DCPS_H
#define CPROVER_BOUND_ANALYSIS_PAPER_DCPS_H

/// The DCPs, as static members to keep them out of the global namespace.
struct paper_dcpst
{
  /// [T] Fig. 3.1 (c), p. 38: tarjan (loopus-spec E1)
  static constexpr const char *const tarjan = R"(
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

  /// [T] Fig. 3.2 (b), p. 44: SingleLinkSimple (loopus-spec D1)
  static constexpr const char *const single_link_simple = R"(
var a b i
const n
entry lb
exit le
t0: lb -> l2 { a' <= n, b' <= 0 }
t2: l2 -> l3 { a' <= a, b' <= b - 1, i' <= n - 1 }
t3: l3 -> l4 { a' <= a, b' <= b, i' <= i }
t4: l3 -> l4 { a' <= a - 1, b' <= b + 1, i' <= i }
t5: l4 -> l3 { a' <= a, b' <= b, i' <= i - 1 }
t6: l3 -> l2 { a' <= a, b' <= b }
tx: l2 -> le { }
)";

  /// [T] Fig. 3.3, p. 46, for n = 4 (loopus-spec D2). The figure omits the
  /// constraints x_k' <= x_k for k < j on τ_j; they are needed for
  /// well-definedness (x_1 is used on τ_1 at l) and added here.
  static constexpr const char *const exponential = R"(
var x1 x2 x3 x4
const m0 m1 m2 m3
entry lb
exit le
t0: lb -> l { x1' <= m0, x2' <= m0, x3' <= m0, x4' <= m0 }
t1: l -> l { x1' <= x1 - 1, x2' <= m1, x3' <= m1, x4' <= m1 }
t2: l -> l { x1' <= x1, x2' <= x2 - 1, x3' <= m2, x4' <= m2 }
t3: l -> l { x1' <= x1, x2' <= x2, x3' <= x3 - 1, x4' <= m3 }
t4: l -> l { x1' <= x1, x2' <= x2, x3' <= x3, x4' <= x4 - 1 }
tx: l -> le { }
)";

  /// [T] Fig. 3.4 (b), p. 47: twoSCCs (loopus-spec E2)
  static constexpr const char *const two_sccs = R"(
var y x z
const n m1 m2
entry lb
exit le
t0: lb -> l1 { y' <= n }
t1: l1 -> l2 { y' <= y, x' <= m1 }
t2: l1 -> l2 { y' <= y, x' <= m2 }
t3: l2 -> l2 { y' <= y - 1, x' <= x + 2 }
t4: l2 -> l3 { z' <= x }
t5: l3 -> l3 { z' <= z - 1 }
tx: l3 -> le { }
)";

  /// [T] Fig. 3.5 (b), p. 49: exponential loop bound (loopus-spec D3)
  static constexpr const char *const exponential_loop = R"(
var x a y
const n
entry lb
exit le
t0: lb -> l1 { x' <= n, a' <= 1 }
t1: l1 -> l2 { x' <= x - 1, a' <= a, y' <= a }
t2: l2 -> l2 { x' <= x, a' <= a + 1, y' <= y - 1 }
t3: l2 -> l1 { x' <= x, a' <= a }
tx: l1 -> le { }
)";

  /// [T] Fig. 3.6 (a), p. 50: before variable renaming (loopus-spec D4)
  static constexpr const char *const flow_sensitivity = R"(
var z y
const n
entry lb
exit le
t0: lb -> l1 { z' <= n, y' <= n }
t1: l1 -> l1 { z' <= z - 1, y' <= y }
t2: l1 -> l2 { z' <= z, y' <= y }
t3: l2 -> l2 { z' <= z + 1, y' <= y - 1 }
tx: l2 -> le { }
)";

  /// [T] Fig. 3.7 (b), p. 51 (loopus-spec E4)
  static constexpr const char *const reset_chain_example = R"(
var x r p
const n
entry lb
exit le
t0: lb -> l1 { x' <= n, r' <= n }
t1: l1 -> l2 { x' <= x - 1, r' <= r }
t2: l2 -> l3 { x' <= x, r' <= r, p' <= r }
t3: l3 -> l3 { x' <= x, r' <= r, p' <= p - 1 }
t4: l3 -> l4 { x' <= x, r' <= 0 }
t5: l2 -> l4 { x' <= x, r' <= r }
t6: l4 -> l1 { x' <= x, r' <= r }
tx: l1 -> le { }
)";

  /// [T] Fig. 3.8 (b), p. 55: xnuSimple (loopus-spec E3)
  static constexpr const char *const xnu_simple = R"(
var x r p
const n
entry lb
exit le
t0: lb -> l1 { x' <= n, r' <= 0 }
t1: l1 -> l2 { x' <= x - 1, r' <= r + 1 }
t2: l2 -> l3 { x' <= x, r' <= r, p' <= r }
t3: l3 -> l3 { x' <= x, r' <= r, p' <= p - 1 }
t4: l3 -> l4 { x' <= x, r' <= 0 }
t5: l2 -> l4 { x' <= x, r' <= r }
t6: l4 -> l1 { x' <= x, r' <= r }
tx: l1 -> le { }
)";

  /// [T] Fig. 3.9 (b), p. 57: reset DAG (loopus-spec D5). The figure omits
  /// [r]' <= [r] on τ4, τ5 and τ6, without which r is not defined at l4,
  /// where τ7 uses it; they are added here (see loopus-spec errata).
  static constexpr const char *const reset_dag = R"(
var x y p r
const n
entry lb
exit le
t0: lb -> l1 { x' <= n, y' <= n, p' <= 0 }
t1: l1 -> l2 { x' <= x - 1, y' <= y, p' <= p, r' <= 0 }
t2: l2 -> l2 { x' <= x, y' <= y - 1, p' <= p, r' <= r + 1 }
t3: l2 -> l3 { x' <= x, y' <= y, p' <= p, r' <= r }
t4: l3 -> l4 { x' <= x, y' <= y, p' <= p, r' <= r }
t5: l3 -> l4 { x' <= x, y' <= y, p' <= r, r' <= r }
t6: l4 -> l4 { x' <= x, y' <= y, p' <= p - 1, r' <= r }
t7: l4 -> l1 { x' <= x, y' <= y, p' <= r }
tx: l1 -> le { }
)";

  /// [T] Fig. 3.10 (a), p. 60: cyclic reset graph (loopus-spec D6)
  static constexpr const char *const cyclic_reset_graph = R"(
var x y
const n
entry lb
exit le
t0: lb -> l1 { x' <= n }
t1: l1 -> l2 { y' <= x - 1 }
t2: l2 -> l2 { y' <= y - 1 }
t3: l2 -> l1 { x' <= y }
tx: l1 -> le { }
)";

  /// [T] Fig. 3.11 (b), p. 61: not stratifiable (loopus-spec D7)
  static constexpr const char *const not_stratifiable = R"(
var i j
const n
entry lb
exit le
t0: lb -> l1 { i' <= n }
t1: l1 -> l2 { i' <= i, j' <= i }
t2: l2 -> l1 { i' <= i - 1 }
t3: l2 -> l1 { i' <= j - 1 }
t4: l2 -> l2 { i' <= i, j' <= j - 1 }
tx: l1 -> le { }
)";

  /// [T] Fig. 3.12 (a), p. 62: Fig. 3.11 (b) with l2 split (loopus-spec D7);
  /// τ1 and τ4 of the figure each occur twice, named t1a/t1b and t4a/t4b.
  static constexpr const char *const stratified = R"(
var i j
const n
entry lb
exit le
t0: lb -> l1 { i' <= n }
t1a: l1 -> l2a { i' <= i, j' <= i }
t1b: l1 -> l2b { i' <= i, j' <= i }
t2: l2a -> l1 { i' <= i - 1 }
t3: l2b -> l1 { i' <= j - 1 }
t4a: l2a -> l2a { i' <= i, j' <= j - 1 }
t4b: l2b -> l2b { i' <= i, j' <= j - 1 }
tx: l1 -> le { }
)";

  /// [T] Fig. 2.2 (b), p. 34: xnu, with p = [e-k], q = [e-b], r = [i-b],
  /// x = [l-i] and l = [len] (loopus-spec E5)
  static constexpr const char *const xnu = R"(
var p q r x
const l
entry lb
exit le
t0: lb -> l1 { q' <= 0, r' <= 0, x' <= l }
t1: l1 -> l2 { q' <= q, r' <= r + 1, x' <= x - 1 }
t2a: l2 -> l3 { q' <= r, r' <= r, x' <= x }
t2b: l2 -> l3 { q' <= q, r' <= r, x' <= x }
t3a: l3 -> l4 { p' <= q, q' <= q, r' <= r, x' <= x }
t3b: l3 -> l5 { q' <= q, r' <= r, x' <= x }
t3c: l3 -> l5 { q' <= 0, r' <= 0, x' <= x }
t4: l4 -> l4 { p' <= p - 1, q' <= q, r' <= r, x' <= x }
t5: l4 -> l5 { q' <= 0, r' <= 0, x' <= x }
t6: l5 -> l1 { q' <= q, r' <= r, x' <= x }
tx: l1 -> le { }
)";

  /// [T] Fig. 3.14 (b), p. 66: s_SFD_process (loopus-spec E6, D20)
  static constexpr const char *const s_sfd_process = R"(
var p m
const n
entry lb
exit le
t0: lb -> l1 { p' <= n, m' <= 0 }
t1: l1 -> l2 { m' <= m, p' <= p - 1 }
t2: l2 -> l6 { m' <= m + 1, p' <= p }
t3: l6 -> l1 { m' <= m, p' <= p }
t4: l2 -> l3 { m' <= m, p' <= p }
t5: l3 -> l6 { m' <= m, p' <= p }
t6: l3 -> l4 { m' <= m, p' <= p }
t7: l4 -> l5 { m' <= m - 1, p' <= p }
t8: l5 -> l4 { m' <= m, p' <= p }
t9: l5 -> l6 { m' <= m, p' <= p + 1 }
t10: l1 -> le { }
)";

  /// [T] Fig. 3.15 (a), p. 71: path sensitivity, constant resets
  /// (loopus-spec D8)
  static constexpr const char *const path_sensitive_constant_a = R"(
var x y z
const n
entry lb
exit le
t0: lb -> l1 { x' <= 1, y' <= n, z' <= n }
t1: l1 -> l2 { x' <= x - 1, y' <= y, z' <= z }
t2: l2 -> l3 { x' <= n, y' <= y - 1, z' <= z }
t3: l2 -> l3 { x' <= x, y' <= y, z' <= z - 1 }
t4: l3 -> l3 { x' <= x - 1, y' <= y, z' <= z }
t5: l3 -> l1 { x' <= x + 1, y' <= y, z' <= z }
tx: l1 -> le { }
)";

  /// [T] Fig. 3.15 (b), p. 71 (loopus-spec D8)
  static constexpr const char *const path_sensitive_constant_b = R"(
var x y z
const n
entry lb
exit le
t0: lb -> l1 { x' <= 1, y' <= n, z' <= n }
t1: l1 -> l2 { x' <= x - 1, y' <= y - 1, z' <= z }
t2: l2 -> l3 { x' <= n, y' <= y, z' <= z - 1 }
t3: l2 -> l3 { x' <= x, y' <= y - 1, z' <= z }
t4: l1 -> l1 { x' <= x - 1, y' <= y, z' <= z }
t5: l3 -> l1 { x' <= x + 1, y' <= y, z' <= z }
tx: l1 -> le { }
)";

  /// [T] Fig. 3.16 (a), p. 73: path sensitivity (loopus-spec D9)
  static constexpr const char *const path_sensitive_a = R"(
var x y z
const n
entry lb
exit le
t0: lb -> l1 { x' <= 1, y' <= n }
t1: l1 -> l2 { x' <= x - 1, y' <= y - 1 }
t2: l2 -> l3 { x' <= n, y' <= y }
t3: l2 -> l3 { x' <= x, y' <= y }
t5: l3 -> l4 { x' <= x + 1, y' <= y, z' <= x }
t6: l4 -> l5 { x' <= x, y' <= y, z' <= z }
t4: l5 -> l5 { x' <= x, y' <= y, z' <= z - 1 }
t7: l5 -> l1 { x' <= x, y' <= y }
tx: l1 -> le { }
)";

  /// [T] Fig. 3.16 (b), p. 73 (loopus-spec D10)
  static constexpr const char *const path_sensitive_b = R"(
var x y z
const n
entry lb
exit le
t0: lb -> l1 { x' <= 1, y' <= n }
t1: l1 -> l2 { x' <= x - 1, y' <= y - 1 }
t2: l2 -> l3 { x' <= n, y' <= y }
t3: l2 -> l3 { x' <= x, y' <= y }
t5: l3 -> l4 { x' <= x + 1, y' <= y }
t6: l4 -> l5 { x' <= x, y' <= y, z' <= x }
t4: l5 -> l5 { x' <= x, y' <= y, z' <= z - 1 }
t7: l5 -> l1 { x' <= x, y' <= y }
tx: l1 -> le { }
)";

  /// [T] Fig. 1.5 (b), p. 17 (loopus-spec E7, Q12)
  static constexpr const char *const minimal_path_sensitive = R"(
var i x
const n
entry lb
exit le
t0: lb -> l1 { i' <= n, x' <= n + 1 }
t1: l1 -> l2 { i' <= i, x' <= x - 1 }
t2: l2 -> l2 { i' <= i, x' <= x - 1 }
t3: l2 -> l1 { i' <= i - 1, x' <= x + 1 }
tx: l1 -> le { }
)";

  /// [T] Fig. 4.11 (c), p. 96: local bound sets (loopus-spec D11)
  static constexpr const char *const local_bound_set = R"(
var x y
const n
entry lb
exit le
t0: lb -> l1 { x' <= n, y' <= 0 }
t1: l1 -> l2 { x' <= x, y' <= y - 1 }
t2: l1 -> l2 { x' <= x - 1, y' <= y + 1 }
t3: l2 -> l1 { x' <= x, y' <= y }
tx: l1 -> le { }
)";

  /// [T] Fig. 4.12 (b), p. 98: break statement (loopus-spec D12)
  static constexpr const char *const break_statement = R"(
var x
const n
entry lb
exit le
t0: lb -> l1 { x' <= n }
t1: l1 -> l2 { x' <= x }
t2: l2 -> l1 { x' <= x - 1 }
t3: l2 -> le { }
)";

  /// [T] Fig. 4.13 (b), p. 101: SingleLinkCluster (loopus-spec D13)
  static constexpr const char *const single_link_cluster = R"(
var a b i
const n
entry lb
exit le
t0: lb -> l1 { a' <= n, b' <= 0 }
t1: l1 -> l2 { a' <= a - 1, b' <= b + 1 }
t2: l2 -> l3 { a' <= a, b' <= b - 1, i' <= n - 1 }
t3: l3 -> l4 { a' <= a, b' <= b, i' <= i }
t4: l3 -> l4 { a' <= a - 1, b' <= b + 1, i' <= i }
t5: l4 -> l3 { a' <= a, b' <= b, i' <= i - 1 }
t6: l3 -> l2 { a' <= a, b' <= b }
t7: l2 -> l1 { a' <= a, b' <= b }
tx: l1 -> le { }
)";

  /// [T] Fig. 4.2, p. 85: decrement by 2 with the norm [i+1]
  /// (loopus-spec D14)
  static constexpr const char *const decrement_by_two = R"(
var j i [i+1]
const n
entry lb
exit le
t0: lb -> l1 { j' <= n, i' <= 0, [i+1]' <= 0 + 1 }
t1: l1 -> l1 { j' <= j - 1, i' <= i + 1, [i+1]' <= [i+1] + 1 }
t2: l1 -> l2 { i' <= i, [i+1]' <= [i+1] }
t3: l2 -> l2 { i' <= i - 1, [i+1]' <= [i+1] - 2 }
tx: l2 -> le { }
)";

  /// [T] Fig. 4.10 (c), p. 95: symbolic increment (loopus-spec D15)
  static constexpr const char *const symbolic_increment = R"(
var j i
const n c
entry lb
exit le
t0: lb -> l1 { j' <= n, i' <= 0 }
t1: l1 -> l1 { j' <= j - 1, i' <= i + c }
t2: l1 -> l2 { j' <= j, i' <= i }
t3: l2 -> l2 { j' <= j, i' <= i - 1 }
tx: l2 -> le { }
)";

  /// [T] Fig. 4.14 (b), p. 105 (loopus-spec D16)
  static constexpr const char *const variable_increment_b = R"(
var j i x
const n
entry lb
exit le
t0: lb -> l1 { j' <= n, i' <= 0, x' <= 0 }
t1: l1 -> l1 { j' <= j - 1, i' <= i + 2 }
t2: l1 -> l2 { j' <= j, i' <= i }
t3: l2 -> l2 { j' <= j }
tx: l2 -> le { }
)";

  /// [T] Fig. 4.14 (c), p. 105 (loopus-spec D16). The figure writes [i] on
  /// τ1, τ2 and τ3 where Table 4.8 and the program use [x]; we use [x] (see
  /// loopus-spec errata). [2*n] is a symbolic constant.
  static constexpr const char *const variable_increment_c = R"(
var j i x
const n [2*n]
entry lb
exit le
t0: lb -> l1 { j' <= n, i' <= 0, x' <= 0 }
t1: l1 -> l1 { j' <= j - 1, x' <= x + [2*n] }
t2: l1 -> l2 { j' <= j, x' <= x }
t3: l2 -> l2 { j' <= j, x' <= x - 1 }
tx: l2 -> le { }
)";

  /// [T] Fig. 4.15 (b), p. 108 (loopus-spec D17). The figure has
  /// [i]' <= [i] - 1 on τ3, which contradicts the program (i-- is outside
  /// the inner loop) and Table 4.9 (ζ(τ3) = [j]); we use [i]' <= [i] (see
  /// loopus-spec errata).
  static constexpr const char *const precise_variable_bound = R"(
var i x j
const n
entry lb
exit le
t0: lb -> l1 { i' <= n, x' <= 0 }
t1: l1 -> l2 { i' <= i, x' <= 0, j' <= n }
t3: l2 -> l2 { i' <= i, x' <= x + 1, j' <= j - 1 }
t4: l2 -> l1 { i' <= i - 1, x' <= x }
tx: l1 -> le { }
)";

  /// [F] Fig. 2, Example B, p. 4 (loopus-spec D18)
  static constexpr const char *const fmcad_b = R"(
var i j l k
const n
entry lb
exit le
t0: lb -> l1 { i' <= n, j' <= 0, l' <= n, k' <= 0 }
t1: l1 -> l1 { i' <= i - 1, j' <= j, l' <= l, k' <= k + 1 }
t2: l1 -> l1 { i' <= i, j' <= k, l' <= l - 1, k' <= k }
t3: l1 -> l1 { i' <= i, j' <= j - 1, l' <= l, k' <= k }
tx: l1 -> le { }
)";

  /// [F] Fig. 2, Example C, p. 4 (loopus-spec D19)
  static constexpr const char *const fmcad_c = R"(
var i r k
const n
entry lb
exit le
t0: lb -> l1 { i' <= n, r' <= n }
t1: l1 -> l2 { i' <= i, r' <= r, k' <= r }
t2: l2 -> l2 { i' <= i, r' <= r, k' <= k - 1 }
t3: l2 -> l1 { i' <= i - 1, r' <= 0 }
tx: l1 -> le { }
)";
};

#endif // CPROVER_BOUND_ANALYSIS_PAPER_DCPS_H
