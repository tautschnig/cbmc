/*******************************************************************\

Module: Unit tests for union_find

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Unit tests for unsigned_union_find

#include <util/union_find.h>

#include <testing-utils/use_catch.h>

TEST_CASE("Isolating a node keeps the other members together", "[core][util]")
{
  unsigned_union_find uuf;
  uuf.resize(4);
  // Build {0, 1, 2, 3} such that 2 is an inner node of the tree with 3 as
  // its child: equal-sized sets make the first argument the root.
  uuf.make_union(0, 1);
  uuf.make_union(2, 3);
  uuf.make_union(0, 2);
  // Do not call find(3) here: path compression would make 0 its parent.
  REQUIRE(uuf.count(0) == 4);

  uuf.isolate(2);

  REQUIRE(uuf.count(2) == 1);
  REQUIRE_FALSE(uuf.same_set(2, 3));
  REQUIRE(uuf.same_set(3, 0));
  REQUIRE(uuf.same_set(1, 0));
  REQUIRE(uuf.count(0) == 3);

  // Isolating the remaining members must keep the counts consistent.
  uuf.isolate(3);
  REQUIRE(uuf.count(0) == 2);
  uuf.isolate(1);
  REQUIRE(uuf.count(0) == 1);
  uuf.isolate(0);
  REQUIRE(uuf.count_roots() == 4);
}

TEST_CASE("Isolating a root re-roots the set", "[core][util]")
{
  unsigned_union_find uuf;
  uuf.resize(3);
  uuf.make_union(0, 1);
  uuf.make_union(0, 2);
  REQUIRE(uuf.find(1) == 0);

  uuf.isolate(0);

  REQUIRE(uuf.count(0) == 1);
  REQUIRE(uuf.same_set(1, 2));
  REQUIRE(uuf.count(1) == 2);
  REQUIRE_FALSE(uuf.same_set(0, 1));
}
