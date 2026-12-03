/*******************************************************************\

Module: Unit tests for cfg_dominators_templatet

Author: Michael Tautschnig

\*******************************************************************/

#include <util/std_expr.h>

#include <analyses/cfg_dominators.h>
#include <testing-utils/use_catch.h>

#include <algorithm>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

/// Make a goto program of \p size instructions that consists of skips,
/// conditional and unconditional jumps to random targets and assumptions of
/// false. The last instruction is END_FUNCTION or, if \p end_with_goto is set,
/// a jump (so that the last program point, which is an exit for
/// post-dominators, may have successors).
static goto_programt
random_program(std::mt19937 &generator, std::size_t size, bool end_with_goto)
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
  if(end_with_goto)
  {
    program.add(
      goto_programt::make_goto(program.instructions.end(), condition));
  }
  else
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

/// (Post-)dominators computed from their definition: program point `a`
/// dominates program point `b` if `b` is reachable from an entry node and `b`
/// is `a` or is not reachable from an entry node once `a` is removed. The
/// entry node is the first program point; for post-dominators, the edges are
/// reversed and the entry nodes are the last program point and the program
/// points without successors other than themselves. Edges into entry nodes
/// are ignored.
class reference_dominatorst
{
public:
  reference_dominatorst(const goto_programt &program, bool post_dom)
    : size(program.instructions.size()), successors(size)
  {
    std::vector<std::set<std::size_t>> out(size);
    for(auto it = program.instructions.begin();
        it != program.instructions.end();
        ++it)
    {
      for(const auto &successor : program.get_successors(it))
        out[it->location_number].insert(successor->location_number);
    }

    is_entry.assign(size, false);
    if(post_dom)
    {
      is_entry[size - 1] = true;
      for(std::size_t i = 0; i < size; ++i)
      {
        if(out[i].empty() || out[i] == std::set<std::size_t>{i})
          is_entry[i] = true;
      }
    }
    else
      is_entry[0] = true;

    for(std::size_t i = 0; i < size; ++i)
    {
      for(const std::size_t j : out[i])
      {
        if(post_dom)
        {
          if(!is_entry[i])
            successors[j].push_back(i);
        }
        else if(!is_entry[j])
          successors[i].push_back(j);
      }
    }
  }

  bool reachable(std::size_t b) const
  {
    return reachable_without(size)[b];
  }

  bool dominates(std::size_t a, std::size_t b) const
  {
    return reachable(b) && (a == b || !reachable_without(a)[b]);
  }

private:
  std::size_t size;
  std::vector<bool> is_entry;
  std::vector<std::vector<std::size_t>> successors;

  /// The program points that are reachable from the entry nodes without
  /// passing through \p removed
  std::vector<bool> reachable_without(std::size_t removed) const
  {
    std::vector<bool> reached(size, false);
    std::vector<std::size_t> worklist;
    for(std::size_t i = 0; i < size; ++i)
    {
      if(is_entry[i] && i != removed)
      {
        reached[i] = true;
        worklist.push_back(i);
      }
    }
    while(!worklist.empty())
    {
      const std::size_t i = worklist.back();
      worklist.pop_back();
      for(const std::size_t j : successors[i])
      {
        if(j != removed && !reached[j])
        {
          reached[j] = true;
          worklist.push_back(j);
        }
      }
    }
    return reached;
  }
};

/// Check \p dominators against \p reference on all program points of
/// \p program: reachability, dominance of all pairs, the chain of dominators
/// and the immediate dominator.
template <class dominatorst>
static void check_dominators(
  const goto_programt &program,
  const dominatorst &dominators,
  const reference_dominatorst &reference)
{
  const auto &instructions = program.instructions;
  for(auto rhs = instructions.cbegin(); rhs != instructions.cend(); ++rhs)
  {
    const std::size_t b = rhs->location_number;
    INFO("program point " << b);
    REQUIRE(dominators.program_point_reachable(rhs) == reference.reachable(b));

    std::set<std::size_t> expected_dominators;
    for(auto lhs = instructions.cbegin(); lhs != instructions.cend(); ++lhs)
    {
      const std::size_t a = lhs->location_number;
      INFO("dominator " << a);
      REQUIRE(dominators.dominates(lhs, rhs) == reference.dominates(a, b));
      if(reference.dominates(a, b))
        expected_dominators.insert(a);
    }

    // the dominators of rhs, nearest first, each one the immediate dominator
    // of the previous one
    std::vector<goto_programt::const_targett> chain;
    for(const auto &dominator : dominators.dominators(rhs))
      chain.push_back(dominator);
    std::set<std::size_t> chain_numbers;
    for(const auto &dominator : chain)
      chain_numbers.insert(dominator->location_number);
    REQUIRE(chain_numbers == expected_dominators);
    REQUIRE(chain_numbers.size() == chain.size());
    if(!chain.empty())
      REQUIRE(chain.front() == rhs);
    for(std::size_t i = 0; i < chain.size(); ++i)
    {
      const auto immediate_dominator = dominators.immediate_dominator(chain[i]);
      if(i + 1 < chain.size())
      {
        REQUIRE(immediate_dominator.has_value());
        REQUIRE(*immediate_dominator == chain[i + 1]);
        REQUIRE_FALSE(dominators.dominates(chain[i], chain[i + 1]));
      }
      else
        REQUIRE_FALSE(immediate_dominator.has_value());
    }
    if(chain.empty())
      REQUIRE_FALSE(dominators.immediate_dominator(rhs).has_value());
  }
}

