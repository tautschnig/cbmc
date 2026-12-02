/*******************************************************************\

Module: Unit tests for cfg_dominator_tree_templatet

Author: Kiro

\*******************************************************************/

#include <util/std_expr.h>

#include <analyses/cfg_dominators.h>
#include <testing-utils/use_catch.h>

#include <random>
#include <sstream>
#include <vector>

typedef cfg_dominator_tree_templatet<
  const goto_programt,
  goto_programt::const_targett,
  false>
  cfg_dominator_treet;

/// Make a goto program of \p size instructions, ending in END_FUNCTION, that
/// consists of skips, conditional and unconditional jumps to random targets
/// and assumptions of false.
static goto_programt random_program(std::mt19937 &generator, std::size_t size)
{
  goto_programt program;
  const symbol_exprt condition{ID_cond, bool_typet{}};
  std::uniform_int_distribution<int> kind{0, 9};
  for(std::size_t i = 0; i + 1 < size; ++i)
  {
    switch(kind(generator))
    {
    case 0:
    case 1:
    case 2:
      program.add(
        goto_programt::make_goto(program.instructions.end(), condition));
      break;
    case 3:
      program.add(
        goto_programt::make_goto(program.instructions.end(), true_exprt{}));
      break;
    case 4:
      program.add(goto_programt::make_assumption(false_exprt{}));
      break;
    default:
      program.add(goto_programt::make_skip());
    }
  }
  program.add(goto_programt::make_end_function());

  std::vector<goto_programt::targett> instructions;
  for(auto it = program.instructions.begin(); it != program.instructions.end();
      ++it)
  {
    instructions.push_back(it);
  }
  std::uniform_int_distribution<std::size_t> target{0, size - 1};
  for(auto &instruction : program.instructions)
  {
    if(instruction.is_goto())
      instruction.set_target(instructions[target(generator)]);
  }
  program.update();

  return program;
}

/// Count the pairs of program points for which \p dominators and
/// \p dominator_tree disagree on dominance, and the program points for which
/// they disagree on reachability.
template <class dominatorst, class dominator_treet>
static std::size_t count_differences(
  const goto_programt &program,
  const dominatorst &dominators,
  const dominator_treet &dominator_tree)
{
  std::size_t differences = 0;
  const auto &instructions = program.instructions;
  for(auto lhs = instructions.cbegin(); lhs != instructions.cend(); ++lhs)
  {
    if(
      dominators.program_point_reachable(lhs) !=
      dominator_tree.program_point_reachable(lhs))
    {
      ++differences;
    }

    for(auto rhs = instructions.cbegin(); rhs != instructions.cend(); ++rhs)
    {
      if(dominators.dominates(lhs, rhs) != dominator_tree.dominates(lhs, rhs))
        ++differences;
    }
  }
  return differences;
}

TEST_CASE(
  "Dominator trees agree with dominator sets",
  "[core][analyses][cfg_dominators]")
{
  std::mt19937 generator{20261202};
  std::uniform_int_distribution<std::size_t> size{1, 40};
  for(int round = 0; round < 500; ++round)
  {
    const goto_programt program = random_program(generator, size(generator));

    std::ostringstream program_text;
    program.output(program_text);
    INFO(program_text.str());

    cfg_dominatorst dominators;
    dominators(program);
    cfg_dominator_treet dominator_tree;
    dominator_tree(program);
    REQUIRE(count_differences(program, dominators, dominator_tree) == 0);

    cfg_post_dominatorst post_dominators;
    post_dominators(program);
    cfg_post_dominator_treet post_dominator_tree;
    post_dominator_tree(program);
    REQUIRE(
      count_differences(program, post_dominators, post_dominator_tree) == 0);
  }
}

TEST_CASE(
  "Post-dominator tree with loops and several exits",
  "[core][analyses][cfg_dominators]")
{
  // 0: IF c THEN GOTO 3
  // 1: SKIP
  // 2: GOTO 1 (a loop from which no exit is reachable)
  // 3: IF c THEN GOTO 5
  // 4: GOTO 4 (a self loop, which is an exit node as in cfg_post_dominatorst)
  // 5: END_FUNCTION
  goto_programt program;
  const symbol_exprt condition{ID_cond, bool_typet{}};
  const auto end_of_program = program.instructions.end();
  auto i0 = program.add(goto_programt::make_goto(end_of_program, condition));
  const auto i1 = program.add(goto_programt::make_skip());
  auto i2 = program.add(goto_programt::make_goto(i1, true_exprt{}));
  auto i3 = program.add(goto_programt::make_goto(end_of_program, condition));
  auto i4 = program.add(goto_programt::make_goto(end_of_program, true_exprt{}));
  const auto i5 = program.add(goto_programt::make_end_function());
  i0->set_target(i3);
  i3->set_target(i5);
  i4->set_target(i4);
  program.update();

  cfg_post_dominator_treet post_dominators;
  post_dominators(program);

  REQUIRE(post_dominators.program_point_reachable(i0));
  REQUIRE_FALSE(post_dominators.program_point_reachable(i1));
  REQUIRE_FALSE(post_dominators.program_point_reachable(i2));
  REQUIRE(post_dominators.program_point_reachable(i4));

  // successors from which no exit is reachable do not count
  REQUIRE(post_dominators.dominates(i3, i0));
  REQUIRE_FALSE(post_dominators.dominates(i3, i1));
  REQUIRE_FALSE(post_dominators.dominates(i1, i1));
  REQUIRE_FALSE(post_dominators.dominates(i5, i3));
  REQUIRE_FALSE(post_dominators.dominates(i4, i3));
  REQUIRE(post_dominators.dominates(i3, i3));
  REQUIRE(post_dominators.dominates(i4, i4));
  REQUIRE(post_dominators.dominates(i5, i5));
}
