/*******************************************************************\

Module: Read Goto Programs

Author:

\*******************************************************************/

/// \file
/// Read Goto Programs

#include "read_goto_binary.h"

#include <util/config.h>
#include <util/message.h>
#include <util/replace_symbol.h>
#include <util/tempfile.h>
#include <util/unicode.h>

#include "elf_reader.h"
#include "goto_model.h"
#include "link_goto_model.h"
#include "osx_fat_reader.h"
#include "read_bin_goto_object.h"
#include "shared_library_references.h"

#include <fstream>

static bool read_goto_binary(
  const std::string &filename,
  goto_modelt &,
  message_handlert &);

/// \brief Read a goto binary from a file, but do not update \ref config
/// \param filename: the file name of the goto binary
/// \param message_handler: for diagnostics
/// \return goto model on success, {} on failure
std::optional<goto_modelt>
read_goto_binary(const std::string &filename, message_handlert &message_handler)
{
  goto_modelt dest;

  if(read_goto_binary(filename, dest, message_handler))
  {
    return {};
  }
  else
    return std::move(dest);
}

/// \brief Read the goto programs in the section of \p size bytes at
/// \p offset of the object file or executable \p filename.
///
/// goto-cc stores one goto program in the section. A linker other than
/// goto-cc, however, concatenates the sections of its inputs: the native
/// linker does so when it links object files that goto-cc compiled, for
/// example because a build invokes it directly. Each of the programs then
/// starts with the goto binary magic number, possibly preceded by zero bytes
/// that align the section of an input. All of them are read and linked, as
/// goto-cc would have linked the object files.
/// \param in: stream of the object file or executable
/// \param offset: offset of the section in \p in
/// \param size: size of the section in bytes
/// \param filename: the file name of the object file or executable
/// \param dest: the goto model to read into, which must be empty
/// \param message_handler: for diagnostics
/// \return true on failure, false on success
static bool read_goto_binary_section(
  std::istream &in,
  std::streampos offset,
  std::size_t size,
  const std::string &filename,
  goto_modelt &dest,
  message_handlert &message_handler)
{
  in.seekg(offset);
  if(read_bin_goto_object(
       in, filename, dest.symbol_table, dest.goto_functions, message_handler))
  {
    return true;
  }

  const std::streampos end = offset + static_cast<std::streamoff>(size);
  std::size_t number_of_programs = 1;
  replace_symbolt::expr_mapt type_updates;
  messaget message{message_handler};

  while(true)
  {
    // skip the zero bytes that align the section of the next input
    while(in.tellg() < end && in.peek() == 0)
      in.get();

    if(!in || in.tellg() >= end)
      break;

    const std::streampos program_offset = in.tellg();
    char hdr[4];
    in.read(hdr, sizeof(hdr));
    if(
      !in || in.tellg() > end || hdr[0] != 0x7f || hdr[1] != 'G' ||
      hdr[2] != 'B' || hdr[3] != 'F')
    {
      message.error() << "unexpected data at offset "
                      << static_cast<std::streamoff>(program_offset - offset)
                      << " of the goto-cc section of '" << filename
                      << "', following goto program " << number_of_programs
                      << messaget::eom;
      return true;
    }
    in.seekg(program_offset);

    if(number_of_programs == 1)
    {
      message.warning() << "the goto-cc section of '" << filename
                        << "' holds more than one goto program, as a linker "
                        << "other than goto-cc concatenated the sections of "
                        << "its inputs; linking them" << messaget::eom;
    }
    ++number_of_programs;

    goto_modelt program;
    if(read_bin_goto_object(
         in,
         filename,
         program.symbol_table,
         program.goto_functions,
         message_handler))
    {
      return true;
    }

    // The lists of shared libraries are merged rather than linked, as in
    // read_object_and_link. Their relative paths are relative to the
    // directories of the files that the linker read, which are not known.
    shared_library_referencest shared_libraries =
      get_shared_library_references(program.symbol_table);
    program.symbol_table.remove(SHARED_LIBRARIES_SYMBOL);

    auto updates = link_goto_model(dest, std::move(program), message_handler);
    if(!updates.has_value())
    {
      message.error() << "failed to link goto program " << number_of_programs
                      << " of the goto-cc section of '" << filename << "'"
                      << messaget::eom;
      return true;
    }
    type_updates.insert(updates->begin(), updates->end());

    if(!shared_libraries.empty())
    {
      shared_library_referencest merged =
        get_shared_library_references(dest.symbol_table);
      merged.insert(
        merged.end(), shared_libraries.begin(), shared_libraries.end());
      set_shared_library_references(dest.symbol_table, merged);
    }
  }

  if(number_of_programs > 1)
  {
    finalize_linking(dest, type_updates);
    message.status() << "Linked " << number_of_programs
                     << " goto programs from the goto-cc section of '"
                     << filename << "'" << messaget::eom;
  }

  return false;
}

