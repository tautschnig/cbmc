/*******************************************************************\

Module: Performance findings: exported functions of an ELF file

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: exported functions of an ELF file

#include "perf_visibility.h"

#include <util/exception_utils.h>

#include <goto-programs/elf_reader.h>

#include <fstream>
#include <vector>

/// \return the little-endian unsigned integer of \p size bytes at \p offset
///   of \p data
static std::size_t
little_endian(const std::vector<char> &data, std::size_t offset, int size)
{
  std::size_t result = 0;
  for(int i = size - 1; i >= 0; --i)
    result = (result << 8) | static_cast<unsigned char>(data[offset + i]);
  return result;
}

/// \return \p size bytes of \p in at \p offset, or nothing if they cannot be
///   read
static std::optional<std::vector<char>>
read_bytes(std::istream &in, std::size_t offset, std::size_t size)
{
  std::vector<char> result(size);
  in.seekg(static_cast<std::streamoff>(offset));
  in.read(result.data(), static_cast<std::streamsize>(size));
  if(!in || static_cast<std::size_t>(in.gcount()) != size)
    return {};
  return result;
}

std::optional<perf_exported_functionst>
perf_read_exported_functions(const std::string &file)
{
  std::ifstream in{file, std::ios::binary};
  char magic[4];
  if(
    !in.read(magic, 4) || magic[0] != 0x7f || magic[1] != 'E' ||
    magic[2] != 'L' || magic[3] != 'F')
  {
    return {};
  }
  in.seekg(0);
  try
  {
    elf_readert reader{in};
    if(!reader.little_endian)
      return {};
    const bool elf64 = reader.elf_class == elf_readert::ELF64;
    const unsigned type =
      elf64 ? reader.elf64_header.e_type : reader.elf32_header.e_type;
    // ET_REL: a relocatable object; ET_DYN: a shared object (or a PIE).
    const unsigned et_rel = 1;
    const unsigned et_dyn = 3;
    const unsigned sht_symtab = 2;
    const unsigned sht_dynsym = 11;
    if(type != et_rel && type != et_dyn)
      return {};
    const unsigned wanted = type == et_rel ? sht_symtab : sht_dynsym;
    for(std::size_t i = 0; i < reader.number_of_sections; ++i)
    {
      const unsigned section_type =
        elf64 ? reader.elf64_section_header_table[i].sh_type
              : reader.elf32_section_header_table[i].sh_type;
      if(section_type != wanted)
        continue;
      const std::size_t link = elf64
                                 ? reader.elf64_section_header_table[i].sh_link
                                 : reader.elf32_section_header_table[i].sh_link;
      if(link >= reader.number_of_sections)
        return {};
      const auto symbols = read_bytes(
        in,
        static_cast<std::size_t>(reader.section_offset(i)),
        reader.section_size(i));
      const auto strings = read_bytes(
        in,
        static_cast<std::size_t>(reader.section_offset(link)),
        reader.section_size(link));
      if(!symbols.has_value() || !strings.has_value())
        return {};
      perf_exported_functionst result;
      result.table = wanted == sht_symtab ? ".symtab" : ".dynsym";
      const std::size_t entry = elf64 ? 24 : 16;
      for(std::size_t offset = 0; offset + entry <= symbols->size();
          offset += entry)
      {
        const std::size_t name = little_endian(*symbols, offset, 4);
        const std::size_t info =
          little_endian(*symbols, offset + (elf64 ? 4 : 12), 1);
        const std::size_t other =
          little_endian(*symbols, offset + (elf64 ? 5 : 13), 1);
        const std::size_t section =
          little_endian(*symbols, offset + (elf64 ? 6 : 14), 2);
        const std::size_t symbol_type = info & 0xf;
        const std::size_t binding = info >> 4;
        const std::size_t visibility = other & 0x3;
        // STT_FUNC or STT_GNU_IFUNC; STB_GLOBAL, STB_WEAK or
        // STB_GNU_UNIQUE; STV_DEFAULT or STV_PROTECTED; defined.
        if(
          (symbol_type != 2 && symbol_type != 10) ||
          (binding != 1 && binding != 2 && binding != 10) ||
          (visibility != 0 && visibility != 3) || section == 0 ||
          name >= strings->size())
        {
          continue;
        }
        std::string symbol;
        for(std::size_t j = name; j < strings->size() && (*strings)[j]; ++j)
          symbol += (*strings)[j];
        if(!symbol.empty())
          result.functions.insert(symbol);
      }
      return result;
    }
  }
  catch(const deserialization_exceptiont &)
  {
  }
  catch(const std::exception &)
  {
  }
  return {};
}
