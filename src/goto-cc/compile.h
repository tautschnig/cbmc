/*******************************************************************\

Module: Compile and link source and object files.

Author: CM Wintersteiger

Date: June 2006

\*******************************************************************/

/// \file
/// Compile and link source and object files.

#ifndef CPROVER_GOTO_CC_COMPILE_H
#define CPROVER_GOTO_CC_COMPILE_H

#include <util/message.h>
#include <util/std_types.h>
#include <util/symbol.h>

#include <list>
#include <map>
#include <optional>
#include <set>
#include <vector>

class cmdlinet;
class goto_functionst;
class goto_modelt;
class language_filest;
class languaget;
class symbol_tablet;

class compilet
{
public:
  // configuration
  bool echo_file_name;
  bool validate_goto_model = false;

  enum { PREPROCESS_ONLY, // gcc -E
         COMPILE_ONLY, // gcc -c
         ASSEMBLE_ONLY, // gcc -S
         LINK_LIBRARY, // ld -r
         COMPILE_LINK, // gcc -shared
         COMPILE_LINK_EXECUTABLE // gcc
       } mode;

  std::list<std::string> library_paths;
  std::list<std::string> source_files;
  /// Modes (ID_C or ID_cpp) of those source files whose language is not the
  /// one implied by their file name extension, such as with gcc's
  /// `-x c++-cpp-output file.i`
  std::map<std::string, irep_idt> source_file_modes;
  std::list<std::string> object_files;
  std::list<std::string> libraries;

  /// Shared libraries with a goto program to link against. Unless
  /// \ref embed_shared_libraries is set, their goto programs are not copied
  /// into the output; the output records references to them instead (see
  /// goto-programs/shared_libraries.h).
  std::list<std::string> shared_libraries;

  /// Copy the goto programs of \ref shared_libraries, and of the shared
  /// libraries they record, into the output.
  bool embed_shared_libraries;

  /// Search only for archives, not for shared libraries, when resolving
  /// \ref libraries (as with `gcc -static`).
  bool static_linking = false;

  /// Link all goto members of the archives added from now on, rather than
  /// only those that define a symbol that is undefined when the archive is
  /// searched (as with GNU ld's `--whole-archive`).
  bool whole_archive = false;

  /// Symbols to treat as undefined before any input is linked, so that
  /// archive members that define them are linked (GNU ld's `-u` and the
  /// entry point symbol).
  std::list<irep_idt> undefined_symbols;

  /// Link all goto members of archives if the link has no other inputs (no
  /// source or object files), as goto-cc did before it modelled the
  /// selection of archive members.
  bool link_all_archive_members_without_objects = false;

  /// Start a group of archives that are searched repeatedly until no new
  /// member is linked (GNU ld's `--start-group`).
  void start_group();
  /// End the group that \ref start_group started (`--end-group`).
  void end_group();

  /// Interpret the linker option \p arg (as given to GNU ld, or after
  /// `-Wl,` or `-Xlinker` to gcc) if it affects which goto programs are
  /// linked: `-l`, `--library`, `--whole-archive`, `--no-whole-archive`,
  /// `--start-group`, `--end-group`, `-(`, `-)`, `-u`, `--undefined`, `-e`
  /// and `--entry`.
  /// \param arg: the option
  /// \param next: the argument that follows \p arg, if any, which is the
  ///   value of an option such as `-u` that takes a separate value
  /// \return the number of arguments consumed: 0 if \p arg is not such an
  ///   option, 2 if it consumed \p next as its value, 1 otherwise
  std::size_t add_linker_option(
    const std::string &arg,
    const std::optional<std::string> &next);

  /// Search for library \p name (`-l<name>`) and add it as input file.
  void add_library(const std::string &name);

  std::string object_file_extension;
  std::string output_file_executable;

  // the two options below are mutually exclusive -- use either or
  std::string output_file_object, output_directory_object;

  /// A goto binary to link: an object file, which is always linked, the
  /// member of an archive, or a shared library, which is not linked (see
  /// \ref shared_libraries) but defines symbols, so that archive members
  /// that follow it are not linked for these.
  struct link_inputt
  {
    std::string file_name;
    /// The archive that the member belongs to, counting from 1; 0 for an
    /// object file or a shared library.
    std::size_t archive = 0;
    /// The group (see \ref start_group) of the archive, counting from 1; 0
    /// if the archive is not in a group.
    std::size_t group = 0;
    /// Link the archive member even if it is not needed.
    bool whole_archive = false;
    /// The input is a shared library.
    bool shared_library = false;
  };