/// \brief Read a goto binary from a file, but do not update \ref config
/// \param filename: the file name of the goto binary
/// \param dest: the goto model to read into, which must be empty
/// \param message_handler: for diagnostics
/// \return true on failure, false on success
static bool read_goto_binary(
  const std::string &filename,
  goto_modelt &dest,
  message_handlert &message_handler)
{
  std::ifstream in(widen_if_needed(filename), std::ios::binary);

  messaget message(message_handler);

  if(!in)
  {
    message.error() << "Failed to open '" << filename << "'" << messaget::eom;
    return true;
  }

  char hdr[8];
  in.read(hdr, 8);
  if(!in)
  {
    message.error() << "Failed to read header from '" << filename << "'"
                    << messaget::eom;
    return true;
  }

  in.seekg(0);

  if(hdr[0]==0x7f && hdr[1]=='G' && hdr[2]=='B' && hdr[3]=='F')
  {
    return read_bin_goto_object(
      in, filename, dest.symbol_table, dest.goto_functions, message_handler);
  }
  else if(hdr[0]==0x7f && hdr[1]=='E' && hdr[2]=='L' && hdr[3]=='F')
  {
    // ELF binary.
    // This _may_ have a goto-cc section.
    try
    {
      elf_readert elf_reader(in);

      for(unsigned i=0; i<elf_reader.number_of_sections; i++)
        if(elf_reader.section_name(i)=="goto-cc")
        {
          return read_goto_binary_section(
            in,
            elf_reader.section_offset(i),
            elf_reader.section_size(i),
            filename,
            dest,
            message_handler);
        }

      // section not found
      messaget(message_handler).error() <<
        "failed to find goto-cc section in ELF binary" << messaget::eom;
    }

    catch(const char *s)
    {
      messaget(message_handler).error() << s << messaget::eom;
    }
  }
  else if(is_osx_fat_header(hdr))
  {
    messaget message(message_handler);

    // Mach-O universal binary
    // This _may_ have a goto binary as hppa7100LC architecture
    osx_fat_readert osx_fat_reader(in, message_handler);

    if(osx_fat_reader.has_gb())
    {
      temporary_filet tempname("tmp.goto-binary", ".gb");
      if(osx_fat_reader.extract_gb(filename, tempname()))
      {
        message.error() << "failed to extract goto binary" << messaget::eom;
        return true;
      }

      std::ifstream temp_in(tempname(), std::ios::binary);
      if(!temp_in)
        message.error() << "failed to read temp binary" << messaget::eom;

      const bool read_err = read_bin_goto_object(
        temp_in,
        filename,
        dest.symbol_table,
        dest.goto_functions,
        message_handler);
      temp_in.close();

      return read_err;
    }

    // architecture not found
    message.error() << "failed to find goto binary in Mach-O file"
                    << messaget::eom;
  }
  else if(is_osx_mach_object(hdr))
  {
    messaget message(message_handler);

    // Mach-O object file, may contain a goto-cc section
    try
    {
      osx_mach_o_readert mach_o_reader(in, message_handler);

      osx_mach_o_readert::sectionst::const_iterator entry =
        mach_o_reader.sections.find("goto-cc");
      if(entry != mach_o_reader.sections.end())
      {
        return read_goto_binary_section(
          in,
          entry->second.offset,
          entry->second.size,
          filename,
          dest,
          message_handler);
      }

      // section not found
      messaget(message_handler).error()
        << "failed to find goto-cc section in Mach-O binary" << messaget::eom;
    }

    catch(const deserialization_exceptiont &e)
    {
      messaget(message_handler).error() << e.what() << messaget::eom;
    }
  }
  else
  {
    messaget(message_handler).error() <<
      "not a goto binary" << messaget::eom;
  }

  return true;
}

