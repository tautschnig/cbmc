/*******************************************************************\

Module: Compile and link source and object files.

Author: CM Wintersteiger

Date: June 2006

\*******************************************************************/

/// \file
/// Compile and link source and object files.

#include "compile.h"

#include <util/cmdline.h>
#include <util/config.h>
#include <util/get_base_name.h>
#include <util/prefix.h>
#include <util/run.h>
#include <util/symbol_table_builder.h>
#include <util/tempdir.h>
#include <util/tempfile.h>
#include <util/unicode.h>
#include <util/version.h>

#include <goto-programs/link_goto_model.h>
#include <goto-programs/name_mangler.h>
#include <goto-programs/read_goto_binary.h>
#include <goto-programs/write_goto_binary.h>

#include <ansi-c/ansi_c_entry_point.h>
#include <ansi-c/c_object_factory_parameters.h>
#include <ansi-c/goto-conversion/goto_convert_functions.h>
#include <langapi/language.h>
#include <langapi/language_file.h>
#include <langapi/mode.h>
#include <linking/linking.h>
#include <linking/static_lifetime_init.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>

#define DOTGRAPHSETTINGS  "color=black;" \
                          "orientation=portrait;" \
                          "fontsize=20;"\
                          "compound=true;"\
                          "size=\"30,40\";"\
                          "ratio=compress;"

/// reads and source and object files, compiles and links them into goto program
/// objects.
/// \return true on error, false otherwise
bool compilet::doit()
{
  add_compiler_specific_defines();

  // Parse command line for source and object file names
  for(const auto &arg : cmdline.args)
    if(add_input_file(arg))
      return true;

  for(const auto &library : libraries)
    add_library(library);

  log.statistics() << "No. of source files: " << source_files.size()
                   << messaget::eom;
  log.statistics() << "No. of object files: " << object_files.size()
                   << messaget::eom;

  // Work through the given source files

  if(source_files.empty() && object_files.empty())
  {
    log.error() << "no input files" << messaget::eom;
    return true;
  }

  if(mode==LINK_LIBRARY && !source_files.empty())
  {
    log.error() << "cannot link source files" << messaget::eom;
    return true;
  }

  if(mode==PREPROCESS_ONLY && !object_files.empty())
  {
    log.error() << "cannot preprocess object files" << messaget::eom;
    return true;
  }

  const unsigned warnings_before =
    log.get_message_handler().get_message_count(messaget::M_WARNING);

  auto symbol_table_opt = compile();
  if(!symbol_table_opt.has_value())
    return true;

  if(mode==LINK_LIBRARY ||
     mode==COMPILE_LINK ||
     mode==COMPILE_LINK_EXECUTABLE)
  {
    if(link(*symbol_table_opt))
      return true;
  }

  return warning_is_fatal && log.get_message_handler().get_message_count(
                               messaget::M_WARNING) != warnings_before;
}

enum class file_typet
{
  FAILED_TO_OPEN_FILE,
  UNKNOWN,
  SOURCE_FILE,
  NORMAL_ARCHIVE,
  THIN_ARCHIVE,
  GOTO_BINARY,
  ELF_OBJECT
};

static file_typet detect_file_type(
  const std::string &file_name,
  message_handlert &message_handler)
{
  // first of all, try to open the file
  std::ifstream in(file_name);
  if(!in)
    return file_typet::FAILED_TO_OPEN_FILE;

  const std::string::size_type r = file_name.rfind('.');

  const std::string ext =
    r == std::string::npos ? "" : file_name.substr(r + 1, file_name.length());

  if(
    ext == "c" || ext == "cc" || ext == "cp" || ext == "cpp" || ext == "CPP" ||
    ext == "c++" || ext == "C" || ext == "i" || ext == "ii" || ext == "class" ||
    ext == "jar")
  {
    return file_typet::SOURCE_FILE;
  }

  char hdr[8];
  in.get(hdr, 8);
  if((ext == "a" || ext == "o") && strncmp(hdr, "!<thin>", 8) == 0)
    return file_typet::THIN_ARCHIVE;

  if(ext == "a")
    return file_typet::NORMAL_ARCHIVE;

  if(is_goto_binary(file_name, message_handler))
    return file_typet::GOTO_BINARY;

  if(hdr[0] == 0x7f && memcmp(hdr + 1, "ELF", 3) == 0)
    return file_typet::ELF_OBJECT;

  return file_typet::UNKNOWN;
}

