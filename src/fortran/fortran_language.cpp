/*******************************************************************\

Module: Fortran Language

Author: Kiro

\*******************************************************************/

/// \file
/// Fortran front-end: languaget interface.

#include "fortran_language.h"

#include <util/config.h>
#include <util/exception_utils.h>
#include <util/get_base_name.h>
#include <util/message.h>
#include <util/options.h>
#include <util/std_code.h>
#include <util/symbol_table_base.h>

#include <goto-programs/goto_functions.h>

#include <linking/static_lifetime_init.h>

#include "expr2fortran.h"
#include "fortran_parser.h"
#include "fortran_preprocess.h"
#include "fortran_source.h"
#include "fortran_typecheck.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

/// Resolve an INCLUDE line (F2023 6.4), whose search the standard leaves
/// to the processor, as gfortran 14 does: relative to the directory of
/// the file being compiled, also for an INCLUDE line in an included file,
/// then relative to each directory given with -I. The working directory
/// is not searched, unless it is the directory of the file being
/// compiled or given with -I. (Flang searches the directory of the
/// including file first, then the working directory.)
/// \param name: the file name as written in the INCLUDE line
/// \param source_file: the file being compiled
static std::optional<std::pair<std::string, std::string>>
load_include(const std::string &name, const std::string &source_file)
{
  std::vector<std::string> candidates;
  if(std::filesystem::path{name}.is_absolute())
    candidates.push_back(name);
  else
  {
    const auto directory = std::filesystem::path{source_file}.parent_path();
    candidates.push_back((directory / name).string());
    for(const auto &include_path : config.ansi_c.include_paths)
      candidates.push_back(
        (std::filesystem::path{include_path} / name).string());
  }
  for(const auto &candidate : candidates)
  {
    std::error_code ec;
    if(!std::filesystem::is_regular_file(candidate, ec))
      continue;
    std::ifstream in{candidate, std::ios::binary};
    if(in)
    {
      std::ostringstream contents;
      contents << in.rdbuf();
      return std::make_pair(candidate, contents.str());
    }
  }
  return {};
}

bool fortran_languaget::preprocess(
  std::istream &instream,
  const std::string &path,
  std::ostream &outstream,
  message_handlert &message_handler)
{
  const std::string source{
    std::istreambuf_iterator<char>{instream}, std::istreambuf_iterator<char>{}};
  if(!fortran_needs_preprocessing(path, source))
  {
    outstream << source;
    return false;
  }
  std::string preprocessed;
  if(fortran_preprocess(path, source, preprocessed, message_handler))
    return true;
  outstream << preprocessed;
  return false;
}

bool fortran_languaget::parse(
  std::istream &instream,
  const std::string &path,
  message_handlert &message_handler)
{
  messaget log{message_handler};
  parse_path = path;
  std::ostringstream preprocessed;
  if(preprocess(instream, path, preprocessed, message_handler))
    return true;
  const std::string source = preprocessed.str();
  try
  {
    const auto prescanned = fortran_prescan(
      source,
      path,
      fortran_source_form_from_path(path),
      [&path](const std::string &name, const std::string &)
      { return load_include(name, path); });
    for(const auto &warning : prescanned.warnings)
    {
      log.warning().source_location = prescanned.location(warning.first);
      log.warning() << warning.second << messaget::eom;
    }
    file = std::make_unique<fortran_filet>(fortran_parse(prescanned));
  }
  catch(const invalid_source_file_exceptiont &e)
  {
    log.error().source_location = e.get_source_location();
    log.error() << e.get_reason() << messaget::eom;
    return true;
  }
  return false;
}

/// The intrinsic modules of the standard (F2023 16.10.2, 17.1, 18.2).
/// gfortran also provides omp_lib, omp_lib_kinds and openacc as
/// intrinsic modules; here they are ordinary modules that a file has to
/// provide, as CBMC will have to model them.
static bool is_intrinsic_module(const std::string &name)
{
  static const std::set<std::string> intrinsic{
    "iso_fortran_env",
    "iso_c_binding",
    "ieee_exceptions",
    "ieee_arithmetic",
    "ieee_features"};
  return intrinsic.count(name) != 0;
}

