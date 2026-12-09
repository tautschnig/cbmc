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

namespace
{
/// A symbol of an ELF symbol table.
struct elf_symbolt
{
  std::string name;
  std::size_t value = 0;
  std::size_t type = 0;
  std::size_t binding = 0;
  std::size_t visibility = 0;
  std::size_t section = 0;
};

/// \return the NUL-terminated string in \p strings at \p offset
std::string string_at(const std::vector<char> &strings, std::size_t offset)
{
  std::string result;
  for(std::size_t j = offset; j < strings.size() && strings[j]; ++j)
    result += strings[j];
  return result;
}
} // namespace

std::optional<perf_elf_interfacet>
perf_read_elf_interface(const std::string &file)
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
    // ET_DYN: a shared object (or a PIE).
    if(type != 3)
      return {};
    const unsigned sht_symtab = 2;
    const unsigned sht_dynamic = 6;
    const unsigned sht_dynsym = 11;
    perf_elf_interfacet result;
    bool has_dynsym = false;
    // Function symbols by address, of both tables.
    std::map<std::size_t, std::set<irep_idt>> functions_at;
    std::map<irep_idt, std::size_t> exported_at;
    for(std::size_t i = 0; i < reader.number_of_sections; ++i)
    {
      const unsigned section_type =
        elf64 ? reader.elf64_section_header_table[i].sh_type
              : reader.elf32_section_header_table[i].sh_type;
      if(
        section_type != sht_symtab && section_type != sht_dynsym &&
        section_type != sht_dynamic)
      {
        continue;
      }
      const std::size_t link = elf64
                                 ? reader.elf64_section_header_table[i].sh_link
                                 : reader.elf32_section_header_table[i].sh_link;
      if(link >= reader.number_of_sections)
        return {};
      const auto data = read_bytes(
        in,
        static_cast<std::size_t>(reader.section_offset(i)),
        reader.section_size(i));
      const auto strings = read_bytes(
        in,
        static_cast<std::size_t>(reader.section_offset(link)),
        reader.section_size(link));
      if(!data.has_value() || !strings.has_value())
        return {};
      if(section_type == sht_dynamic)
      {
        // DT_SONAME (14): an offset into the dynamic string table.
        const std::size_t entry = elf64 ? 16 : 8;
        const int word = elf64 ? 8 : 4;
        for(std::size_t offset = 0; offset + entry <= data->size();
            offset += entry)
        {
          const std::size_t tag = little_endian(*data, offset, word);
          if(tag == 0)
            break;
          if(tag == 14)
          {
            result.soname =
              string_at(*strings, little_endian(*data, offset + word, word));
          }
        }
        continue;
      }
      has_dynsym |= section_type == sht_dynsym;
      const std::size_t entry = elf64 ? 24 : 16;
      for(std::size_t offset = 0; offset + entry <= data->size();
          offset += entry)
      {
        elf_symbolt symbol;
        const std::size_t name = little_endian(*data, offset, 4);
        const std::size_t info =
          little_endian(*data, offset + (elf64 ? 4 : 12), 1);
        symbol.visibility =
          little_endian(*data, offset + (elf64 ? 5 : 13), 1) & 0x3;
        symbol.section = little_endian(*data, offset + (elf64 ? 6 : 14), 2);
        symbol.value =
          little_endian(*data, offset + (elf64 ? 8 : 4), elf64 ? 8 : 4);
        symbol.type = info & 0xf;
        symbol.binding = info >> 4;
        if(name >= strings->size() || symbol.section == 0)
          continue;
        symbol.name = string_at(*strings, name);
        // `.symtab` names versioned definitions `name@VERSION`.
        symbol.name = symbol.name.substr(0, symbol.name.find('@'));
        if(symbol.name.empty())
          continue;
        // STT_FUNC or STT_GNU_IFUNC.
        const bool function = symbol.type == 2 || symbol.type == 10;
        if(function)
          functions_at[symbol.value].insert(symbol.name);
        // STB_GLOBAL, STB_WEAK or STB_GNU_UNIQUE; STV_DEFAULT or
        // STV_PROTECTED.
        if(
          section_type != sht_dynsym ||
          (symbol.binding != 1 && symbol.binding != 2 &&
           symbol.binding != 10) ||
          (symbol.visibility != 0 && symbol.visibility != 3))
        {
          continue;
        }
        if(function)
        {
          result.functions.insert(symbol.name);
          exported_at[symbol.name] = symbol.value;
        }
        // STT_OBJECT, STT_COMMON or STT_TLS.
        else if(symbol.type == 1 || symbol.type == 5 || symbol.type == 6)
          result.objects.insert(symbol.name);
      }
    }
    if(!has_dynsym)
      return {};
    for(const auto &entry : exported_at)
    {
      for(const auto &other : functions_at[entry.second])
      {
        if(other != entry.first)
          result.aliases[entry.first].insert(other);
      }
    }
    return result;
  }
  catch(const deserialization_exceptiont &)
  {
  }
  catch(const std::exception &)
  {
  }
  return {};
}