bool is_goto_binary(
  const std::string &filename,
  message_handlert &message_handler)
{
  std::ifstream in(widen_if_needed(filename), std::ios::binary);

  if(!in)
    return false;

  // We accept two forms:
  // 1. goto binaries, marked with 0x7f GBF
  // 2. ELF binaries, marked with 0x7f ELF

  char hdr[8];
  in.read(hdr, 8);
  if(!in)
    return false;

  if(hdr[0]==0x7f && hdr[1]=='G' && hdr[2]=='B' && hdr[3]=='F')
  {
    return true; // yes, this is a goto binary
  }
  else if(hdr[0]==0x7f && hdr[1]=='E' && hdr[2]=='L' && hdr[3]=='F')
  {
    // this _may_ have a goto-cc section
    try
    {
      in.seekg(0);
      elf_readert elf_reader(in);
      if(elf_reader.has_section("goto-cc"))
        return true;
    }

    catch(...)
    {
      // ignore any errors
    }
  }
  else if(is_osx_fat_header(hdr))
  {
    // this _may_ have a goto binary as hppa7100LC architecture
    try
    {
      in.seekg(0);
      osx_fat_readert osx_fat_reader(in, message_handler);
      if(osx_fat_reader.has_gb())
        return true;
    }

    catch(...)
    {
      // ignore any errors
    }
  }
  else if(is_osx_mach_object(hdr))
  {
    // this _may_ have a goto-cc section
    try
    {
      in.seekg(0);
      osx_mach_o_readert mach_o_reader(in, message_handler);
      if(mach_o_reader.has_section("goto-cc"))
        return true;
    }

    catch(...)
    {
      // ignore any errors
    }
  }

  return false;
}

/// \brief reads an object file, and also updates config
/// \param file_name: file name of the goto binary
/// \param dest: the goto model returned
/// \param first_file_name: file name of the first goto binary linked into
///   \p dest; shared libraries recorded in \p dest are relative to its
///   directory
/// \param message_handler: for diagnostics
/// \return nullopt on error, type replacements to be applied otherwise
static std::optional<replace_symbolt::expr_mapt> read_object_and_link(
  const std::string &file_name,
  goto_modelt &dest,
  const std::string &first_file_name,
  message_handlert &message_handler)
{
  messaget(message_handler).status()
    << "Reading GOTO program from file " << file_name << messaget::eom;

  // we read into a temporary model
  auto temp_model = read_goto_binary(file_name, message_handler);
  if(!temp_model.has_value())
    return {};

  // The lists of shared libraries are merged rather than linked.
  shared_library_referencest shared_libraries =
    get_shared_library_references(temp_model->symbol_table);
  temp_model->symbol_table.remove(SHARED_LIBRARIES_SYMBOL);

  auto result = link_goto_model(dest, std::move(*temp_model), message_handler);

  if(result.has_value() && !shared_libraries.empty())
  {
    rebase_shared_library_references(
      shared_libraries, file_name, first_file_name);
    shared_library_referencest merged =
      get_shared_library_references(dest.symbol_table);
    merged.insert(
      merged.end(), shared_libraries.begin(), shared_libraries.end());
    set_shared_library_references(dest.symbol_table, merged);
  }

  return result;
}

bool read_objects_and_link(
  const std::list<std::string> &file_names,
  goto_modelt &dest,
  message_handlert &message_handler)
{
  if(file_names.empty())
    return false;

  replace_symbolt::expr_mapt object_type_updates;

  for(const auto &file_name : file_names)
  {
    auto updates_opt = read_object_and_link(
      file_name, dest, file_names.front(), message_handler);
    if(!updates_opt.has_value())
      return true;

    // a symbol's type may have changed again, keep its latest type
    for(auto &update : *updates_opt)
    {
      object_type_updates.insert_or_assign(
        update.first, std::move(update.second));
    }
  }

  finalize_linking(dest, object_type_updates);

  // reading successful, let's update config
  config.set_from_symbol_table(dest.symbol_table);

  return false;
}
