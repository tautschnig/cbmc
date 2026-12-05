/// \file
/// Feasibility spike: a Flang front-end plugin that runs after semantic
/// analysis and prints, for every assignment statement, its source
/// line, the left-hand side's resolved symbol, and the type of the
/// right-hand side as computed by Flang's semantics.
///
/// Build: see build.sh. Run:
///   flang-20 -fc1 -load ./typed_assignments.so -plugin typed-assignments f.f90

#include "flang/Evaluate/expression.h"
#include "flang/Frontend/FrontendActions.h"
#include "flang/Frontend/FrontendPluginRegistry.h"
#include "flang/Parser/parse-tree-visitor.h"
#include "flang/Parser/parse-tree.h"
#include "flang/Parser/parsing.h"
#include "flang/Parser/tools.h"
#include "flang/Semantics/symbol.h"
#include "llvm/Support/raw_ostream.h"

using namespace Fortran;

namespace
{

struct Visitor
{
  const parser::AllCookedSources &cooked;
  llvm::raw_ostream &os;

  template <typename A>
  bool Pre(const A &)
  {
    return true;
  }
  template <typename A>
  void Post(const A &)
  {
  }

  bool Pre(const parser::AssignmentStmt &stmt)
  {
    const auto &var = std::get<parser::Variable>(stmt.t);
    const auto &expr = std::get<parser::Expr>(stmt.t);
    std::string where = "?";
    if(auto pos = cooked.GetSourcePositionRange(expr.source))
      where =
        std::string{*pos->first.path} + ":" + std::to_string(pos->first.line);
    std::string lhs = "?";
    if(const parser::Name *name = &parser::GetLastName(var))
    {
      lhs = name->ToString();
      if(name->symbol)
        lhs += " (symbol " + name->symbol->name().ToString() + ")";
    }
    std::string type = "<no typed expression>";
    if(expr.typedExpr && expr.typedExpr->v)
    {
      if(auto t = expr.typedExpr->v->GetType())
        type = t->AsFortran();
      std::string folded;
      llvm::raw_string_ostream fs{folded};
      expr.typedExpr->v->AsFortran(fs);
      type += " typed: " + fs.str();
    }
    os << where << ": " << lhs << " = <" << type << "> "
       << expr.source.ToString() << "\n";
    return true;
  }
};

class TypedAssignmentsAction : public Fortran::frontend::PluginParseTreeAction
{
  void executeAction() override
  {
    auto &parsing = getParsing();
    Visitor v{parsing.allCooked(), llvm::outs()};
    parser::Walk(*parsing.parseTree(), v);
  }
};

} // namespace

static Fortran::frontend::FrontendPluginRegistry::Add<TypedAssignmentsAction>
  X("typed-assignments", "Print assignments with Flang-computed types");