/// puts input file names into a list and does preprocessing for libraries.
/// \return false on success, true on error.
bool compilet::add_input_file(const std::string &file_name)
{
  switch(detect_file_type(file_name, log.get_message_handler()))
  {
  case file_typet::FAILED_TO_OPEN_FILE:
    log.warning() << "failed to open file '" << file_name
                  << "': " << std::strerror(errno) << messaget::eom;
    return warning_is_fatal; // generously ignore unless -Werror

  case file_typet::UNKNOWN:
    // unknown extension, not a goto binary, will silently ignore
    log.debug() << "unknown file type in '" << file_name << "'"
                << messaget::eom;
    return false;

  case file_typet::ELF_OBJECT:
    // ELF file without goto-cc section, silently ignore
    log.debug() << "ELF object without goto-cc section: '" << file_name << "'"
                << messaget::eom;
    return false;

  case file_typet::SOURCE_FILE:
    source_files.push_back(file_name);
    return false;

  case file_typet::NORMAL_ARCHIVE:
    return add_files_from_archive(file_name, false);

  case file_typet::THIN_ARCHIVE:
    return add_files_from_archive(file_name, true);

  case file_typet::GOTO_BINARY:
    object_files.push_back(file_name);
    link_inputs.push_back(link_inputt{file_name});
    return false;
  }

  UNREACHABLE;
}

/// extracts goto binaries from AR archive and add them as input files.
/// \return false on success, true on error.
bool compilet::add_files_from_archive(
  const std::string &file_name,
  bool thin_archive)
{
  std::string tstr = working_directory;

  if(!thin_archive)
  {
    tstr = get_temporary_directory("goto-cc.XXXXXX");

    tmp_dirs.push_back(tstr);
    std::filesystem::current_path(tmp_dirs.back());

    // unpack now
    int ret = run(
      "ar",
      {"ar",
       "x",
       std::filesystem::path(working_directory).append(file_name).string()});
    if(ret != 0)
    {
      log.error() << "Failed to extract archive " << file_name << messaget::eom;
      return true;
    }
  }

  // add the files from "ar t"
  temporary_filet tmp_file_out("", "");
  int ret = run(
    "ar",
    {"ar",
     "t",
     std::filesystem::path(working_directory).append(file_name).string()},
    "",
    tmp_file_out(),
    "");
  if(ret != 0)
  {
    log.error() << "Failed to list archive " << file_name << messaget::eom;
    return true;
  }

  std::ifstream in(tmp_file_out());
  std::string line;
  const std::size_t archive = ++number_of_archives;
  std::set<std::string> members;

  while(!in.fail() && std::getline(in, line))
  {
    std::string t = std::filesystem::path(tstr).append(line).string();

    // "ar x" extracts only one of several members of the same name
    if(!members.insert(t).second)
      continue;

    if(is_goto_binary(t, log.get_message_handler()))
    {
      object_files.push_back(t);
      link_inputs.push_back(
        link_inputt{t, archive, current_group, whole_archive});
    }
    else
      log.debug() << "Object file is not a goto binary: " << line
                  << messaget::eom;
  }

  if(!thin_archive)
    std::filesystem::current_path(working_directory);

  return false;
}