TEST_CASE(
  "Dominators agree with their definition",
  "[core][analyses][cfg_dominators]")
{
  std::mt19937 generator{20261203};
  std::uniform_int_distribution<std::size_t> size{1, 40};
  for(int round = 0; round < 1000; ++round)
  {
    const goto_programt program =
      random_program(generator, size(generator), round % 4 == 3);

    std::ostringstream program_text;
    program.output(program_text);
    INFO(program_text.str());

    cfg_dominatorst dominators;
    dominators(program);
    check_dominators(
      program, dominators, reference_dominatorst{program, false});

    cfg_post_dominatorst post_dominators;
    post_dominators(program);
    check_dominators(
      program, post_dominators, reference_dominatorst{program, true});
  }
}

TEST_CASE("Dominators of a mutable program", "[core][analyses][cfg_dominators]")
{
  std::mt19937 generator{20261204};
  goto_programt program = random_program(generator, 30, false);

  cfg_dominatorst dominators;
  dominators(program);
  cfg_dominators_templatet<goto_programt, goto_programt::targett, false>
    mutable_dominators;
  mutable_dominators(program);

  for(auto lhs = program.instructions.begin();
      lhs != program.instructions.end();
      ++lhs)
  {
    for(auto rhs = program.instructions.begin();
        rhs != program.instructions.end();
        ++rhs)
    {
      REQUIRE(
        mutable_dominators.dominates(lhs, rhs) ==
        dominators.dominates(lhs, rhs));
    }
  }
}

TEST_CASE(
  "Program points of other programs dominate nothing",
  "[core][analyses][cfg_dominators]")
{
  goto_programt program;
  program.add(goto_programt::make_skip());
  program.add(goto_programt::make_end_function());
  program.update();

  // the same location numbers, and location numbers out of range
  goto_programt other_program;
  for(int i = 0; i < 4; ++i)
    other_program.add(goto_programt::make_skip());
  other_program.update();

  cfg_dominatorst dominators;
  dominators(program);
  cfg_post_dominatorst post_dominators;
  post_dominators(program);

  for(auto other = other_program.instructions.cbegin();
      other != other_program.instructions.cend();
      ++other)
  {
    for(auto it = program.instructions.cbegin();
        it != program.instructions.cend();
        ++it)
    {
      REQUIRE_FALSE(dominators.dominates(other, it));
      REQUIRE_FALSE(post_dominators.dominates(other, it));
    }
  }
}

TEST_CASE(
  "Post-dominators with loops and several exits",
  "[core][analyses][cfg_dominators]")
{
  // 0: IF c THEN GOTO 3
  // 1: SKIP
  // 2: GOTO 1 (a loop from which no exit is reachable)
  // 3: IF c THEN GOTO 5
  // 4: GOTO 4 (a self loop, which is an exit)
  // 5: END_FUNCTION
  goto_programt program;
  const symbol_exprt condition{ID_cond, bool_typet{}};
  const auto end_of_program = program.instructions.end();
  auto i0 = program.add(goto_programt::make_goto(end_of_program, condition));
  const auto i1 = program.add(goto_programt::make_skip());
  const auto i2 = program.add(goto_programt::make_goto(i1, true_exprt{}));
  auto i3 = program.add(goto_programt::make_goto(end_of_program, condition));
  auto i4 = program.add(goto_programt::make_goto(end_of_program, true_exprt{}));
  const auto i5 = program.add(goto_programt::make_end_function());
  i0->set_target(i3);
  i3->set_target(i5);
  i4->set_target(i4);
  program.update();

  cfg_post_dominatorst post_dominators;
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

  REQUIRE(post_dominators.immediate_dominator(i0) == i3);
  REQUIRE_FALSE(post_dominators.immediate_dominator(i3).has_value());
  REQUIRE_FALSE(post_dominators.immediate_dominator(i1).has_value());
  REQUIRE(post_dominators.dominators(i1).empty());
  REQUIRE(post_dominators.entry_node == i5);

  // each line lists the post-dominators of one program point
  std::ostringstream output;
  post_dominators.output(output);
  std::vector<std::string> lines;
  std::istringstream output_lines{output.str()};
  for(std::string line; std::getline(output_lines, line);)
    lines.push_back(line);
  REQUIRE(lines.size() == 6);
  REQUIRE(
    (lines[0] == "0 post-dominated by 0, 3" ||
     lines[0] == "0 post-dominated by 3, 0"));
  REQUIRE(lines[1] == "1 post-dominated by ");
  REQUIRE(lines[3] == "3 post-dominated by 3");
  REQUIRE(lines[4] == "4 post-dominated by 4");
}
