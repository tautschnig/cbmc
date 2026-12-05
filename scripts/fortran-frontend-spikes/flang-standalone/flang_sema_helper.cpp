/// \file
/// Spike: a stand-alone program, statically linked against Flang's
/// parser, semantics and evaluation libraries, that parses and checks one
/// Fortran file without the flang driver. It prints one line per
/// assignment statement with the declared type of the left-hand side,
/// taken from the resolved symbol, followed by a summary line.
///
/// Usage: flang_sema_helper [-fixed|-free] [-I dir]... file

#include <cstdlib>
#include <string>
#include <vector>

#include "flang/Common/Fortran-features.h"
#include "flang/Common/LangOptions.h"
#include "flang/Common/default-kinds.h"
#include "flang/Evaluate/target.h"
#include "flang/Parser/parse-tree-visitor.h"
#include "flang/Parser/parse-tree.h"
#include "flang/Parser/parsing.h"
#include "flang/Parser/provenance.h"
#include "flang/Parser/tools.h"
#include "flang/Semantics/semantics.h"
#include "flang/Semantics/symbol.h"
#include "flang/Semantics/type.h"
#include "llvm/Support/raw_ostream.h"

namespace
{
struct assignment_visitort
{
  const Fortran::parser::AllCookedSources &cooked;
  std::size_t count = 0;

  template <typename A>
  bool Pre(const A &)
  {
    return true;
  }
  template <typename A>
  void Post(const A &)
  {
  }

  bool Pre(const Fortran::parser::AssignmentStmt &stmt)
  {
    const auto &var = std::get<Fortran::parser::Variable>(stmt.t);
    const Fortran::parser::Name &name = Fortran::parser::GetLastName(var);
    ++count;
    std::string type = "<no symbol>";
    if(name.symbol != nullptr)
    {
      const Fortran::semantics::DeclTypeSpec *t = name.symbol->GetType();
      type = t != nullptr ? t->AsFortran() : "<untyped>";
    }
    std::string where = "?";
    if(auto pos = cooked.GetSourcePositionRange(name.source))
      where = std::to_string(pos->first.line);
    llvm::outs() << "assign line " << where << ": " << name.ToString() << " : "
                 << type << '\n';
    return true;
  }
};
} // namespace

int main(int argc, char **argv)
{
  Fortran::parser::Options options;
  std::vector<std::string> search;
  std::string path;
  bool form_given = false;
  for(int i = 1; i < argc; ++i)
  {
    std::string arg = argv[i];
    if(arg == "-fixed")
      options.isFixedForm = form_given = true;
    else if(arg == "-free")
    {
      options.isFixedForm = false;
      form_given = true;
    }
    else if(arg == "-I" && i + 1 < argc)
      search.push_back(argv[++i]);
    else
      path = arg;
  }
  if(path.empty())
  {
    llvm::errs() << "usage: flang_sema_helper [-fixed|-free] [-I dir] file\n";
    return 2;
  }
  if(!form_given)
  {
    std::string suffix = path.substr(path.rfind('.') + 1);
    options.isFixedForm = suffix == "f" || suffix == "for" || suffix == "f77";
  }
  // The same predefinitions the flang driver uses for a plain compile.
  options.predefinitions.emplace_back("__flang__", "1");
  options.searchDirectories = search;

  Fortran::common::LanguageFeatureControl features;
  Fortran::common::LangOptions lang_options;
  Fortran::common::IntrinsicTypeDefaultKinds default_kinds;
  Fortran::parser::AllSources all_sources;
  Fortran::parser::AllCookedSources all_cooked{all_sources};
  Fortran::parser::Parsing parsing{all_cooked};

  parsing.Prescan(path, options);
  if(parsing.messages().AnyFatalError())
  {
    parsing.messages().Emit(llvm::errs(), all_cooked);
    return 1;
  }
  parsing.Parse(llvm::outs());
  // The same acceptance test as the flang driver (FrontendActions.cpp).
  if(
    !parsing.parseTree().has_value() || !parsing.consumedWholeFile() ||
    parsing.messages().AnyFatalError())
  {
    parsing.messages().Emit(llvm::errs(), all_cooked);
    return 1;
  }

  Fortran::semantics::SemanticsContext context{
    default_kinds, features, lang_options, all_cooked};
  std::vector<std::string> intrinsic_dirs{INTRINSIC_MODULE_DIR};
  context.set_searchDirectories(search).set_intrinsicModuleDirectories(
    intrinsic_dirs);
  // What Fortran::tools::setUpTargetCharacteristics sets for x86-64; that
  // function needs an llvm::TargetMachine, which this spike avoids.
  auto &target = context.targetCharacteristics();
  target.set_ieeeFeature(Fortran::evaluate::IeeeFeature::Halting, true);
  for(int kind : {3, 4, 8})
    target.set_hasSubnormalFlushingControl(kind);
  Fortran::semantics::Semantics semantics{context, *parsing.parseTree()};
  semantics.Perform();
  semantics.EmitMessages(llvm::errs());
  if(semantics.AnyFatalError())
    return 1;

  assignment_visitort visitor{all_cooked};
  Fortran::parser::Walk(*parsing.parseTree(), visitor);
  llvm::outs() << "ok: " << visitor.count << " assignments\n";
  return 0;
}