/// tries to find a library object file that matches the given library name.
/// \par parameters: library name
/// \return true if found, false otherwise
bool compilet::find_library(const std::string &name)
{
  std::string library_file_name;

  for(const auto &library_path : library_paths)
  {
    library_file_name =
      std::filesystem::path(library_path).append("lib" + name + ".a").string();

    std::ifstream in(library_file_name);

    if(in.is_open())
      return !add_input_file(library_file_name);
    else
    {
      library_file_name = std::filesystem::path(library_path)
                            .append("lib" + name + ".so")
                            .string();

      switch(detect_file_type(library_file_name, log.get_message_handler()))
      {
      case file_typet::GOTO_BINARY:
        return !add_input_file(library_file_name);

      case file_typet::ELF_OBJECT:
        log.warning() << "Warning: Cannot read ELF library "
                      << library_file_name << messaget::eom;
        return warning_is_fatal;

      case file_typet::THIN_ARCHIVE:
      case file_typet::NORMAL_ARCHIVE:
      case file_typet::SOURCE_FILE:
      case file_typet::FAILED_TO_OPEN_FILE:
      case file_typet::UNKNOWN:
        break;
      }
    }
  }

  return false;
}

void compilet::add_library(const std::string &name)
{
  if(!find_library(name))
  {
    // GCC is going to complain if this doesn't exist
    log.debug() << "Library not found: " << name << " (ignoring)"
                << messaget::eom;
  }
}

void compilet::start_group()
{
  // GNU ld does not support nested groups
  current_group = ++number_of_groups;
}

void compilet::end_group()
{
  current_group = 0;
}

std::size_t compilet::add_linker_option(
  const std::string &arg,
  const std::optional<std::string> &next)
{
  // GNU ld accepts long options with one or two dashes
  const std::string option = has_prefix(arg, "--") ? arg.substr(1) : arg;

  if(option == "-whole-archive")
    whole_archive = true;
  else if(option == "-no-whole-archive")
    whole_archive = false;
  else if(option == "-start-group" || option == "-(")
    start_group();
  else if(option == "-end-group" || option == "-)")
    end_group();
  else if(
    option == "-l" || option == "-library" || option == "-u" ||
    option == "-undefined" || option == "-e" || option == "-entry")
  {
    if(!next.has_value())
      return 1;
    if(option == "-l" || option == "-library")
      add_library(*next);
    else
      undefined_symbols.push_back(*next);
    return 2;
  }
  else if(has_prefix(option, "-library="))
    add_library(option.substr(9));
  else if(has_prefix(option, "-undefined="))
    undefined_symbols.push_back(option.substr(11));
  else if(has_prefix(option, "-entry="))
    undefined_symbols.push_back(option.substr(7));
  // -l<name> and -u<symbol>, but not the long options --library-path,
  // --unique and --unresolved-symbols, which ld also accepts with a single
  // dash
  else if(
    !has_prefix(arg, "--") && has_prefix(option, "-l") &&
    !has_prefix(option, "-library-path"))
  {
    add_library(option.substr(2));
  }
  else if(
    !has_prefix(arg, "--") && has_prefix(option, "-u") &&
    !has_prefix(option, "-unique") &&
    !has_prefix(option, "-unresolved-symbols"))
  {
    undefined_symbols.push_back(option.substr(2));
  }
  else
    return 0;

  return 1;
}

namespace
{
/// The symbols that a goto program defines, and those that it uses without
/// defining them, as far as they matter for selecting archive members: global
/// functions and objects, but not file-local ones, weak references, or
/// CPROVER-internal symbols.
struct symbol_summaryt
{
  std::set<irep_idt> defined;
  std::set<irep_idt> undefined;

