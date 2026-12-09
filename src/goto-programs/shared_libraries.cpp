/*******************************************************************\

Module: Load the shared libraries recorded in goto binaries

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Load the shared libraries recorded in goto binaries

#include "shared_libraries.h"

#include <util/cmdline.h>
#include <util/config.h>
#include <util/message.h>
#include <util/options.h>
#include <util/symbol_table_base.h>

#include <ansi-c/ansi_c_entry_point.h>
#include <ansi-c/c_object_factory_parameters.h>
#include <ansi-c/goto-conversion/goto_convert_functions.h>
#include <linking/static_lifetime_init.h>

#include "goto_model.h"
#include "link_goto_model.h"
#include "read_goto_binary.h"

#include <deque>
#include <filesystem>
#include <optional>
#include <set>
#include <system_error>

void parse_shared_library_options(const cmdlinet &cmdline, optionst &options)
{
  if(cmdline.isset("no-load-shared-libraries"))
    options.set_option("no-load-shared-libraries", true);

  if(cmdline.isset("shared-library-path"))
  {
    options.set_option(
      "shared-library-path", cmdline.get_values("shared-library-path"));
  }
}

/// Find the file of the shared library that \p reference refers to, trying
/// in this order: \p search_paths with the library's file name, the relative
/// path from the directory containing \p needed_by, the absolute path (which
/// only goto binaries of earlier versions and libraries without a relative
/// path record), and the library's file name in the directory containing
/// \p needed_by (where a library that is installed next to the libraries it
/// needs finds them, as with `$ORIGIN` in a `DT_RUNPATH`).
/// \return The canonical path of the library if it was found, else nothing.
static std::optional<std::string> find_shared_library(
  const shared_library_referencet &reference,
  const std::string &needed_by,
  const std::list<std::string> &search_paths)
{
  std::vector<std::filesystem::path> candidates;

  const std::filesystem::path file_name =
    std::filesystem::path{
      reference.absolute_path.empty() ? reference.relative_path
                                      : reference.absolute_path}
      .filename();
  if(!file_name.empty())
  {
    for(const auto &directory : search_paths)
      candidates.push_back(std::filesystem::path{directory} / file_name);
  }

  const std::filesystem::path needed_by_directory =
    canonical_shared_library_path(needed_by).parent_path();

  if(!reference.relative_path.empty())
    candidates.push_back(needed_by_directory / reference.relative_path);

  if(!reference.absolute_path.empty())
    candidates.emplace_back(reference.absolute_path);

  if(!file_name.empty())
    candidates.push_back(needed_by_directory / file_name);

  for(const auto &candidate : candidates)
  {
    std::error_code error;
    if(std::filesystem::is_regular_file(candidate, error))
      return canonical_shared_library_path(candidate.string()).string();
  }

  return {};
}

/// Return the path at which \p reference, recorded in \p needed_by, names the
/// library: its absolute path if it has one, else its relative path from the
/// directory containing \p needed_by.
static std::string reference_name(
  const shared_library_referencet &reference,
  const std::string &needed_by)
{
  if(!reference.absolute_path.empty() || reference.relative_path.empty())
    return reference.absolute_path;

  return (canonical_shared_library_path(needed_by).parent_path() /
          reference.relative_path)
    .lexically_normal()
    .generic_string();
}

/// A shared library that is needed, and the goto binary that needs it
struct needed_shared_libraryt
{
  shared_library_referencet reference;
  std::string needed_by;
};

/// State of \ref link_shared_libraries
struct shared_library_linkingt
{
  /// Shared libraries still to be linked, in breadth-first order
  std::deque<needed_shared_libraryt> queue;
  /// Canonical paths (or names, if not found) of the shared libraries seen
  std::set<std::string> visited;
  /// References to shared libraries that were not linked
  shared_library_referencest not_linked;
  /// Type updates for \ref finalize_linking
  replace_symbolt::expr_mapt type_updates;
  /// Whether any shared library was linked
  bool linked_any = false;
};

/// Read the goto program of the shared library in \p library_file, which
/// \p needed_by needs, queue the shared libraries that it records, and link
/// it into \p goto_model.
/// \return true on error, false otherwise
static bool link_shared_library(
  goto_modelt &goto_model,
  const std::string &library_file,
  const std::string &needed_by,
  shared_library_linkingt &linking,
  message_handlert &message_handler)
{
  messaget{message_handler}.status()
    << "Reading GOTO program of shared library '" << library_file
    << "' needed by '" << needed_by << "'" << messaget::eom;

  auto library_model = read_goto_binary(library_file, message_handler);
  if(!library_model.has_value())
    return true;

  for(auto &reference :
      get_shared_library_references(library_model->symbol_table))
  {
    linking.queue.push_back(
      needed_shared_libraryt{std::move(reference), library_file});
  }
  library_model->symbol_table.remove(SHARED_LIBRARIES_SYMBOL);

  auto updates =
    link_goto_model(goto_model, std::move(*library_model), message_handler);
  if(!updates.has_value())
    return true;

  linking.type_updates.insert(updates->begin(), updates->end());
  linking.linked_any = true;
  return false;
}

/// Find the shared library that \p needed refers to and link it into
/// \p goto_model, unless it was seen before. Keep the reference in
/// \p linking if the library is not found or has no goto program.
/// \return true on error, false otherwise
static bool link_needed_shared_library(
  goto_modelt &goto_model,
  const std::string &goto_binary_file,
  const std::list<std::string> &search_paths,
  const needed_shared_libraryt &needed,
  shared_library_linkingt &linking,
  message_handlert &message_handler)
{
  const std::string name = reference_name(needed.reference, needed.needed_by);
  const auto library_file =
    find_shared_library(needed.reference, needed.needed_by, search_paths);
  if(!linking.visited.insert(library_file.value_or(name)).second)
    return false;

  messaget log{message_handler};
  if(!library_file.has_value())
  {
    log.warning() << "shared library '" << name << "' needed by '"
                  << needed.needed_by << "' not found" << messaget::eom;
  }
  else if(!is_goto_binary(*library_file, message_handler))
  {
    log.warning() << "shared library '" << *library_file << "' needed by '"
                  << needed.needed_by << "' has no goto program"
                  << messaget::eom;
  }
  else
  {
    return link_shared_library(
      goto_model, *library_file, needed.needed_by, linking, message_handler);
  }

  // keep the reference, relative to the directory of goto_binary_file
  shared_library_referencest reference{needed.reference};
  rebase_shared_library_references(
    reference, needed.needed_by, goto_binary_file);
  linking.not_linked.push_back(reference.front());
  return false;
}

bool link_shared_libraries(
  goto_modelt &goto_model,
  const std::string &goto_binary_file,
  const std::list<std::string> &search_paths,
  message_handlert &message_handler)
{
  shared_library_linkingt linking;
  for(auto &reference : get_shared_library_references(goto_model.symbol_table))
  {
    linking.queue.push_back(
      needed_shared_libraryt{std::move(reference), goto_binary_file});
  }

  if(linking.queue.empty())
    return false;

  goto_model.symbol_table.remove(SHARED_LIBRARIES_SYMBOL);
  linking.visited.insert(
    canonical_shared_library_path(goto_binary_file).string());

  const auto initialize_function =
    goto_model.goto_functions.function_map.find(INITIALIZE_FUNCTION);
  const bool has_initialize_function =
    initialize_function != goto_model.goto_functions.function_map.end() &&
    initialize_function->second.body_available();

  for(; !linking.queue.empty(); linking.queue.pop_front())
  {
    // copy, as linking may add to the queue
    const needed_shared_libraryt needed = linking.queue.front();
    if(link_needed_shared_library(
         goto_model,
         goto_binary_file,
         search_paths,
         needed,
         linking,
         message_handler))
    {
      return true;
    }
  }

  set_shared_library_references(goto_model.symbol_table, linking.not_linked);

  if(!linking.linked_any)
    return false;

  finalize_linking(goto_model, linking.type_updates);

  // initialize the static objects of the libraries, too
  if(has_initialize_function)
    recreate_initialize_function(goto_model, message_handler);

  return false;
}

/// Determine whether \p goto_model has a body for main.
static bool has_main_body(const goto_modelt &goto_model)
{
  const auto main_function =
    goto_model.goto_functions.function_map.find(ID_main);
  return main_function != goto_model.goto_functions.function_map.end() &&
         main_function->second.body_available();
}

/// Generate the entry point of \p goto_model, which calls main, as goto-cc
/// does when it links an executable.
/// \return true on error, false otherwise
static bool
generate_entry_point(goto_modelt &goto_model, message_handlert &message_handler)
{
  messaget{message_handler}.status()
    << "Generating the entry point, as a shared library defines main"
    << messaget::eom;

  goto_model.unload(INITIALIZE_FUNCTION);
  if(ansi_c_entry_point(
       goto_model.symbol_table,
       message_handler,
       c_object_factory_parameterst{}))
  {
    return true;
  }

  for(const irep_idt function :
      {irep_idt{INITIALIZE_FUNCTION}, goto_functionst::entry_point()})
  {
    if(goto_model.symbol_table.has_symbol(function))
    {
      goto_convert(
        function,
        goto_model.symbol_table,
        goto_model.goto_functions,
        message_handler);
    }
  }
  goto_model.goto_functions.update();

  return false;
}

bool link_shared_libraries(
  goto_modelt &goto_model,
  const std::string &goto_binary_file,
  const optionst &options,
  message_handlert &message_handler)
{
  if(options.get_bool_option("no-load-shared-libraries"))
    return false;

  // goto-cc does not generate an entry point for an executable whose main
  // is defined in a shared library
  const bool needs_entry_point =
    !goto_model.symbol_table.has_symbol(goto_functionst::entry_point()) &&
    !has_main_body(goto_model) && !config.main.has_value();

  if(link_shared_libraries(
       goto_model,
       goto_binary_file,
       options.get_list_option("shared-library-path"),
       message_handler))
  {
    return true;
  }

  if(
    needs_entry_point && has_main_body(goto_model) &&
    goto_model.symbol_table.has_symbol(INITIALIZE_FUNCTION))
  {
    return generate_entry_point(goto_model, message_handler);
  }

  return false;
}