static std::string module_entry(const std::string &module)
{
  return module + ".mod";
}

static std::string
submodule_entry(const std::string &ancestor, const std::string &submodule)
{
  return ancestor + "@" + submodule + ".smod";
}

/// The entry of the module or submodule that a SUBMODULE statement's
/// parent identifier `ancestor[:parent]` (R1418) names.
static std::string parent_entry(const std::string &parent)
{
  const auto colon = parent.find(':');
  if(colon == std::string::npos)
    return module_entry(parent);
  return submodule_entry(parent.substr(0, colon), parent.substr(colon + 1));
}

/// Adds the modules that USE statements of \p unit, its interface bodies
/// and its subprograms name, other than intrinsic ones. If a USE
/// statement without a module nature names a module that is both
/// intrinsic and nonintrinsic, it accesses the nonintrinsic one
/// (F2023 14.2.2p3); this would need knowledge of the other files, so
/// such a USE is taken to name the intrinsic module here.
static void
collect_uses(const fortran_program_unitt &unit, std::set<std::string> &modules)
{
  for(const auto &stmt : unit.statements)
  {
    if(stmt->kind == fortran_stmt_kindt::USE)
    {
      const auto &use = stmt->get<fortran_use_stmtt>();
      const bool intrinsic =
        use.nature == "intrinsic" ||
        (use.nature.empty() && is_intrinsic_module(use.module));
      if(!intrinsic)
        modules.insert(module_entry(use.module));
    }
    else if(stmt->kind == fortran_stmt_kindt::INTERFACE)
    {
      for(const auto &item : stmt->get<fortran_interface_blockt>().items)
      {
        if(item.body)
          collect_uses(*item.body, modules);
      }
    }
  }
  for(const auto &subprogram : unit.subprograms)
    collect_uses(*subprogram, modules);
}

/// \p module without the suffix `#n` that language_filest appends to
/// the name when two files provide the same module, for example two
/// files of the same base name in different directories.
static std::string without_collision_suffix(const std::string &module)
{
  const auto hash = module.rfind('#');
  if(
    hash == std::string::npos || hash + 1 == module.size() ||
    module.find_first_not_of("0123456789", hash + 1) != std::string::npos)
  {
    return module;
  }
  return module.substr(0, hash);
}

std::string
fortran_languaget::module_name(const fortran_program_unitt &unit) const
{
  using kindt = fortran_program_unitt::kindt;
  if(unit.kind != kindt::MODULE && unit.kind != kindt::SUBMODULE)
    return get_base_name(parse_path, true);
  const auto &first = unit.statements.front()->get<fortran_unit_stmtt>();
  if(unit.kind == kindt::MODULE)
    return module_entry(first.name);
  const std::string ancestor = first.parent.substr(0, first.parent.find(':'));
  return submodule_entry(ancestor, first.name);
}

void fortran_languaget::modules_provided(std::set<std::string> &modules)
{
  if(!file)
    return;
  for(const auto &unit : file->units)
    modules.insert(module_name(*unit));
}

void fortran_languaget::dependencies(
  const std::string &module,
  std::set<std::string> &modules)
{
  if(!file)
    return;
  const std::string name = without_collision_suffix(module);
  for(const auto &unit : file->units)
  {
    if(module_name(*unit) != name)
      continue;
    collect_uses(*unit, modules);
    if(unit->kind == fortran_program_unitt::kindt::SUBMODULE)
    {
      modules.insert(parent_entry(
        unit->statements.front()->get<fortran_unit_stmtt>().parent));
    }
  }
}

/// Reports a semantic error, which conversion throws.
static void report(
  const invalid_source_file_exceptiont &e,
  message_handlert &message_handler)
{
  messaget log{message_handler};
  log.error().source_location = e.get_source_location();
  log.error() << e.get_reason() << messaget::eom;
}