  explicit symbol_summaryt(const goto_modelt &goto_model)
  {
    for(const auto &symbol_pair : goto_model.symbol_table.symbols)
    {
      const symbolt &symbol = symbol_pair.second;
      if(
        symbol.is_type || symbol.is_macro || symbol.is_file_local ||
        symbol.is_parameter || symbol.name.starts_with(CPROVER_PREFIX))
      {
        continue;
      }

      bool is_definition;
      if(symbol.type.id() == ID_code)
      {
        const auto function =
          goto_model.goto_functions.function_map.find(symbol.name);
        is_definition =
          function != goto_model.goto_functions.function_map.end() &&
          function->second.body_available();
      }
      else if(symbol.is_static_lifetime)
        is_definition = !symbol.is_extern;
      else
        continue;

      if(is_definition)
        defined.insert(symbol.name);
      else if(!symbol.is_weak)
        undefined.insert(symbol.name);
    }
  }
};

/// Links the goto binaries of a link into a goto model, in command-line
/// order. As with GNU ld, object files are always linked, but an archive
/// member is linked only if it defines a symbol that is undefined at the
/// point at which the archive is searched, or if it is to be linked as part
/// of a whole archive. An archive is searched repeatedly until no further
/// member is linked; the archives of a group are searched repeatedly until no
/// further member of any of them is linked.
class archive_member_linkert
{
public:
  /// \param _inputs: the goto binaries to link
  /// \param _link_all_members: link all archive members, as with
  ///   `--whole-archive`
  /// \param _dest: goto model to link into, which may already contain the
  ///   goto programs of source files
  /// \param message_handler: for diagnostics
  archive_member_linkert(
    const std::vector<compilet::link_inputt> &_inputs,
    bool _link_all_members,
    goto_modelt &_dest,
    message_handlert &message_handler)
    : inputs(_inputs),
      link_all_members(_link_all_members),
      dest(_dest),
      log(message_handler),
      summaries(_inputs.size()),
      linked(_inputs.size(), false)
  {
    add_symbols(symbol_summaryt{dest});
  }

  /// Treat \p name as undefined unless it is defined.
  void reference(const irep_idt &name)
  {
    if(defined.find(name) == defined.end())
      undefined.insert(name);
  }

  /// Link the inputs, and apply the type updates that linking requires.
  /// \return true on error, false otherwise
  bool operator()();

private:
  const std::vector<compilet::link_inputt> &inputs;
  const bool link_all_members;
  goto_modelt &dest;
  messaget log;

  std::set<irep_idt> defined;
  std::set<irep_idt> undefined;
  /// The symbols of each input that has been read
  std::vector<std::optional<symbol_summaryt>> summaries;
  /// The inputs that have been linked
  std::vector<bool> linked;
  replace_symbolt::expr_mapt type_updates;
  bool linked_any = false;

  void add_symbols(const symbol_summaryt &summary)
  {
    for(const auto &name : summary.defined)
    {
      defined.insert(name);
      undefined.erase(name);
    }
    for(const auto &name : summary.undefined)
      reference(name);
  }

  /// Whether a goto program with symbols \p summary defines a symbol that is
  /// undefined so far.
  bool needs(const symbol_summaryt &summary) const
  {
    for(const auto &name : summary.defined)
    {
      if(undefined.find(name) != undefined.end())
        return true;
    }
    return false;
  }

  std::optional<goto_modelt> read(std::size_t i)
  {
    log.status() << "Reading GOTO program from file " << inputs[i].file_name
                 << messaget::eom;
    auto model =
      read_goto_binary(inputs[i].file_name, log.get_message_handler());
    if(model.has_value() && !summaries[i].has_value())
      summaries[i].emplace(*model);
    return model;
  }

  /// Link input \p i, from \p model if it has been read already.
  /// \return true on error, false otherwise
  bool link_input(std::size_t i, std::optional<goto_modelt> &&model);

  /// Search the members of the archive in [\p begin, \p end) repeatedly
  /// until no further member is linked.
  /// \param begin: first member
  /// \param end: one past the last member
  /// \param [out] linked_member: set if a member was linked
  /// \return true on error, false otherwise
  bool search_archive(std::size_t begin, std::size_t end, bool &linked_member);

  /// Link the inputs in the group in [\p begin, \p end).
  /// \return true on error, false otherwise
  bool link_group(std::size_t begin, std::size_t end);

