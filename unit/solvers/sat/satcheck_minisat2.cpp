/*******************************************************************\

Module: Unit tests for satcheck_minisat2

Author: Peter Schrammel

\*******************************************************************/

/// \file
/// Unit tests for satcheck_minisat2

#ifdef HAVE_MINISAT2

#  include <testing-utils/use_catch.h>

#  include <solvers/prop/literal.h>
#  include <solvers/sat/satcheck_minisat2.h>
#  include <util/cout_message.h>

SCENARIO("satcheck_minisat2", "[core][solvers][sat][satcheck_minisat2]")
{
  console_message_handlert message_handler;
  message_handler.set_verbosity(0);

  GIVEN("A satisfiable formula f")
  {
    satcheck_minisat_no_simplifiert satcheck(message_handler);
    literalt f = satcheck.new_variable();
    satcheck.l_set_to_true(f);

    THEN("is indeed satisfiable")
    {
      REQUIRE(satcheck.prop_solve() == propt::resultt::P_SATISFIABLE);
    }
    THEN("is unsatisfiable under a false assumption")
    {
      bvt assumptions;
      assumptions.push_back(const_literal(false));
      REQUIRE(
        satcheck.prop_solve(assumptions) == propt::resultt::P_UNSATISFIABLE);
    }
  }

  GIVEN("An unsatisfiable formula f && !f")
  {
    satcheck_minisat_no_simplifiert satcheck(message_handler);
    literalt f = satcheck.new_variable();
    satcheck.l_set_to_true(satcheck.land(f, !f));

    THEN("is indeed unsatisfiable")
    {
      REQUIRE(satcheck.prop_solve() == propt::resultt::P_UNSATISFIABLE);
    }
  }

  GIVEN("An unsatisfiable formula false implied by a")
  {
    satcheck_minisat_no_simplifiert satcheck(message_handler);
    literalt a = satcheck.new_variable();
    literalt a_implies_false = satcheck.lor(!a, const_literal(false));
    satcheck.l_set_to_true(a_implies_false);

    THEN("is indeed unsatisfiable under assumption a")
    {
      bvt assumptions;
      assumptions.push_back(a);
      REQUIRE(
        satcheck.prop_solve(assumptions) == propt::resultt::P_UNSATISFIABLE);
    }
    THEN("is still unsatisfiable under assumption a and true")
    {
      bvt assumptions;
      assumptions.push_back(const_literal(true));
      assumptions.push_back(a);
      REQUIRE(
        satcheck.prop_solve(assumptions) == propt::resultt::P_UNSATISFIABLE);
    }
    THEN("becomes satisfiable when assumption a is lifted")
    {
      bvt assumptions;
      REQUIRE(
        satcheck.prop_solve(assumptions) == propt::resultt::P_SATISFIABLE);
    }
  }

  GIVEN("A formula a || b with values that the decisions should try first")
  {
    satcheck_minisat_no_simplifiert satcheck(message_handler);
    literalt a = satcheck.new_variable();
    literalt b = satcheck.new_variable();
    satcheck.lcnf({a, b});

    THEN("the model has the preferred values (MiniSat's would be a false)")
    {
      satcheck.set_polarity(a, true);
      // (through a negated literal: b false)
      satcheck.set_polarity(!b, true);
      REQUIRE(satcheck.prop_solve() == propt::resultt::P_SATISFIABLE);
      REQUIRE(satcheck.l_get(a).is_true());
      REQUIRE(satcheck.l_get(b).is_false());
    }
    THEN("the model has the other preferred values")
    {
      satcheck.set_polarity(!a, true);
      satcheck.set_polarity(b, true);
      REQUIRE(satcheck.prop_solve() == propt::resultt::P_SATISFIABLE);
      REQUIRE(satcheck.l_get(a).is_false());
      REQUIRE(satcheck.l_get(b).is_true());
    }
  }

  GIVEN("A formula solved repeatedly, simplifying on the first solve only")
  {
    satcheck_minisat_simplifiert satcheck(message_handler);
    satcheck.set_simplify_once(true);
    // (a || b) && (!a || c), with a, b, c the variables that the solves
    // after the first use
    literalt a = satcheck.new_variable();
    literalt b = satcheck.new_variable();
    literalt c = satcheck.new_variable();
    literalt d = satcheck.new_variable();
    for(const literalt l : {a, b, c})
      satcheck.set_frozen(l);
    satcheck.lcnf({a, b});
    satcheck.lcnf({!a, c});
    // (d only in clauses that the simplification may eliminate)
    satcheck.lcnf({d, b});

    THEN("each solve gives the result for its assumptions")
    {
      REQUIRE(satcheck.prop_solve() == propt::resultt::P_SATISFIABLE);
      REQUIRE(satcheck.prop_solve({!b, !c}) == propt::resultt::P_UNSATISFIABLE);
      REQUIRE(satcheck.prop_solve({!b}) == propt::resultt::P_SATISFIABLE);
      REQUIRE(satcheck.l_get(a).is_true());
      REQUIRE(satcheck.l_get(c).is_true());
      // a clause added after the simplification was turned off
      satcheck.lcnf({!c, !b});
      REQUIRE(satcheck.prop_solve({a}) == propt::resultt::P_SATISFIABLE);
      REQUIRE(satcheck.l_get(b).is_false());
      REQUIRE(satcheck.prop_solve({a, b}) == propt::resultt::P_UNSATISFIABLE);
    }
  }
}

#endif
