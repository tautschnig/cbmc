/*******************************************************************\

Module:

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/


#ifndef CPROVER_ANSI_C_C_STORAGE_SPEC_H
#define CPROVER_ANSI_C_C_STORAGE_SPEC_H

#include <util/irep.h>

class typet;

class c_storage_spect
{
public:
  c_storage_spect()
  {
    clear();
  }

  explicit c_storage_spect(const typet &type)
  {
    clear();
    read(type);
  }

  void clear()
  {
    is_typedef=false;
    is_extern=false;
    is_thread_local=false;
    is_static=false;
    is_register=false;
    is_inline=false;
    is_weak=false;
    is_used = false;
    is_overloadable = false;
    is_unavailable = false;
    enable_if_conditions.clear();
    has_unsupported_enable_if = false;
    alias.clear();
    asm_label.clear();
    section.clear();
  }

  bool is_typedef, is_extern, is_static, is_register,
       is_inline, is_thread_local, is_weak, is_used;

  // Clang's __attribute__((overloadable)), __attribute__((unavailable)) and
  // __attribute__((enable_if(condition, message))), of which goto-cc only
  // supports conditions that are non-zero integer constants
  bool is_overloadable, is_unavailable, has_unsupported_enable_if;
  irept::subt enable_if_conditions;

  // __attribute__((alias("foo")))
  irep_idt alias;

  // GCC asm labels __asm__("foo") - these change the symbol name
  irep_idt asm_label;
  irep_idt section;

  bool operator==(const c_storage_spect &other) const
  {
    return is_typedef == other.is_typedef && is_extern == other.is_extern &&
           is_static == other.is_static && is_register == other.is_register &&
           is_thread_local == other.is_thread_local &&
           is_inline == other.is_inline && is_weak == other.is_weak &&
           is_used == other.is_used &&
           is_overloadable == other.is_overloadable &&
           is_unavailable == other.is_unavailable &&
           enable_if_conditions == other.enable_if_conditions &&
           has_unsupported_enable_if == other.has_unsupported_enable_if &&
           alias == other.alias && asm_label == other.asm_label &&
           section == other.section;
  }

  bool operator!=(const c_storage_spect &other) const
  {
    return !(*this==other);
  }

  c_storage_spect &operator|=(const c_storage_spect &other)
  {
    is_typedef      |=other.is_typedef;
    is_extern       |=other.is_extern;
    is_static       |=other.is_static;
    is_register     |=other.is_register;
    is_inline       |=other.is_inline;
    is_thread_local |=other.is_thread_local;
    is_weak         |=other.is_weak;
    is_used         |=other.is_used;
    is_overloadable |= other.is_overloadable;
    is_unavailable |= other.is_unavailable;
    if(enable_if_conditions.empty())
      enable_if_conditions = other.enable_if_conditions;
    has_unsupported_enable_if |= other.has_unsupported_enable_if;
    if(alias.empty())
      alias=other.alias;
    if(asm_label.empty())
      asm_label=other.asm_label;
    if(section.empty())
      section=other.section;

    return *this;
  }

  void read(const typet &type);
};

#endif // CPROVER_ANSI_C_C_STORAGE_SPEC_H