  /// The end of the archive whose first member is input \p begin.
  std::size_t end_of_archive(std::size_t begin) const
  {
    std::size_t end = begin + 1;
    while(end < inputs.size() && inputs[end].archive == inputs[begin].archive)
      ++end;
    return end;
  }
};

bool archive_member_linkert::link_input(
  std::size_t i,
  std::optional<goto_modelt> &&model)
{
  if(!model.has_value())
  {
    model = read(i);
    if(!model.has_value())
      return true;
  }

  add_symbols(*summaries[i]);
  linked[i] = true;

  auto updates =
    link_goto_model(dest, std::move(*model), log.get_message_handler());
  if(!updates.has_value())
    return true;

  type_updates.insert(updates->begin(), updates->end());
  linked_any = true;
  return false;
}

bool archive_member_linkert::search_archive(
  std::size_t begin,
  std::size_t end,
  bool &linked_member)
{
  for(bool progress = true; progress;)
  {
    progress = false;
    for(std::size_t i = begin; i < end; ++i)
    {
      if(linked[i])
        continue;

      std::optional<goto_modelt> model;
      if(!link_all_members && !inputs[i].whole_archive)
      {
        if(!summaries[i].has_value())
        {
          model = read(i);
          if(!model.has_value())
            return true;
        }

        if(!needs(*summaries[i]))
          continue;

        log.debug() << "Linking archive member " << inputs[i].file_name
                    << messaget::eom;
      }

      if(link_input(i, std::move(model)))
        return true;
      progress = true;
      linked_member = true;
    }
  }

  return false;
}

bool archive_member_linkert::link_group(std::size_t begin, std::size_t end)
{
  // objects in the group are linked in order, and its archives are searched
  // in order, then repeatedly until no further member is linked
  for(bool progress = true; progress;)
  {
    progress = false;
    for(std::size_t i = begin; i < end;)
    {
      if(inputs[i].archive == 0)
      {
        if(!linked[i] && link_input(i, {}))
          return true;
        ++i;
      }
      else
      {
        const std::size_t archive_end = end_of_archive(i);
        if(search_archive(i, archive_end, progress))
          return true;
        i = archive_end;
      }
    }
  }

  return false;
}

bool archive_member_linkert::operator()()
{
  for(std::size_t i = 0; i < inputs.size();)
  {
    std::size_t end = i + 1;
    bool error;
    if(inputs[i].archive == 0)
      error = link_input(i, {});
    else if(inputs[i].group == 0)
    {
      end = end_of_archive(i);
      bool linked_member = false;
      error = search_archive(i, end, linked_member);
    }
    else
    {
      while(end < inputs.size() && inputs[end].group == inputs[i].group)
        ++end;
      error = link_group(i, end);
    }

    if(error)
      return true;
    i = end;
  }

  for(std::size_t i = 0; i < inputs.size(); ++i)
  {
    if(!linked[i])
    {
      log.debug() << "Not linking archive member " << inputs[i].file_name
                  << ": it defines no symbol that is undefined"
                  << messaget::eom;
    }
  }

  if(linked_any)
  {
    finalize_linking(dest, type_updates);

    // reading successful, let's update config
    config.set_from_symbol_table(dest.symbol_table);
  }

  return false;
}
} // namespace

/// Link the goto binaries in \ref link_inputs into \p goto_model, selecting
/// the archive members to link as GNU ld does (see archive_member_linkert).
/// \return true on error, false otherwise
bool compilet::link_inputs_and_archive_members(goto_modelt &goto_model)
{
  if(link_inputs.empty())
    return false;

  // without any source or object file, there is nothing that could use the
  // archive members
  const bool link_all_members =
    link_all_archive_members_without_objects &&
    goto_model.symbol_table.symbols.empty() &&
    std::all_of(
      link_inputs.begin(),
      link_inputs.end(),
      [](const link_inputt &input) { return input.archive != 0; });
  if(link_all_members)
  {
    log.status() << "Linking all archive members, as there is no source or "
                 << "object file" << messaget::eom;
  }

  archive_member_linkert linker{
    link_inputs, link_all_members, goto_model, log.get_message_handler()};

  if(mode == COMPILE_LINK_EXECUTABLE)
    linker.reference(config.main.value_or("main"));
  for(const auto &name : undefined_symbols)
    linker.reference(name);

  return linker();
}