void fortran_languaget::set_language_options(
  const optionst &options,
  message_handlert &)
{
  auto enabled = [&options](const std::string &option)
  { return !options.is_set(option) || options.get_bool_option(option); };
  checks.bounds = enabled("bounds-check");
  checks.div_by_zero = enabled("div-by-zero-check");
}

bool fortran_languaget::interfaces(
  symbol_table_baset &symbol_table,
  message_handlert &message_handler)
{
  if(!file)
    return false;
  try
  {
    fortran_typecheckt{symbol_table, message_handler, checks}.add_interfaces(
      *file);
  }
  catch(const invalid_source_file_exceptiont &e)
  {
    report(e, message_handler);
    return true;
  }
  return false;
}

bool fortran_languaget::generate_support_functions(
  symbol_table_baset &symbol_table,
  message_handlert &message_handler)
{
  if(symbol_table.has_symbol(goto_functionst::entry_point()))
    return false;
  // the main program, if a Fortran file has one; otherwise, for
  // example, a C main function may call Fortran procedures
  const symbolt *main_program = symbol_table.lookup("MAIN__");
  if(
    main_program == nullptr || main_program->mode != ID_fortran ||
    main_program->value.is_nil())
  {
    return false;
  }
  if(config.main.has_value())
  {
    messaget log{message_handler};
    log.error() << "--function is not supported for Fortran programs yet"
                << messaget::eom;
    return true;
  }

  fortran_typecheckt::add_support_symbols(symbol_table);
  if(!symbol_table.has_symbol(INITIALIZE_FUNCTION))
  {
    symbolt initialize{
      INITIALIZE_FUNCTION, code_typet{{}, empty_typet{}}, ID_fortran};
    initialize.base_name = INITIALIZE_FUNCTION;
    initialize.pretty_name = INITIALIZE_FUNCTION;
    initialize.location = main_program->location;
    symbol_table.add(initialize);
  }
  static_lifetime_init(symbol_table, main_program->location);

  code_blockt body;
  const symbolt &initialize = symbol_table.lookup_ref(INITIALIZE_FUNCTION);
  body.add(code_function_callt{
    fortran_typecheckt::symbol_expr(initialize, main_program->location)});
  code_function_callt call{
    fortran_typecheckt::symbol_expr(*main_program, main_program->location)};
  call.add_source_location() = main_program->location;
  body.add(std::move(call));

  symbolt start{
    goto_functionst::entry_point(), code_typet{{}, empty_typet{}}, ID_fortran};
  start.base_name = goto_functionst::entry_point();
  start.pretty_name = goto_functionst::entry_point();
  start.value = std::move(body);
  symbol_table.add(start);
  return false;
}

bool fortran_languaget::typecheck(
  symbol_table_baset &symbol_table,
  const std::string &module,
  message_handlert &message_handler)
{
  if(!file)
    return false;
  const std::string name = without_collision_suffix(module);
  try
  {
    fortran_typecheckt::add_support_symbols(symbol_table);
    fortran_typecheckt{symbol_table, message_handler, checks}.convert(
      *file,
      [this, &name](const fortran_program_unitt &unit)
      { return module_name(unit) == name; });
  }
  catch(const invalid_source_file_exceptiont &e)
  {
    report(e, message_handler);
    return true;
  }
  return false;
}

void fortran_languaget::show_parse(std::ostream &out, message_handlert &)
{
  if(file)
    print_fortran(out, *file);
}

bool fortran_languaget::from_expr(
  const exprt &expr,
  std::string &code,
  const namespacet &ns)
{
  code = expr2fortran(expr, ns);
  return false;
}

bool fortran_languaget::from_type(
  const typet &type,
  std::string &code,
  const namespacet &ns)
{
  code = type2fortran(type, ns);
  return false;
}

bool fortran_languaget::to_expr(
  const std::string &,
  const std::string &,
  exprt &,
  const namespacet &,
  message_handlert &)
{
  return true;
}

std::unique_ptr<languaget> new_fortran_language()
{
  return std::make_unique<fortran_languaget>();
}