  compilet(cmdlinet &_cmdline, message_handlert &mh, bool Werror);

  ~compilet();

  bool add_input_file(const std::string &);
  bool find_library(const std::string &);
  bool add_files_from_archive(const std::string &file_name, bool thin_archive);
  bool add_files_from_linker_script(const std::string &file_name);

  bool parse(const std::string &filename, language_filest &);
  bool parse_stdin(languaget &);
  bool doit();
  std::optional<symbol_tablet> compile();
  bool link(std::optional<symbol_tablet> &&symbol_table);

  std::optional<symbol_tablet> parse_source(const std::string &);

  /// Writes the goto functions of \p src_goto_model to a binary format object
  /// file.
  /// \param file_name: Target file to serialize \p src_goto_model to
  /// \param src_goto_model: goto model to serialize
  /// \param validate_goto_model: enable goto-model validation
  /// \param message_handler: message handler
  /// \return true on error, false otherwise
  static bool write_bin_object_file(
    const std::string &file_name,
    const goto_modelt &src_goto_model,
    bool validate_goto_model,
    message_handlert &message_handler);

  /// \brief Has this compiler written any object files?
  bool wrote_object_files() const { return wrote_object; }

  /// \brief Object files written for the source files in mode COMPILE_ONLY or
  /// ASSEMBLE_ONLY, in the order of the source files
  const std::list<std::string> &compiled_object_files() const
  {
    return written_object_files;
  }

  /// \brief `__CPROVER_...` macros written to object files and their arities
  ///
  /// \param [out] cprover_macros: A mapping from every `__CPROVER` macro that
  ///   this compiler wrote to one or more object files, to how many parameters
  ///   that `__CPROVER` macro has.
  void cprover_macro_arities(std::map<irep_idt,
                                      std::size_t> &cprover_macros) const
  {
    PRECONDITION(wrote_object);
    for(const auto &pair : written_macros)
      cprover_macros.insert({pair.first,
        to_code_type(pair.second.type).parameters().size()});
  }

protected:
  std::string working_directory;

  /// The goto binaries in \ref object_files, in command-line order, with the
  /// archives they belong to.
  std::vector<link_inputt> link_inputs;
  std::size_t number_of_archives = 0;
  std::size_t number_of_groups = 0;
  std::size_t current_group = 0;

  bool link_inputs_and_archive_members(goto_modelt &);

  std::list<std::string> tmp_dirs;

  /// Linker scripts whose input files are being added, to detect a script
  /// that names itself
  std::set<std::string> linker_scripts_being_read;
  std::list<irep_idt> seen_modes;

  messaget log;
  cmdlinet &cmdline;
  bool warning_is_fatal;

  /// \brief Whether to keep implementations of file-local symbols
  const bool keep_file_local;

  /// \brief String to include in all mangled names
  const std::string file_local_mangle_suffix;

  static std::size_t function_body_count(const goto_functionst &);

  bool write_bin_object_file(
    const std::string &file_name,
    const goto_modelt &src_goto_model)
  {
    if(write_bin_object_file(
         file_name,
         src_goto_model,
         validate_goto_model,
         log.get_message_handler()))
    {
      return true;
    }

    wrote_object = true;

    return false;
  }

  void add_compiler_specific_defines() const;

  void convert_symbols(goto_modelt &);

  bool record_shared_libraries(goto_modelt &);

  bool add_written_cprover_symbols(const symbol_tablet &symbol_table);
  std::map<irep_idt, symbolt> written_macros;

  // clients must only call add_written_cprover_symbols() if an object
  // file has been written. The case where an object file was written
  // but there were no __CPROVER symbols in the goto-program is distinct
  // from the case where the user forgot to write an object file before
  // calling add_written_cprover_symbols().
  bool wrote_object;

  /// \brief See \ref compiled_object_files
  std::list<std::string> written_object_files;
};

#endif // CPROVER_GOTO_CC_COMPILE_H