/// parses object files and links them
/// \return true on error, false otherwise
bool compilet::link(std::optional<symbol_tablet> &&symbol_table)
{
  // "compile" hitherto uncompiled functions
  log.statistics() << "Compiling functions" << messaget::eom;
  goto_modelt goto_model;
  if(symbol_table.has_value())
    goto_model.symbol_table = std::move(*symbol_table);
  convert_symbols(goto_model);

  // parse object files, and those archive members that are needed
  if(link_inputs_and_archive_members(goto_model))
    return true;

  // produce entry point?

  if(mode==COMPILE_LINK_EXECUTABLE)
  {
    // new symbols may have been added to a previously linked file
    // make sure a new entry point is created that contains all
    // static initializers
    goto_model.goto_functions.function_map.erase(INITIALIZE_FUNCTION);

    goto_model.symbol_table.remove(goto_functionst::entry_point());
    goto_model.goto_functions.function_map.erase(
      goto_functionst::entry_point());

    const bool error = ansi_c_entry_point(
      goto_model.symbol_table,
      log.get_message_handler(),
      c_object_factory_parameterst());

    if(error)
      return true;

    // entry_point may (should) add some more functions.
    convert_symbols(goto_model);
  }

  if(keep_file_local)
  {
    function_name_manglert<file_name_manglert> mangler(
      log.get_message_handler(), goto_model, file_local_mangle_suffix);
    mangler.mangle();
  }

  if(write_bin_object_file(output_file_executable, goto_model))
    return true;

  return add_written_cprover_symbols(goto_model.symbol_table);
}

/// Parses source files and writes object files, or keeps the symbols in the
/// symbol_table if not compiling/assembling only.
/// \return Symbol table, if parsing and type checking succeeded, else empty
std::optional<symbol_tablet> compilet::compile()
{
  symbol_tablet symbol_table;

  while(!source_files.empty())
  {
    std::string file_name=source_files.front();
    source_files.pop_front();

    // Visual Studio always prints the name of the file it's doing
    // onto stdout. The name of the directory is stripped.
    if(echo_file_name)
      std::cout << get_base_name(file_name, false) << '\n' << std::flush;

    auto file_symbol_table = parse_source(file_name);

    if(!file_symbol_table.has_value())
    {
      const std::string &debug_outfile=
        cmdline.get_value("print-rejected-preprocessed-source");
      if(!debug_outfile.empty())
      {
        std::ifstream in(file_name, std::ios::binary);
        std::ofstream out(debug_outfile, std::ios::binary);
        out << in.rdbuf();
        log.warning() << "Failed sources in " << debug_outfile << messaget::eom;
      }

      return {}; // parser/typecheck error
    }

    if(mode==COMPILE_ONLY || mode==ASSEMBLE_ONLY)
    {
      // output an object file for every source file

      // "compile" functions
      goto_modelt file_goto_model;
      file_goto_model.symbol_table = std::move(*file_symbol_table);
      convert_symbols(file_goto_model);

      std::string cfn;

      if(output_file_object.empty())
      {
        const std::string file_name_with_obj_ext =
          get_base_name(file_name, true) + "." + object_file_extension;

        if(!output_directory_object.empty())
        {
          cfn = std::filesystem::path(output_directory_object)
                  .append(file_name_with_obj_ext)
                  .string();
        }
        else
          cfn = file_name_with_obj_ext;
      }
      else
        cfn = output_file_object;

      if(keep_file_local)
      {
        function_name_manglert<file_name_manglert> mangler(
          log.get_message_handler(), file_goto_model, file_local_mangle_suffix);
        mangler.mangle();
      }

      if(write_bin_object_file(cfn, file_goto_model))
        return {};

      if(add_written_cprover_symbols(file_goto_model.symbol_table))
        return {};
    }
    else
    {
      if(linking(symbol_table, *file_symbol_table, log.get_message_handler()))
      {
        return {};
      }
    }
  }

  return std::move(symbol_table);
}

/// parses a source file (low-level parsing)
/// \return true on error, false otherwise
bool compilet::parse(
  const std::string &file_name,
  language_filest &language_files)
{
  std::unique_ptr<languaget> languagep;

  // Using '-x', the type of a file can be overridden;
  // otherwise, it's guessed from the extension.

  if(!override_language.empty())
  {
    if(override_language=="c++" || override_language=="c++-header")
      languagep = get_language_from_mode(ID_cpp);
    else
      languagep = get_language_from_mode(ID_C);
  }
  else if(file_name != "-")
    languagep=get_language_from_filename(file_name);

  if(languagep==nullptr)
  {
    log.error() << "failed to figure out type of file '" << file_name << "'"
                << messaget::eom;
    return true;
  }

  if(file_name == "-")
    return parse_stdin(*languagep);

  std::ifstream infile(widen_if_needed(file_name));

  if(!infile)
  {
    log.error() << "failed to open input file '" << file_name << "'"
                << messaget::eom;
    return true;
  }

  language_filet &lf=language_files.add_file(file_name);
  lf.language=std::move(languagep);

  if(mode==PREPROCESS_ONLY)
  {
    log.statistics() << "Preprocessing: " << file_name << messaget::eom;

    std::ostream *os = &std::cout;
    std::ofstream ofs;

    if(cmdline.isset('o'))
    {
      ofs.open(cmdline.get_value('o'));
      os = &ofs;

      if(!ofs.is_open())
      {
        log.error() << "failed to open output file '" << cmdline.get_value('o')
                    << "'" << messaget::eom;
        return true;
      }
    }

    lf.language->preprocess(infile, file_name, *os, log.get_message_handler());
  }
  else
  {
    log.statistics() << "Parsing: " << file_name << messaget::eom;

    if(lf.language->parse(infile, file_name, log.get_message_handler()))
    {
      log.error() << "PARSING ERROR" << messaget::eom;
      return true;
    }
  }

  lf.get_modules();
  return false;
}

/// parses a source file (low-level parsing)
/// \param language: source language processor
/// \return true on error, false otherwise
bool compilet::parse_stdin(languaget &language)
{
  log.statistics() << "Parsing: (stdin)" << messaget::eom;

  if(mode==PREPROCESS_ONLY)
  {
    std::ostream *os = &std::cout;
    std::ofstream ofs;

    if(cmdline.isset('o'))
    {
      ofs.open(cmdline.get_value('o'));
      os = &ofs;

      if(!ofs.is_open())
      {
        log.error() << "failed to open output file '" << cmdline.get_value('o')
                    << "'" << messaget::eom;
        return true;
      }
    }

    language.preprocess(std::cin, "", *os, log.get_message_handler());
  }
  else
  {
    if(language.parse(std::cin, "", log.get_message_handler()))
    {
      log.error() << "PARSING ERROR" << messaget::eom;
      return true;
    }
  }

  return false;
}

bool compilet::write_bin_object_file(
  const std::string &file_name,
  const goto_modelt &src_goto_model,
  bool validate_goto_model,
  message_handlert &message_handler)
{
  messaget log(message_handler);

  if(validate_goto_model)
  {
    log.status() << "Validating goto model" << messaget::eom;
    src_goto_model.validate();
  }

  log.statistics() << "Writing binary format object '" << file_name << "'"
                   << messaget::eom;

  // symbols
  log.statistics() << "Symbols in table: "
                   << src_goto_model.symbol_table.symbols.size()
                   << messaget::eom;

  std::ofstream outfile(file_name, std::ios::binary);

  if(!outfile.is_open())
  {
    log.error() << "Error opening file '" << file_name << "'" << messaget::eom;
    return true;
  }

  if(write_goto_binary(outfile, src_goto_model))
    return true;

  const auto cnt = function_body_count(src_goto_model.goto_functions);

  log.statistics() << "Functions: "
                   << src_goto_model.goto_functions.function_map.size() << "; "
                   << cnt << " have a body." << messaget::eom;

  outfile.close();

  return false;
}

/// Parses and type checks a source file located at \p file_name.
/// \return A symbol table if, and only if, parsing and type checking succeeded.
std::optional<symbol_tablet>
compilet::parse_source(const std::string &file_name)
{
  language_filest language_files;

  if(parse(file_name, language_files))
    return {};

  // we just typecheck one file here
  symbol_tablet file_symbol_table;
  if(language_files.typecheck(
       file_symbol_table, keep_file_local, log.get_message_handler()))
  {
    log.error() << "CONVERSION ERROR" << messaget::eom;
    return {};
  }

  if(language_files.final(file_symbol_table))
  {
    log.error() << "CONVERSION ERROR" << messaget::eom;
    return {};
  }

  return std::move(file_symbol_table);
}

/// constructor
compilet::compilet(cmdlinet &_cmdline, message_handlert &mh, bool Werror)
  : log(mh),
    cmdline(_cmdline),
    warning_is_fatal(Werror),
    keep_file_local(
      // function-local is the old name and is still in use, but is misleading
      cmdline.isset("export-function-local-symbols") ||
      cmdline.isset("export-file-local-symbols")),
    file_local_mangle_suffix(
      cmdline.isset("mangle-suffix") ? cmdline.get_value("mangle-suffix") : "")
{
  mode=COMPILE_LINK_EXECUTABLE;
  echo_file_name=false;
  wrote_object=false;
  working_directory = std::filesystem::current_path().string();

  if(cmdline.isset("export-function-local-symbols"))
  {
    log.warning() << "The " << messaget::quote_begin
                  << "--export-function-local-symbols" << messaget::quote_end
                  << " flag is deprecated. "
                     "Please use "
                  << messaget::quote_begin << "--export-file-local-symbols"
                  << messaget::quote_end << " instead." << messaget::eom;
  }
}

/// cleans up temporary files
compilet::~compilet()
{
  // clean up temp dirs

  for(const auto &dir : tmp_dirs)
    std::filesystem::remove_all(dir);
}

std::size_t compilet::function_body_count(const goto_functionst &functions)
{
  std::size_t count = 0;

  for(const auto &f : functions.function_map)
    if(f.second.body_available())
      count++;

  return count;
}

void compilet::add_compiler_specific_defines() const
{
  config.ansi_c.defines.push_back(
    std::string("__GOTO_CC_VERSION__=") + CBMC_VERSION);
}

void compilet::convert_symbols(goto_modelt &goto_model)
{
  symbol_table_buildert symbol_table_builder =
    symbol_table_buildert::wrap(goto_model.symbol_table);

  goto_convert_functionst converter(
    symbol_table_builder, log.get_message_handler());

  // the compilation may add symbols!

  symbol_tablet::symbolst::size_type before=0;

  while(before != symbol_table_builder.symbols.size())
  {
    before = symbol_table_builder.symbols.size();

    typedef std::set<irep_idt> symbols_sett;
    symbols_sett symbols;

    for(const auto &named_symbol : symbol_table_builder.symbols)
      symbols.insert(named_symbol.first);

    // the symbol table iterators aren't stable
    for(const auto &symbol : symbols)
    {
      symbol_tablet::symbolst::const_iterator s_it =
        symbol_table_builder.symbols.find(symbol);
      CHECK_RETURN(s_it != symbol_table_builder.symbols.end());

      if(
        s_it->second.is_function() && !s_it->second.is_compiled() &&
        s_it->second.value.is_not_nil())
      {
        log.debug() << "Compiling " << s_it->first << messaget::eom;
        converter.convert_function(
          s_it->first, goto_model.goto_functions.function_map[s_it->first]);
        symbol_table_builder.get_writeable_ref(symbol).set_compiled();
      }
    }
  }
}

bool compilet::add_written_cprover_symbols(const symbol_tablet &symbol_table)
{
  for(const auto &pair : symbol_table.symbols)
  {
    const irep_idt &name=pair.second.name;
    const typet &new_type=pair.second.type;
    if(!(name.starts_with(CPROVER_PREFIX) && new_type.id() == ID_code))
      continue;

    if(name.starts_with(FILE_LOCAL_PREFIX))
      continue;

    bool inserted;
    std::map<irep_idt, symbolt>::iterator old;
    std::tie(old, inserted)=written_macros.insert({name, pair.second});

    if(!inserted && old->second.type!=new_type)
    {
      log.error() << "Incompatible CPROVER macro symbol types:" << '\n'
                  << old->second.type.pretty() << "(at " << old->second.location
                  << ")\n"
                  << "and\n"
                  << new_type.pretty() << "(at " << pair.second.location << ")"
                  << messaget::eom;
      return true;
    }
  }
  return false;
}
