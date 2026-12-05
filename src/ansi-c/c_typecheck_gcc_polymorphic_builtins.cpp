/*******************************************************************\

Module: ANSI-C Language Type Checking

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

/// \file
/// ANSI-C Language Type Checking

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/config.h>
#include <util/cprover_prefix.h>
#include <util/pointer_expr.h>
#include <util/simplify_expr.h>
#include <util/std_types.h>
#include <util/string_constant.h>
#include <util/symbol_table_base.h>

#include <goto-programs/goto_instruction_code.h>

#include "c_expr.h"
#include "c_qualifiers.h"
#include "c_typecheck_base.h"
#include "expr2c.h"

#include <atomic>
#include <map>

static symbol_exprt typecheck_sync_with_pointer_parameter(
  const irep_idt &identifier,
  const exprt::operandst &arguments,
  const source_locationt &source_location,
  message_handlert &message_handler)
{
  messaget log(message_handler);

  // adjust return type of function to match pointer subtype
  if(arguments.size() < 2)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " expects at least two arguments"
                << messaget::eom;
    throw 0;
  }

  const exprt &ptr_arg = arguments.front();

  if(ptr_arg.type().id() != ID_pointer)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " takes a pointer as first argument"
                << messaget::eom;
    throw 0;
  }

  const auto &pointer_type = to_pointer_type(ptr_arg.type());

  code_typet t{{code_typet::parametert(ptr_arg.type()),
                code_typet::parametert(pointer_type.base_type())},
               pointer_type.base_type()};
  t.make_ellipsis();
  symbol_exprt result{identifier, std::move(t)};
  result.add_source_location() = source_location;

  return result;
}

static symbol_exprt typecheck_sync_compare_swap(
  const irep_idt &identifier,
  const exprt::operandst &arguments,
  const source_locationt &source_location,
  message_handlert &message_handler)
{
  messaget log(message_handler);

  // adjust return type of function to match pointer subtype
  if(arguments.size() < 3)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " expects at least three arguments"
                << messaget::eom;
    throw 0;
  }

  const exprt &ptr_arg = arguments.front();

  if(ptr_arg.type().id() != ID_pointer)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " takes a pointer as first argument"
                << messaget::eom;
    throw 0;
  }

  const typet &base_type = to_pointer_type(ptr_arg.type()).base_type();
  typet sync_return_type = base_type;
  if(identifier == ID___sync_bool_compare_and_swap)
    sync_return_type = c_bool_type();

  code_typet t{{code_typet::parametert(ptr_arg.type()),
                code_typet::parametert(base_type),
                code_typet::parametert(base_type)},
               sync_return_type};
  t.make_ellipsis();
  symbol_exprt result{identifier, std::move(t)};
  result.add_source_location() = source_location;

  return result;
}

static symbol_exprt typecheck_sync_lock_release(
  const irep_idt &identifier,
  const exprt::operandst &arguments,
  const source_locationt &source_location,
  message_handlert &message_handler)
{
  messaget log(message_handler);

  // adjust return type of function to match pointer subtype
  if(arguments.empty())
  {
    log.error().source_location = source_location;
    log.error() << identifier << " expects at least one argument"
                << messaget::eom;
    throw 0;
  }

  const exprt &ptr_arg = arguments.front();

  if(ptr_arg.type().id() != ID_pointer)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " takes a pointer as first argument"
                << messaget::eom;
    throw 0;
  }

  code_typet t{{code_typet::parametert(ptr_arg.type())}, void_type()};
  t.make_ellipsis();
  symbol_exprt result{identifier, std::move(t)};
  result.add_source_location() = source_location;

  return result;
}

static symbol_exprt typecheck_atomic_load_n(
  const irep_idt &identifier,
  const exprt::operandst &arguments,
  const source_locationt &source_location,
  message_handlert &message_handler)
{
  // type __atomic_load_n(type *ptr, int memorder)
  messaget log(message_handler);

  if(arguments.size() != 2)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " expects two arguments" << messaget::eom;
    throw 0;
  }

  const exprt &ptr_arg = arguments.front();

  if(ptr_arg.type().id() != ID_pointer)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " takes a pointer as first argument"
                << messaget::eom;
    throw 0;
  }

  const code_typet t(
    {code_typet::parametert(ptr_arg.type()),
     code_typet::parametert(signed_int_type())},
    to_pointer_type(ptr_arg.type()).base_type());
  symbol_exprt result(identifier, t);
  result.add_source_location() = source_location;
  return result;
}

static symbol_exprt typecheck_atomic_store_n(
  const irep_idt &identifier,
  const exprt::operandst &arguments,
  const source_locationt &source_location,
  message_handlert &message_handler)
{
  // void __atomic_store_n(type *ptr, type val, int memorder)
  messaget log(message_handler);

  if(arguments.size() != 3)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " expects three arguments" << messaget::eom;
    throw 0;
  }

  const exprt &ptr_arg = arguments.front();

  if(ptr_arg.type().id() != ID_pointer)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " takes a pointer as first argument"
                << messaget::eom;
    throw 0;
  }

  const auto &base_type = to_pointer_type(ptr_arg.type()).base_type();

  const code_typet t(
    {code_typet::parametert(ptr_arg.type()),
     code_typet::parametert(base_type),
     code_typet::parametert(signed_int_type())},
    void_type());
  symbol_exprt result(identifier, t);
  result.add_source_location() = source_location;
  return result;
}

static symbol_exprt typecheck_atomic_exchange_n(
  const irep_idt &identifier,
  const exprt::operandst &arguments,
  const source_locationt &source_location,
  message_handlert &message_handler)
{
  // type __atomic_exchange_n(type *ptr, type val, int memorder)
  messaget log(message_handler);

  if(arguments.size() != 3)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " expects three arguments" << messaget::eom;
    throw 0;
  }

  const exprt &ptr_arg = arguments.front();

  if(ptr_arg.type().id() != ID_pointer)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " takes a pointer as first argument"
                << messaget::eom;
    throw 0;
  }

  const auto &base_type = to_pointer_type(ptr_arg.type()).base_type();

  const code_typet t(
    {code_typet::parametert(ptr_arg.type()),
     code_typet::parametert(base_type),
     code_typet::parametert(signed_int_type())},
    base_type);
  symbol_exprt result(identifier, t);
  result.add_source_location() = source_location;
  return result;
}

static symbol_exprt typecheck_atomic_load_store(
  const irep_idt &identifier,
  const exprt::operandst &arguments,
  const source_locationt &source_location,
  message_handlert &message_handler)
{
  // void __atomic_load(type *ptr, type *ret, int memorder)
  // void __atomic_store(type *ptr, type *val, int memorder)
  messaget log(message_handler);

  if(arguments.size() != 3)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " expects three arguments" << messaget::eom;
    throw 0;
  }

  if(arguments[0].type().id() != ID_pointer)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " takes a pointer as first argument"
                << messaget::eom;
    throw 0;
  }

  if(arguments[1].type().id() != ID_pointer)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " takes a pointer as second argument"
                << messaget::eom;
    throw 0;
  }

  const exprt &ptr_arg = arguments.front();

  const code_typet t(
    {code_typet::parametert(ptr_arg.type()),
     code_typet::parametert(ptr_arg.type()),
     code_typet::parametert(signed_int_type())},
    void_type());
  symbol_exprt result(identifier, t);
  result.add_source_location() = source_location;
  return result;
}

static symbol_exprt typecheck_atomic_exchange(
  const irep_idt &identifier,
  const exprt::operandst &arguments,
  const source_locationt &source_location,
  message_handlert &message_handler)
{
  // void __atomic_exchange(type *ptr, type *val, type *ret, int memorder)
  messaget log(message_handler);

  if(arguments.size() != 4)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " expects four arguments" << messaget::eom;
    throw 0;
  }

  if(arguments[0].type().id() != ID_pointer)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " takes a pointer as first argument"
                << messaget::eom;
    throw 0;
  }

  if(arguments[1].type().id() != ID_pointer)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " takes a pointer as second argument"
                << messaget::eom;
    throw 0;
  }

  if(arguments[2].type().id() != ID_pointer)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " takes a pointer as third argument"
                << messaget::eom;
    throw 0;
  }

  const exprt &ptr_arg = arguments.front();

  const code_typet t(
    {code_typet::parametert(ptr_arg.type()),
     code_typet::parametert(ptr_arg.type()),
     code_typet::parametert(ptr_arg.type()),
     code_typet::parametert(signed_int_type())},
    void_type());
  symbol_exprt result(identifier, t);
  result.add_source_location() = source_location;
  return result;
}

static symbol_exprt typecheck_atomic_compare_exchange(
  const irep_idt &identifier,
  const exprt::operandst &arguments,
  const source_locationt &source_location,
  message_handlert &message_handler)
{
  // bool __atomic_compare_exchange_n(type *ptr, type *expected, type
  // desired, bool weak, int success_memorder, int failure_memorder)
  // bool __atomic_compare_exchange(type *ptr, type *expected, type
  // *desired, bool weak, int success_memorder, int failure_memorder)
  messaget log(message_handler);

  if(arguments.size() != 6)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " expects six arguments" << messaget::eom;
    throw 0;
  }

  if(arguments[0].type().id() != ID_pointer)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " takes a pointer as first argument"
                << messaget::eom;
    throw 0;
  }

  if(arguments[1].type().id() != ID_pointer)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " takes a pointer as second argument"
                << messaget::eom;
    throw 0;
  }

  if(
    identifier == ID___atomic_compare_exchange &&
    arguments[2].type().id() != ID_pointer)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " takes a pointer as third argument"
                << messaget::eom;
    throw 0;
  }

  const exprt &ptr_arg = arguments.front();

  code_typet::parameterst parameters;
  parameters.push_back(code_typet::parametert(ptr_arg.type()));
  parameters.push_back(code_typet::parametert(ptr_arg.type()));

  if(identifier == ID___atomic_compare_exchange)
    parameters.push_back(code_typet::parametert(ptr_arg.type()));
  else
    parameters.push_back(
      code_typet::parametert(to_pointer_type(ptr_arg.type()).base_type()));

  parameters.push_back(code_typet::parametert(c_bool_type()));
  parameters.push_back(code_typet::parametert(signed_int_type()));
  parameters.push_back(code_typet::parametert(signed_int_type()));
  code_typet t(std::move(parameters), c_bool_type());
  symbol_exprt result(identifier, t);
  result.add_source_location() = source_location;
  return result;
}

static symbol_exprt typecheck_atomic_op_fetch(
  const irep_idt &identifier,
  const exprt::operandst &arguments,
  const source_locationt &source_location,
  message_handlert &message_handler)
{
  messaget log(message_handler);

  if(arguments.size() != 3)
  {
    log.error().source_location = source_location;
    log.error() << "__atomic_*_fetch primitives take three arguments"
                << messaget::eom;
    throw 0;
  }

  const exprt &ptr_arg = arguments.front();

  if(ptr_arg.type().id() != ID_pointer)
  {
    log.error().source_location = source_location;
    log.error()
      << "__atomic_*_fetch primitives take a pointer as first argument"
      << messaget::eom;
    throw 0;
  }

  code_typet t(
    {code_typet::parametert(ptr_arg.type()),
     code_typet::parametert(to_pointer_type(ptr_arg.type()).base_type()),
     code_typet::parametert(signed_int_type())},
    to_pointer_type(ptr_arg.type()).base_type());
  symbol_exprt result(identifier, std::move(t));
  result.add_source_location() = source_location;
  return result;
}

static symbol_exprt typecheck_atomic_fetch_op(
  const irep_idt &identifier,
  const exprt::operandst &arguments,
  const source_locationt &source_location,
  message_handlert &message_handler)
{
  messaget log(message_handler);

  if(arguments.size() != 3)
  {
    log.error().source_location = source_location;
    log.error() << "__atomic_fetch_* primitives take three arguments"
                << messaget::eom;
    throw 0;
  }

  const exprt &ptr_arg = arguments.front();

  if(ptr_arg.type().id() != ID_pointer)
  {
    log.error().source_location = source_location;
    log.error()
      << "__atomic_fetch_* primitives take a pointer as first argument"
      << messaget::eom;
    throw 0;
  }

  code_typet t(
    {code_typet::parametert(ptr_arg.type()),
     code_typet::parametert(to_pointer_type(ptr_arg.type()).base_type()),
     code_typet::parametert(signed_int_type())},
    to_pointer_type(ptr_arg.type()).base_type());
  symbol_exprt result(identifier, std::move(t));
  result.add_source_location() = source_location;
  return result;
}

/// The operations of Clang's __c11_atomic_* built-ins that operate on an
/// _Atomic object, see
/// https://clang.llvm.org/docs/LanguageExtensions.html#c11-atomic-builtins
enum class c11_atomic_opt
{
  INIT,
  LOAD,
  STORE,
  EXCHANGE,
  COMPARE_EXCHANGE_STRONG,
  COMPARE_EXCHANGE_WEAK,
  FETCH_ADD,
  FETCH_SUB,
  FETCH_AND,
  FETCH_OR,
  FETCH_XOR,
  FETCH_NAND,
  FETCH_MAX,
  FETCH_MIN
};

/// \param identifier: name of a function
/// \return the operation if \p identifier is one of Clang's __c11_atomic_*
///   built-ins that operate on an _Atomic object
static std::optional<c11_atomic_opt> c11_atomic_op(const irep_idt &identifier)
{
  static const std::map<irep_idt, c11_atomic_opt> operations = {
    {"__c11_atomic_init", c11_atomic_opt::INIT},
    {"__c11_atomic_load", c11_atomic_opt::LOAD},
    {"__c11_atomic_store", c11_atomic_opt::STORE},
    {"__c11_atomic_exchange", c11_atomic_opt::EXCHANGE},
    {"__c11_atomic_compare_exchange_strong",
     c11_atomic_opt::COMPARE_EXCHANGE_STRONG},
    {"__c11_atomic_compare_exchange_weak",
     c11_atomic_opt::COMPARE_EXCHANGE_WEAK},
    {"__c11_atomic_fetch_add", c11_atomic_opt::FETCH_ADD},
    {"__c11_atomic_fetch_sub", c11_atomic_opt::FETCH_SUB},
    {"__c11_atomic_fetch_and", c11_atomic_opt::FETCH_AND},
    {"__c11_atomic_fetch_or", c11_atomic_opt::FETCH_OR},
    {"__c11_atomic_fetch_xor", c11_atomic_opt::FETCH_XOR},
    {"__c11_atomic_fetch_nand", c11_atomic_opt::FETCH_NAND},
    {"__c11_atomic_fetch_max", c11_atomic_opt::FETCH_MAX},
    {"__c11_atomic_fetch_min", c11_atomic_opt::FETCH_MIN}};

  const auto entry = operations.find(identifier);
  if(entry == operations.end())
    return {};
  return entry->second;
}

/// \param atomic_pointer_type: the type of the first argument of a
///   __c11_atomic_* built-in, a pointer to an _Atomic type
/// \return the type of the values of the _Atomic object, which is the _Atomic
///   type without qualifiers
static typet c11_atomic_value_type(const typet &atomic_pointer_type)
{
  typet value_type = to_pointer_type(atomic_pointer_type).base_type();
  c_qualifierst::clear(value_type);
  return value_type;
}

/// Type check a call of one of Clang's __c11_atomic_* built-ins that operate on
/// an _Atomic object. These have the semantics of the "_explicit" form of the
/// C11 operation (C11 7.17.7, 7.17.8) with the same name, and Clang requires
/// a pointer to a (non-const, except for loads) _Atomic object as first
/// argument; see
/// https://clang.llvm.org/docs/LanguageExtensions.html#c11-atomic-builtins
/// \param identifier: name of the built-in
/// \param operation: the operation of \p identifier
/// \param arguments: arguments of the call, already type checked
/// \param source_location: location of the call
/// \param ns: namespace
/// \param message_handler: message handler
/// \return the built-in with a type for these arguments
static symbol_exprt typecheck_c11_atomic(
  const irep_idt &identifier,
  c11_atomic_opt operation,
  const exprt::operandst &arguments,
  const source_locationt &source_location,
  const namespacet &ns,
  message_handlert &message_handler)
{
  messaget log(message_handler);

  const bool is_compare_exchange =
    operation == c11_atomic_opt::COMPARE_EXCHANGE_STRONG ||
    operation == c11_atomic_opt::COMPARE_EXCHANGE_WEAK;
  const std::size_t number_of_arguments =
    operation == c11_atomic_opt::INIT || operation == c11_atomic_opt::LOAD ? 2
    : is_compare_exchange                                                  ? 5
                                                                           : 3;

  if(arguments.size() != number_of_arguments)
  {
    log.error().source_location = source_location;
    log.error() << identifier << " expects " << number_of_arguments
                << " arguments" << messaget::eom;
    throw 0;
  }

  // Clang's diagnostics are "address argument to atomic operation must be a
  // pointer to ..."
  const typet &object_pointer_type = arguments.front().type();
  if(
    object_pointer_type.id() != ID_pointer ||
    !to_pointer_type(object_pointer_type).base_type().get_bool(ID_C_atomic))
  {
    log.error().source_location = source_location;
    log.error() << identifier << " takes a pointer to an _Atomic type as "
                << "first argument, but got '"
                << type2c(object_pointer_type, ns) << "'" << messaget::eom;
    throw 0;
  }

  if(
    operation != c11_atomic_opt::LOAD &&
    to_pointer_type(object_pointer_type).base_type().get_bool(ID_C_constant))
  {
    log.error().source_location = source_location;
    log.error() << identifier << " takes a pointer to a non-const _Atomic "
                << "type as first argument, but got '"
                << type2c(object_pointer_type, ns) << "'" << messaget::eom;
    throw 0;
  }

  const typet value_type = c11_atomic_value_type(object_pointer_type);
  const bool is_integer =
    value_type.id() == ID_signedbv || value_type.id() == ID_unsignedbv ||
    value_type.id() == ID_c_bool || value_type.id() == ID_c_enum_tag;
  const bool is_floating_point = value_type.id() == ID_floatbv;
  const bool is_pointer = value_type.id() == ID_pointer;

  switch(operation)
  {
  case c11_atomic_opt::FETCH_ADD:
  case c11_atomic_opt::FETCH_SUB:
    if(!is_integer && !is_floating_point && !is_pointer)
    {
      log.error().source_location = source_location;
      log.error() << identifier << " takes a pointer to an atomic integer, "
                  << "pointer or floating-point type as first argument, but "
                  << "got '" << type2c(object_pointer_type, ns) << "'"
                  << messaget::eom;
      throw 0;
    }
    if(is_pointer)
    {
      const typet &object_type = to_pointer_type(value_type).base_type();
      if(
        object_type.id() == ID_empty || object_type.id() == ID_code ||
        (object_type.id() == ID_struct_tag &&
         ns.follow_tag(to_struct_tag_type(object_type)).is_incomplete()) ||
        (object_type.id() == ID_union_tag &&
         ns.follow_tag(to_union_tag_type(object_type)).is_incomplete()))
      {
        log.error().source_location = source_location;
        log.error() << identifier << " requires a pointer to a complete "
                    << "object type, but got '" << type2c(value_type, ns) << "'"
                    << messaget::eom;
        throw 0;
      }
    }
    break;
  case c11_atomic_opt::FETCH_AND:
  case c11_atomic_opt::FETCH_OR:
  case c11_atomic_opt::FETCH_XOR:
  case c11_atomic_opt::FETCH_NAND:
    if(!is_integer)
    {
      log.error().source_location = source_location;
      log.error() << identifier << " takes a pointer to an atomic integer as "
                  << "first argument, but got '"
                  << type2c(object_pointer_type, ns) << "'" << messaget::eom;
      throw 0;
    }
    break;
  case c11_atomic_opt::FETCH_MAX:
  case c11_atomic_opt::FETCH_MIN:
    if(!is_integer && !is_floating_point)
    {
      log.error().source_location = source_location;
      log.error() << identifier << " takes a pointer to an atomic integer or "
                  << "floating-point type as first argument, but got '"
                  << type2c(object_pointer_type, ns) << "'" << messaget::eom;
      throw 0;
    }
    break;
  case c11_atomic_opt::INIT:
  case c11_atomic_opt::LOAD:
  case c11_atomic_opt::STORE:
  case c11_atomic_opt::EXCHANGE:
  case c11_atomic_opt::COMPARE_EXCHANGE_STRONG:
  case c11_atomic_opt::COMPARE_EXCHANGE_WEAK:
    break;
  }

  code_typet::parameterst parameters{
    code_typet::parametert{object_pointer_type}};
  typet return_type = value_type;

  switch(operation)
  {
  case c11_atomic_opt::INIT:
    // void __c11_atomic_init(_Atomic(T) *object, T desired)
    parameters.emplace_back(value_type);
    return_type = void_type();
    break;
  case c11_atomic_opt::LOAD:
    // T __c11_atomic_load(_Atomic(T) *object, int order)
    parameters.emplace_back(signed_int_type());
    break;
  case c11_atomic_opt::STORE:
    // void __c11_atomic_store(_Atomic(T) *object, T desired, int order)
    parameters.emplace_back(value_type);
    parameters.emplace_back(signed_int_type());
    return_type = void_type();
    break;
  case c11_atomic_opt::COMPARE_EXCHANGE_STRONG:
  case c11_atomic_opt::COMPARE_EXCHANGE_WEAK:
    // _Bool __c11_atomic_compare_exchange_strong(_Atomic(T) *object,
    //   T *expected, T desired, int success, int failure)
    parameters.emplace_back(pointer_type(value_type));
    parameters.emplace_back(value_type);
    parameters.emplace_back(signed_int_type());
    parameters.emplace_back(signed_int_type());
    return_type = c_bool_type();
    break;
  case c11_atomic_opt::FETCH_ADD:
  case c11_atomic_opt::FETCH_SUB:
    // T __c11_atomic_fetch_add(_Atomic(T) *object, M operand, int order),
    // where M is ptrdiff_t if T is a pointer type, and T otherwise (C11
    // 7.17.7.5)
    parameters.emplace_back(is_pointer ? pointer_diff_type() : value_type);
    parameters.emplace_back(signed_int_type());
    break;
  case c11_atomic_opt::EXCHANGE:
  case c11_atomic_opt::FETCH_AND:
  case c11_atomic_opt::FETCH_OR:
  case c11_atomic_opt::FETCH_XOR:
  case c11_atomic_opt::FETCH_NAND:
  case c11_atomic_opt::FETCH_MAX:
  case c11_atomic_opt::FETCH_MIN:
    // T __c11_atomic_exchange(_Atomic(T) *object, T desired, int order),
    // T __c11_atomic_fetch_and(_Atomic(T) *object, T operand, int order)
    parameters.emplace_back(value_type);
    parameters.emplace_back(signed_int_type());
    break;
  }

  symbol_exprt result{
    identifier, code_typet{std::move(parameters), std::move(return_type)}};
  result.add_source_location() = source_location;
  return result;
}

std::optional<symbol_exprt>
c_typecheck_baset::typecheck_gcc_polymorphic_builtin(
  const irep_idt &identifier,
  const exprt::operandst &arguments,
  const source_locationt &source_location)
{
  // the arguments need not be type checked just yet, thus do not make
  // assumptions that would require type checking

  if(
    identifier == ID___sync_fetch_and_add ||
    identifier == ID___sync_fetch_and_sub ||
    identifier == ID___sync_fetch_and_or ||
    identifier == ID___sync_fetch_and_and ||
    identifier == ID___sync_fetch_and_xor ||
    identifier == ID___sync_fetch_and_nand ||
    identifier == ID___sync_add_and_fetch ||
    identifier == ID___sync_sub_and_fetch ||
    identifier == ID___sync_or_and_fetch ||
    identifier == ID___sync_and_and_fetch ||
    identifier == ID___sync_xor_and_fetch ||
    identifier == ID___sync_nand_and_fetch ||
    identifier == ID___sync_lock_test_and_set)
  {
    // These are polymorphic, see
    // https://gcc.gnu.org/onlinedocs/gcc/_005f_005fsync-Builtins.html
    return typecheck_sync_with_pointer_parameter(
      identifier, arguments, source_location, get_message_handler());
  }
  else if(
    identifier == ID___sync_bool_compare_and_swap ||
    identifier == ID___sync_val_compare_and_swap)
  {
    // These are polymorphic, see
    // https://gcc.gnu.org/onlinedocs/gcc/_005f_005fsync-Builtins.html
    return typecheck_sync_compare_swap(
      identifier, arguments, source_location, get_message_handler());
  }
  else if(identifier == ID___sync_lock_release)
  {
    // This is polymorphic, see
    // https://gcc.gnu.org/onlinedocs/gcc/_005f_005fsync-Builtins.html
    return typecheck_sync_lock_release(
      identifier, arguments, source_location, get_message_handler());
  }
  else if(identifier == ID___atomic_load_n)
  {
    // These are polymorphic
    // https://gcc.gnu.org/onlinedocs/gcc/_005f_005fatomic-Builtins.html
    return typecheck_atomic_load_n(
      identifier, arguments, source_location, get_message_handler());
  }
  else if(identifier == ID___atomic_store_n)
  {
    // These are polymorphic
    // https://gcc.gnu.org/onlinedocs/gcc/_005f_005fatomic-Builtins.html
    return typecheck_atomic_store_n(
      identifier, arguments, source_location, get_message_handler());
  }
  else if(identifier == ID___atomic_exchange_n)
  {
    // These are polymorphic
    // https://gcc.gnu.org/onlinedocs/gcc/_005f_005fatomic-Builtins.html
    return typecheck_atomic_exchange_n(
      identifier, arguments, source_location, get_message_handler());
  }
  else if(identifier == ID___atomic_load || identifier == ID___atomic_store)
  {
    // These are polymorphic
    // https://gcc.gnu.org/onlinedocs/gcc/_005f_005fatomic-Builtins.html
    return typecheck_atomic_load_store(
      identifier, arguments, source_location, get_message_handler());
  }
  else if(identifier == ID___atomic_exchange)
  {
    // These are polymorphic
    // https://gcc.gnu.org/onlinedocs/gcc/_005f_005fatomic-Builtins.html
    return typecheck_atomic_exchange(
      identifier, arguments, source_location, get_message_handler());
  }
  else if(
    identifier == ID___atomic_compare_exchange_n ||
    identifier == ID___atomic_compare_exchange)
  {
    // These are polymorphic
    // https://gcc.gnu.org/onlinedocs/gcc/_005f_005fatomic-Builtins.html
    return typecheck_atomic_compare_exchange(
      identifier, arguments, source_location, get_message_handler());
  }
  else if(
    identifier == ID___atomic_add_fetch ||
    identifier == ID___atomic_sub_fetch ||
    identifier == ID___atomic_and_fetch ||
    identifier == ID___atomic_xor_fetch || identifier == ID___atomic_or_fetch ||
    identifier == ID___atomic_nand_fetch)
  {
    // These are polymorphic
    // https://gcc.gnu.org/onlinedocs/gcc/_005f_005fatomic-Builtins.html
    return typecheck_atomic_op_fetch(
      identifier, arguments, source_location, get_message_handler());
  }
  else if(
    identifier == ID___atomic_fetch_add ||
    identifier == ID___atomic_fetch_sub ||
    identifier == ID___atomic_fetch_and ||
    identifier == ID___atomic_fetch_xor || identifier == ID___atomic_fetch_or ||
    identifier == ID___atomic_fetch_nand)
  {
    // These are polymorphic
    // https://gcc.gnu.org/onlinedocs/gcc/_005f_005fatomic-Builtins.html
    return typecheck_atomic_fetch_op(
      identifier, arguments, source_location, get_message_handler());
  }
  else if(config.ansi_c.mode == configt::ansi_ct::flavourt::CLANG)
  {
    // Clang only, GCC does not have these
    if(const auto operation = c11_atomic_op(identifier))
    {
      return typecheck_c11_atomic(
        identifier,
        *operation,
        arguments,
        source_location,
        *this,
        get_message_handler());
    }
  }

  return {};
}

/// The largest size in bytes of objects for which Clang always uses atomic
/// instructions on the target, rather than calls of libatomic
/// (TargetInfo::MaxAtomicInlineWidth in clang/lib/Basic/Targets/AArch64.cpp
/// and X86.h, Clang 21), for the targets where it does not depend on CPU
/// features that goto-cc does not record: on x86-64 it is 16 with -mcx16, and
/// on i386 8 with CMPXCHG8B.
/// \return the size, or an empty optional if it is not known
static std::optional<std::size_t> clang_max_atomic_inline_size()
{
  if(config.ansi_c.arch == "arm64")
    return 16;
  else if(config.ansi_c.arch == "x86_64")
    return 8;
  else if(config.ansi_c.arch == "i386")
    return 4;
  else
    return {};
}

bool c_typecheck_baset::typecheck_c11_atomic_fence_or_lock_free(
  side_effect_expr_function_callt &expr)
{
  symbol_exprt &function = to_symbol_expr(expr.function());
  const irep_idt identifier = function.identifier();
  irep_idt gcc_identifier;

  if(identifier == "__c11_atomic_is_lock_free")
  {
    // _Bool __c11_atomic_is_lock_free(size_t size), whose argument is the
    // size of the _Atomic object. Clang evaluates it to true if size is a
    // constant power of two that is at most the size of the largest atomic
    // instructions of the target, and otherwise calls
    // __atomic_is_lock_free(size, NULL) (clang/lib/AST/ExprConstant.cpp).
    if(expr.arguments().size() != 1)
    {
      error().source_location = function.source_location();
      error() << identifier << " expects one argument" << eom;
      throw 0;
    }

    exprt size =
      typecast_exprt::conditional_cast(expr.arguments().front(), size_type());
    simplify(size, *this);
    const auto size_int = numeric_cast<std::size_t>(size);
    const auto max_inline_size = clang_max_atomic_inline_size();
    if(
      size_int.has_value() && max_inline_size.has_value() && *size_int != 0 &&
      (*size_int & (*size_int - 1)) == 0 && *size_int <= *max_inline_size)
    {
      exprt result = from_integer(1, c_bool_type());
      result.add_source_location() = expr.source_location();
      expr.swap(result);
      return true;
    }

    gcc_identifier = "__atomic_is_lock_free";
    expr.arguments().push_back(null_pointer_exprt{pointer_type(void_type())});
  }
  else
  {
    // C11's atomic_thread_fence and atomic_signal_fence (C11 7.17.4) are
    // GCC's __atomic_thread_fence and __atomic_signal_fence
    gcc_identifier = identifier == "__c11_atomic_thread_fence"
                       ? "__atomic_thread_fence"
                       : "__atomic_signal_fence";
  }

  if(!symbol_table.has_symbol(gcc_identifier))
  {
    const bool not_a_builtin = builtin_factory(gcc_identifier);
    CHECK_RETURN(!not_a_builtin);
  }
  function.identifier(gcc_identifier);

  return false;
}

static symbolt result_symbol(
  const irep_idt &identifier,
  const typet &type,
  const source_locationt &source_location,
  symbol_table_baset &symbol_table)
{
  symbolt symbol{id2string(identifier) + "::1::result", type, ID_C};
  symbol.base_name = "result";
  symbol.location = source_location;
  symbol.is_file_local = true;
  symbol.is_lvalue = true;
  symbol.is_thread_local = true;

  symbol_table.add(symbol);

  return symbol;
}

static void instantiate_atomic_fetch_op(
  const irep_idt &identifier,
  const irep_idt &identifier_with_type,
  const code_typet &code_type,
  const source_locationt &source_location,
  const std::vector<symbol_exprt> &parameter_exprs,
  symbol_table_baset &symbol_table,
  code_blockt &block)
{
  // type __sync_fetch_and_OP(type *ptr, type value, ...)
  // { type result; result = *ptr; *ptr = result OP value; return result; }
  const typet &type = code_type.return_type();

  const symbol_exprt result =
    result_symbol(identifier_with_type, type, source_location, symbol_table)
      .symbol_expr();
  block.add(codet{ID_decl_block, {code_frontend_declt{result}}});

  // place operations on *ptr in an atomic section
  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_begin"),
    {},
    code_typet{{}, void_type()},
    source_location}});

  // build *ptr
  const dereference_exprt deref_ptr{parameter_exprs[0]};

  block.add(code_frontend_assignt{result, deref_ptr});

  // build *ptr = result OP arguments[1];
  irep_idt op_id = identifier == ID___atomic_fetch_add
                     ? ID_plus
                     : identifier == ID___atomic_fetch_sub
                         ? ID_minus
                         : identifier == ID___atomic_fetch_or
                             ? ID_bitor
                             : identifier == ID___atomic_fetch_and
                                 ? ID_bitand
                                 : identifier == ID___atomic_fetch_xor
                                     ? ID_bitxor
                                     : identifier == ID___atomic_fetch_nand
                                         ? ID_bitnand
                                         : ID_nil;
  binary_exprt op_expr{result, op_id, parameter_exprs[1], type};
  block.add(code_frontend_assignt{deref_ptr, std::move(op_expr)});

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless("__atomic_thread_fence")
      .with_source_location(source_location),
    {parameter_exprs[2]},
    typet{},
    source_location}});

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_end"),
    {},
    code_typet{{}, void_type()},
    source_location}});

  block.add(code_returnt{result});
}

static void instantiate_atomic_op_fetch(
  const irep_idt &identifier,
  const irep_idt &identifier_with_type,
  const code_typet &code_type,
  const source_locationt &source_location,
  const std::vector<symbol_exprt> &parameter_exprs,
  symbol_table_baset &symbol_table,
  code_blockt &block)
{
  // type __sync_OP_and_fetch(type *ptr, type value, ...)
  // { type result; result = *ptr OP value; *ptr = result; return result; }
  const typet &type = code_type.return_type();

  const symbol_exprt result =
    result_symbol(identifier_with_type, type, source_location, symbol_table)
      .symbol_expr();
  block.add(codet{ID_decl_block, {code_frontend_declt{result}}});

  // place operations on *ptr in an atomic section
  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_begin"),
    {},
    code_typet{{}, void_type()},
    source_location}});

  // build *ptr
  const dereference_exprt deref_ptr{parameter_exprs[0]};

  // build result = *ptr OP arguments[1];
  irep_idt op_id = identifier == ID___atomic_add_fetch
                     ? ID_plus
                     : identifier == ID___atomic_sub_fetch
                         ? ID_minus
                         : identifier == ID___atomic_or_fetch
                             ? ID_bitor
                             : identifier == ID___atomic_and_fetch
                                 ? ID_bitand
                                 : identifier == ID___atomic_xor_fetch
                                     ? ID_bitxor
                                     : identifier == ID___atomic_nand_fetch
                                         ? ID_bitnand
                                         : ID_nil;
  binary_exprt op_expr{deref_ptr, op_id, parameter_exprs[1], type};
  block.add(code_frontend_assignt{result, std::move(op_expr)});

  block.add(code_frontend_assignt{deref_ptr, result});

  // this instruction implies an mfence, i.e., WRfence
  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless("__atomic_thread_fence")
      .with_source_location(source_location),
    {parameter_exprs[2]},
    typet{},
    source_location}});

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_end"),
    {},
    code_typet{{}, void_type()},
    source_location}});

  block.add(code_returnt{result});
}

static void instantiate_sync_fetch(
  const irep_idt &identifier,
  const irep_idt &identifier_with_type,
  const code_typet &code_type,
  const source_locationt &source_location,
  const std::vector<symbol_exprt> &parameter_exprs,
  code_blockt &block)
{
  // implement by calling their __atomic_ counterparts with memorder SEQ_CST
  std::string atomic_name = "__atomic_" + id2string(identifier).substr(7);
  atomic_name.replace(atomic_name.find("_and_"), 5, "_");

  exprt::operandst arguments{
    parameter_exprs[0],
    parameter_exprs[1],
    from_integer(std::memory_order_seq_cst, signed_int_type())};

  block.add(code_returnt{side_effect_expr_function_callt{
    symbol_exprt::typeless(atomic_name).with_source_location(source_location),
    std::move(arguments),
    typet{},
    source_location}});
}

static void instantiate_sync_bool_compare_and_swap(
  const irep_idt &identifier_with_type,
  const code_typet &code_type,
  const source_locationt &source_location,
  const std::vector<symbol_exprt> &parameter_exprs,
  code_blockt &block)
{
  // These builtins perform an atomic compare and swap. That is, if the
  // current value of *ptr is oldval, then write newval into *ptr.  The
  // "bool" version returns true if the comparison is successful and
  // newval was written.  The "val" version returns the contents of *ptr
  // before the operation.

  // _Bool __sync_bool_compare_and_swap(type *ptr, type old, type new, ...)

  block.add(code_returnt{side_effect_expr_function_callt{
    symbol_exprt::typeless(ID___atomic_compare_exchange)
      .with_source_location(source_location),
    {parameter_exprs[0],
     address_of_exprt{parameter_exprs[1]},
     address_of_exprt{parameter_exprs[2]},
     from_integer(0, c_bool_type()),
     from_integer(std::memory_order_seq_cst, signed_int_type()),
     from_integer(std::memory_order_seq_cst, signed_int_type())},
    typet{},
    source_location}});
}

static void instantiate_sync_val_compare_and_swap(
  const irep_idt &identifier_with_type,
  const code_typet &code_type,
  const source_locationt &source_location,
  const std::vector<symbol_exprt> &parameter_exprs,
  symbol_table_baset &symbol_table,
  code_blockt &block)
{
  // type __sync_val_compare_and_swap(type *ptr, type old, type new, ...)
  // { type result = *ptr; if(result == old) *ptr = new; return result; }
  const typet &type = code_type.return_type();

  const symbol_exprt result =
    result_symbol(identifier_with_type, type, source_location, symbol_table)
      .symbol_expr();
  block.add(codet{ID_decl_block, {code_frontend_declt{result}}});

  // place operations on *ptr in an atomic section
  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_begin"),
    {},
    code_typet{{}, void_type()},
    source_location}});

  // build *ptr
  const dereference_exprt deref_ptr{parameter_exprs[0]};

  block.add(code_frontend_assignt{result, deref_ptr});

  code_frontend_assignt assign{deref_ptr, parameter_exprs[2]};
  assign.add_source_location() = source_location;
  block.add(code_ifthenelset{equal_exprt{result, parameter_exprs[1]},
                             std::move(assign)});

  // this instruction implies an mfence, i.e., WRfence
  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "fence"),
    {string_constantt{ID_WRfence}},
    typet{},
    source_location}});

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_end"),
    {},
    code_typet{{}, void_type()},
    source_location}});

  block.add(code_returnt{result});
}

static void instantiate_sync_lock_test_and_set(
  const irep_idt &identifier_with_type,
  const code_typet &code_type,
  const source_locationt &source_location,
  const std::vector<symbol_exprt> &parameter_exprs,
  symbol_table_baset &symbol_table,
  code_blockt &block)
{
  // type __sync_lock_test_and_set (type *ptr, type value, ...)

  // This builtin, as described by Intel, is not a traditional
  // test-and-set operation, but rather an atomic exchange operation.
  // It writes value into *ptr, and returns the previous contents of
  // *ptr.  Many targets have only minimal support for such locks, and
  // do not support a full exchange operation.  In this case, a target
  // may support reduced functionality here by which the only valid
  // value to store is the immediate constant 1.  The exact value
  // actually stored in *ptr is implementation defined.
  const typet &type = code_type.return_type();

  const symbol_exprt result =
    result_symbol(identifier_with_type, type, source_location, symbol_table)
      .symbol_expr();
  block.add(codet{ID_decl_block, {code_frontend_declt{result}}});

  // place operations on *ptr in an atomic section
  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_begin"),
    {},
    code_typet{{}, void_type()},
    source_location}});

  // build *ptr
  const dereference_exprt deref_ptr{parameter_exprs[0]};

  block.add(code_frontend_assignt{result, deref_ptr});

  block.add(code_frontend_assignt{deref_ptr, parameter_exprs[1]});

  // This built-in function is not a full barrier, but rather an acquire
  // barrier.
  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "fence"),
    {string_constantt{ID_RRfence}, {string_constantt{ID_RRfence}}},
    typet{},
    source_location}});

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_end"),
    {},
    code_typet{{}, void_type()},
    source_location}});

  block.add(code_returnt{result});
}

static void instantiate_sync_lock_release(
  const irep_idt &identifier_with_type,
  const code_typet &code_type,
  const source_locationt &source_location,
  const std::vector<symbol_exprt> &parameter_exprs,
  code_blockt &block)
{
  // void __sync_lock_release (type *ptr, ...)

  // This built-in function releases the lock acquired by
  // __sync_lock_test_and_set. Normally this means writing the constant 0 to
  // *ptr.
  const typet &type = to_pointer_type(parameter_exprs[0].type()).base_type();

  // place operations on *ptr in an atomic section
  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_begin"),
    {},
    code_typet{{}, void_type()},
    source_location}});

  block.add(code_frontend_assignt{dereference_exprt{parameter_exprs[0]},
                                  typecast_exprt::conditional_cast(
                                    from_integer(0, signed_int_type()), type)});

  // This built-in function is not a full barrier, but rather a release
  // barrier.
  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "fence"),
    {string_constantt{ID_WRfence}, {string_constantt{ID_WWfence}}},
    typet{},
    source_location}});

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_end"),
    {},
    code_typet{{}, void_type()},
    source_location}});
}

static void instantiate_atomic_load(
  const irep_idt &identifier_with_type,
  const code_typet &code_type,
  const source_locationt &source_location,
  const std::vector<symbol_exprt> &parameter_exprs,
  code_blockt &block)
{
  // void __atomic_load (type *ptr, type *ret, int memorder)
  // This is the generic version of an atomic load. It returns the contents of
  // *ptr in *ret.

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_begin"),
    {},
    code_typet{{}, void_type()},
    source_location}});

  block.add(code_frontend_assignt{dereference_exprt{parameter_exprs[1]},
                                  dereference_exprt{parameter_exprs[0]}});

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless("__atomic_thread_fence")
      .with_source_location(source_location),
    {parameter_exprs[2]},
    typet{},
    source_location}});

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_end"),
    {},
    code_typet{{}, void_type()},
    source_location}});
}

static void instantiate_atomic_load_n(
  const irep_idt &identifier_with_type,
  const code_typet &code_type,
  const source_locationt &source_location,
  const std::vector<symbol_exprt> &parameter_exprs,
  symbol_table_baset &symbol_table,
  code_blockt &block)
{
  // type __atomic_load_n (type *ptr, int memorder)
  // This built-in function implements an atomic load operation. It returns
  // the contents of *ptr.
  const typet &type = code_type.return_type();

  const symbol_exprt result =
    result_symbol(identifier_with_type, type, source_location, symbol_table)
      .symbol_expr();
  block.add(codet{ID_decl_block, {code_frontend_declt{result}}});

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(ID___atomic_load)
      .with_source_location(source_location),
    {parameter_exprs[0], address_of_exprt{result}, parameter_exprs[1]},
    typet{},
    source_location}});

  block.add(code_returnt{result});
}

static void instantiate_atomic_store(
  const irep_idt &identifier_with_type,
  const code_typet &code_type,
  const source_locationt &source_location,
  const std::vector<symbol_exprt> &parameter_exprs,
  code_blockt &block)
{
  //  void __atomic_store (type *ptr, type *val, int memorder)
  //  This is the generic version of an atomic store. It stores the value of
  //  *val into *ptr.

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_begin"),
    {},
    code_typet{{}, void_type()},
    source_location}});

  block.add(code_frontend_assignt{dereference_exprt{parameter_exprs[0]},
                                  dereference_exprt{parameter_exprs[1]}});

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless("__atomic_thread_fence")
      .with_source_location(source_location),
    {parameter_exprs[2]},
    typet{},
    source_location}});

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_end"),
    {},
    code_typet{{}, void_type()},
    source_location}});
}

static void instantiate_atomic_store_n(
  const irep_idt &identifier_with_type,
  const code_typet &code_type,
  const source_locationt &source_location,
  const std::vector<symbol_exprt> &parameter_exprs,
  code_blockt &block)
{
  // void __atomic_store_n (type *ptr, type val, int memorder)
  // This built-in function implements an atomic store operation. It writes
  // val into *ptr.

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(ID___atomic_store)
      .with_source_location(source_location),
    {parameter_exprs[0],
     address_of_exprt{parameter_exprs[1]},
     parameter_exprs[2]},
    typet{},
    source_location}});
}

static void instantiate_atomic_exchange(
  const irep_idt &identifier_with_type,
  const code_typet &code_type,
  const source_locationt &source_location,
  const std::vector<symbol_exprt> &parameter_exprs,
  code_blockt &block)
{
  // void __atomic_exchange (type *ptr, type *val, type *ret, int memorder)
  // This is the generic version of an atomic exchange. It stores the contents
  // of *val into *ptr. The original value of *ptr is copied into *ret.

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_begin"),
    {},
    code_typet{{}, void_type()},
    source_location}});

  block.add(code_frontend_assignt{dereference_exprt{parameter_exprs[2]},
                                  dereference_exprt{parameter_exprs[0]}});
  block.add(code_frontend_assignt{dereference_exprt{parameter_exprs[0]},
                                  dereference_exprt{parameter_exprs[1]}});

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless("__atomic_thread_fence")
      .with_source_location(source_location),
    {parameter_exprs[3]},
    typet{},
    source_location}});

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_end"),
    {},
    code_typet{{}, void_type()},
    source_location}});
}

static void instantiate_atomic_exchange_n(
  const irep_idt &identifier_with_type,
  const code_typet &code_type,
  const source_locationt &source_location,
  const std::vector<symbol_exprt> &parameter_exprs,
  symbol_table_baset &symbol_table,
  code_blockt &block)
{
  // type __atomic_exchange_n (type *ptr, type val, int memorder)
  // This built-in function implements an atomic exchange operation. It writes
  // val into *ptr, and returns the previous contents of *ptr.
  const typet &type = code_type.return_type();

  const symbol_exprt result =
    result_symbol(identifier_with_type, type, source_location, symbol_table)
      .symbol_expr();
  block.add(codet{ID_decl_block, {code_frontend_declt{result}}});

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(ID___atomic_exchange)
      .with_source_location(source_location),
    {parameter_exprs[0],
     address_of_exprt{parameter_exprs[1]},
     address_of_exprt{result},
     parameter_exprs[2]},
    typet{},
    source_location}});

  block.add(code_returnt{result});
}

static void instantiate_atomic_compare_exchange(
  const irep_idt &identifier_with_type,
  const code_typet &code_type,
  const source_locationt &source_location,
  const std::vector<symbol_exprt> &parameter_exprs,
  symbol_table_baset &symbol_table,
  code_blockt &block)
{
  // bool __atomic_compare_exchange (type *ptr, type *expected, type *desired,
  // bool weak, int success_memorder, int failure_memorder)
  // This built-in function implements an atomic compare and exchange
  // operation. This compares the contents of *ptr with the contents of
  // *expected. If equal, the operation is a read-modify-write operation that
  // writes *desired into *ptr. If they are not equal, the operation is a read
  // and the current contents of *ptr are written into *expected. weak is true
  // for weak compare_exchange, which may fail spuriously, and false for the
  // strong variation, which never fails spuriously. Many targets only offer
  // the strong variation and ignore the parameter.

  const symbol_exprt result =
    result_symbol(
      identifier_with_type, c_bool_type(), source_location, symbol_table)
      .symbol_expr();
  block.add(codet{ID_decl_block, {code_frontend_declt{result}}});

  // place operations on *ptr in an atomic section
  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_begin"),
    {},
    code_typet{{}, void_type()},
    source_location}});

  // build *ptr
  const dereference_exprt deref_ptr{parameter_exprs[0]};

  block.add(code_frontend_assignt{
    result,
    typecast_exprt::conditional_cast(
      equal_exprt{deref_ptr, dereference_exprt{parameter_exprs[1]}},
      result.type())});

  // we never fail spuriously, and ignore parameter_exprs[3]
  code_frontend_assignt assign{deref_ptr,
                               dereference_exprt{parameter_exprs[2]}};
  assign.add_source_location() = source_location;
  code_expressiont success_fence{side_effect_expr_function_callt{
    symbol_exprt::typeless("__atomic_thread_fence")
      .with_source_location(source_location),
    {parameter_exprs[4]},
    typet{},
    source_location}};
  success_fence.add_source_location() = source_location;

  code_frontend_assignt assign_not_equal{dereference_exprt{parameter_exprs[1]},
                                         deref_ptr};
  assign_not_equal.add_source_location() = source_location;
  code_expressiont failure_fence{side_effect_expr_function_callt{
    symbol_exprt::typeless("__atomic_thread_fence")
      .with_source_location(source_location),
    {parameter_exprs[5]},
    typet{},
    source_location}};
  failure_fence.add_source_location() = source_location;

  block.add(code_ifthenelset{
    result,
    code_blockt{{std::move(assign), std::move(success_fence)}},
    code_blockt{{std::move(assign_not_equal), std::move(failure_fence)}}});

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_end"),
    {},
    code_typet{{}, void_type()},
    source_location}});

  block.add(code_returnt{result});
}

static void instantiate_atomic_compare_exchange_n(
  const irep_idt &identifier_with_type,
  const code_typet &code_type,
  const source_locationt &source_location,
  const std::vector<symbol_exprt> &parameter_exprs,
  code_blockt &block)
{
  // bool __atomic_compare_exchange_n (type *ptr, type *expected, type
  // desired, bool weak, int success_memorder, int failure_memorder)

  block.add(code_returnt{side_effect_expr_function_callt{
    symbol_exprt::typeless(ID___atomic_compare_exchange)
      .with_source_location(source_location),
    {parameter_exprs[0],
     parameter_exprs[1],
     address_of_exprt{parameter_exprs[2]},
     parameter_exprs[3],
     parameter_exprs[4],
     parameter_exprs[5]},
    typet{},
    source_location}});
}

/// Build the body of the instance of one of Clang's __c11_atomic_* built-ins
/// that operate on an _Atomic object. Loads, stores, exchanges and
/// compare-and-exchange operations use GCC's generic __atomic_* built-ins on
/// the object's non-atomic type, the read-modify-write operations follow
/// instantiate_atomic_fetch_op.
/// \param operation: the operation of the built-in
/// \param identifier_with_type: name of the instance
/// \param source_location: location of the call
/// \param parameter_exprs: parameters of the instance
/// \param symbol_table: symbol table, for the instance's local variables
/// \param [out] block: the body
static void instantiate_c11_atomic(
  c11_atomic_opt operation,
  const irep_idt &identifier_with_type,
  const source_locationt &source_location,
  const std::vector<symbol_exprt> &parameter_exprs,
  symbol_table_baset &symbol_table,
  code_blockt &block)
{
  const typet value_type = c11_atomic_value_type(parameter_exprs[0].type());
  // the _Atomic object, for GCC's built-ins, which do not take _Atomic types
  const already_typechecked_exprt object_pointer{
    typecast_exprt{parameter_exprs[0], pointer_type(value_type)}};

  const auto call =
    [&source_location](const irep_idt &function, exprt::operandst arguments)
  {
    return side_effect_expr_function_callt{
      symbol_exprt::typeless(function).with_source_location(source_location),
      std::move(arguments),
      typet{},
      source_location};
  };

  const auto new_result = [&]()
  {
    const symbol_exprt result =
      result_symbol(
        identifier_with_type, value_type, source_location, symbol_table)
        .symbol_expr();
    block.add(codet{ID_decl_block, {code_frontend_declt{result}}});
    return result;
  };

  switch(operation)
  {
  case c11_atomic_opt::INIT:
    // initialisation is not an atomic operation (C11 7.17.2.2)
    block.add(code_frontend_assignt{
      dereference_exprt{parameter_exprs[0]}, parameter_exprs[1]});
    return;
  case c11_atomic_opt::LOAD:
  {
    const symbol_exprt result = new_result();
    block.add(code_expressiont{call(
      ID___atomic_load,
      {object_pointer, address_of_exprt{result}, parameter_exprs[1]})});
    block.add(code_returnt{result});
    return;
  }
  case c11_atomic_opt::STORE:
    block.add(code_expressiont{call(
      ID___atomic_store,
      {object_pointer,
       address_of_exprt{parameter_exprs[1]},
       parameter_exprs[2]})});
    return;
  case c11_atomic_opt::EXCHANGE:
  {
    const symbol_exprt result = new_result();
    block.add(code_expressiont{call(
      ID___atomic_exchange,
      {object_pointer,
       address_of_exprt{parameter_exprs[1]},
       address_of_exprt{result},
       parameter_exprs[2]})});
    block.add(code_returnt{result});
    return;
  }
  case c11_atomic_opt::COMPARE_EXCHANGE_STRONG:
  case c11_atomic_opt::COMPARE_EXCHANGE_WEAK:
    // As in GCC's __atomic_compare_exchange, which ignores the "weak"
    // argument, a weak compare-and-exchange does not fail spuriously.
    block.add(code_returnt{call(
      ID___atomic_compare_exchange,
      {object_pointer,
       parameter_exprs[1],
       address_of_exprt{parameter_exprs[2]},
       from_integer(
         operation == c11_atomic_opt::COMPARE_EXCHANGE_WEAK ? 1 : 0,
         c_bool_type()),
       parameter_exprs[3],
       parameter_exprs[4]})});
    return;
  case c11_atomic_opt::FETCH_ADD:
  case c11_atomic_opt::FETCH_SUB:
  case c11_atomic_opt::FETCH_AND:
  case c11_atomic_opt::FETCH_OR:
  case c11_atomic_opt::FETCH_XOR:
  case c11_atomic_opt::FETCH_NAND:
  case c11_atomic_opt::FETCH_MAX:
  case c11_atomic_opt::FETCH_MIN:
    break;
  }

  // T __c11_atomic_fetch_OP(_Atomic(T) *object, M operand, int order)
  // { T result; result = *object; *object = result OP operand;
  //   return result; }, with the operations on *object in an atomic section
  const symbol_exprt result = new_result();
  const exprt &operand = parameter_exprs[1];
  const dereference_exprt object{parameter_exprs[0]};

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_begin"),
    {},
    code_typet{{}, void_type()},
    source_location}});

  block.add(code_frontend_assignt{result, object});

  exprt new_value;
  switch(operation)
  {
  case c11_atomic_opt::FETCH_ADD:
    // for a pointer type, this is pointer arithmetic (C11 7.17.7.5)
    new_value = binary_exprt{result, ID_plus, operand, value_type};
    break;
  case c11_atomic_opt::FETCH_SUB:
    new_value = binary_exprt{result, ID_minus, operand, value_type};
    break;
  case c11_atomic_opt::FETCH_AND:
    new_value = binary_exprt{result, ID_bitand, operand, value_type};
    break;
  case c11_atomic_opt::FETCH_OR:
    new_value = binary_exprt{result, ID_bitor, operand, value_type};
    break;
  case c11_atomic_opt::FETCH_XOR:
    new_value = binary_exprt{result, ID_bitxor, operand, value_type};
    break;
  case c11_atomic_opt::FETCH_NAND:
    new_value = binary_exprt{result, ID_bitnand, operand, value_type};
    break;
  case c11_atomic_opt::FETCH_MAX:
  case c11_atomic_opt::FETCH_MIN:
  {
    const irep_idt relation =
      operation == c11_atomic_opt::FETCH_MAX ? ID_gt : ID_lt;
    new_value = if_exprt{
      binary_relation_exprt{operand, relation, result}, operand, result};
    // Clang uses LLVM's atomicrmw fmax and fmin for floating-point types,
    // which, like llvm.maxnum and llvm.minnum, return the other operand if
    // one of them is NaN
    if(value_type.id() == ID_floatbv)
    {
      new_value = if_exprt{
        notequal_exprt{result, result},
        operand,
        if_exprt{notequal_exprt{operand, operand}, result, new_value}};
    }
    break;
  }
  case c11_atomic_opt::INIT:
  case c11_atomic_opt::LOAD:
  case c11_atomic_opt::STORE:
  case c11_atomic_opt::EXCHANGE:
  case c11_atomic_opt::COMPARE_EXCHANGE_STRONG:
  case c11_atomic_opt::COMPARE_EXCHANGE_WEAK:
    UNREACHABLE;
  }
  block.add(code_frontend_assignt{object, std::move(new_value)});

  block.add(
    code_expressiont{call("__atomic_thread_fence", {parameter_exprs[2]})});

  block.add(code_expressiont{side_effect_expr_function_callt{
    symbol_exprt::typeless(CPROVER_PREFIX "atomic_end"),
    {},
    code_typet{{}, void_type()},
    source_location}});

  block.add(code_returnt{result});
}

code_blockt c_typecheck_baset::instantiate_gcc_polymorphic_builtin(
  const irep_idt &identifier,
  const symbol_exprt &function_symbol)
{
  const irep_idt &identifier_with_type = function_symbol.identifier();
  const code_typet &code_type = to_code_type(function_symbol.type());
  const source_locationt &source_location = function_symbol.source_location();

  std::vector<symbol_exprt> parameter_exprs;
  parameter_exprs.reserve(code_type.parameters().size());
  for(const auto &parameter : code_type.parameters())
  {
    parameter_exprs.push_back(lookup(parameter.get_identifier()).symbol_expr());
  }

  code_blockt block;

  if(
    identifier == ID___atomic_fetch_add ||
    identifier == ID___atomic_fetch_sub || identifier == ID___atomic_fetch_or ||
    identifier == ID___atomic_fetch_and ||
    identifier == ID___atomic_fetch_xor || identifier == ID___atomic_fetch_nand)
  {
    instantiate_atomic_fetch_op(
      identifier,
      identifier_with_type,
      code_type,
      source_location,
      parameter_exprs,
      symbol_table,
      block);
  }
  else if(
    identifier == ID___atomic_add_fetch ||
    identifier == ID___atomic_sub_fetch || identifier == ID___atomic_or_fetch ||
    identifier == ID___atomic_and_fetch ||
    identifier == ID___atomic_xor_fetch || identifier == ID___atomic_nand_fetch)
  {
    instantiate_atomic_op_fetch(
      identifier,
      identifier_with_type,
      code_type,
      source_location,
      parameter_exprs,
      symbol_table,
      block);
  }
  else if(
    identifier == ID___sync_fetch_and_add ||
    identifier == ID___sync_fetch_and_sub ||
    identifier == ID___sync_fetch_and_or ||
    identifier == ID___sync_fetch_and_and ||
    identifier == ID___sync_fetch_and_xor ||
    identifier == ID___sync_fetch_and_nand ||
    identifier == ID___sync_add_and_fetch ||
    identifier == ID___sync_sub_and_fetch ||
    identifier == ID___sync_or_and_fetch ||
    identifier == ID___sync_and_and_fetch ||
    identifier == ID___sync_xor_and_fetch ||
    identifier == ID___sync_nand_and_fetch)
  {
    instantiate_sync_fetch(
      identifier,
      identifier_with_type,
      code_type,
      source_location,
      parameter_exprs,
      block);
  }
  else if(identifier == ID___sync_bool_compare_and_swap)
  {
    instantiate_sync_bool_compare_and_swap(
      identifier_with_type, code_type, source_location, parameter_exprs, block);
  }
  else if(identifier == ID___sync_val_compare_and_swap)
  {
    instantiate_sync_val_compare_and_swap(
      identifier_with_type,
      code_type,
      source_location,
      parameter_exprs,
      symbol_table,
      block);
  }
  else if(identifier == ID___sync_lock_test_and_set)
  {
    instantiate_sync_lock_test_and_set(
      identifier_with_type,
      code_type,
      source_location,
      parameter_exprs,
      symbol_table,
      block);
  }
  else if(identifier == ID___sync_lock_release)
  {
    instantiate_sync_lock_release(
      identifier_with_type, code_type, source_location, parameter_exprs, block);
  }
  else if(identifier == ID___atomic_load)
  {
    instantiate_atomic_load(
      identifier_with_type, code_type, source_location, parameter_exprs, block);
  }
  else if(identifier == ID___atomic_load_n)
  {
    instantiate_atomic_load_n(
      identifier_with_type,
      code_type,
      source_location,
      parameter_exprs,
      symbol_table,
      block);
  }
  else if(identifier == ID___atomic_store)
  {
    instantiate_atomic_store(
      identifier_with_type, code_type, source_location, parameter_exprs, block);
  }
  else if(identifier == ID___atomic_store_n)
  {
    instantiate_atomic_store_n(
      identifier_with_type, code_type, source_location, parameter_exprs, block);
  }
  else if(identifier == ID___atomic_exchange)
  {
    instantiate_atomic_exchange(
      identifier_with_type, code_type, source_location, parameter_exprs, block);
  }
  else if(identifier == ID___atomic_exchange_n)
  {
    instantiate_atomic_exchange_n(
      identifier_with_type,
      code_type,
      source_location,
      parameter_exprs,
      symbol_table,
      block);
  }
  else if(identifier == ID___atomic_compare_exchange)
  {
    instantiate_atomic_compare_exchange(
      identifier_with_type,
      code_type,
      source_location,
      parameter_exprs,
      symbol_table,
      block);
  }
  else if(identifier == ID___atomic_compare_exchange_n)
  {
    instantiate_atomic_compare_exchange_n(
      identifier_with_type, code_type, source_location, parameter_exprs, block);
  }
  else if(const auto operation = c11_atomic_op(identifier))
  {
    instantiate_c11_atomic(
      *operation,
      identifier_with_type,
      source_location,
      parameter_exprs,
      symbol_table,
      block);
  }
  else
  {
    UNREACHABLE;
  }

  for(auto &statement : block.statements())
    statement.add_source_location() = source_location;

  return block;
}

exprt c_typecheck_baset::typecheck_shuffle_vector(
  const side_effect_expr_function_callt &expr)
{
  const exprt &f_op = expr.function();
  const source_locationt &source_location = expr.source_location();
  const irep_idt &identifier = to_symbol_expr(f_op).identifier();

  exprt::operandst arguments = expr.arguments();

  if(identifier == "__builtin_shuffle")
  {
    // https://gcc.gnu.org/onlinedocs/gcc/Vector-Extensions.html and
    // https://github.com/OpenCL/man/blob/master/shuffle.adoc
    if(arguments.size() != 2 && arguments.size() != 3)
    {
      error().source_location = f_op.source_location();
      error() << "__builtin_shuffle expects two or three arguments" << eom;
      throw 0;
    }

    for(exprt &arg : arguments)
    {
      if(arg.type().id() != ID_vector)
      {
        error().source_location = f_op.source_location();
        error() << "__builtin_shuffle expects vector arguments" << eom;
        throw 0;
      }
    }

    const exprt &arg0 = arguments[0];
    const vector_typet &input_vec_type = to_vector_type(arg0.type());

    std::optional<exprt> arg1;
    if(arguments.size() == 3)
    {
      if(arguments[1].type() != input_vec_type)
      {
        error().source_location = f_op.source_location();
        error() << "__builtin_shuffle expects input vectors of the same type"
                << eom;
        throw 0;
      }
      arg1 = arguments[1];
    }
    const exprt &indices = arguments.back();
    const vector_typet &indices_type = to_vector_type(indices.type());
    const std::size_t indices_size =
      numeric_cast_v<std::size_t>(indices_type.size());

    exprt::operandst operands;
    operands.reserve(indices_size);

    auto input_size = numeric_cast<mp_integer>(input_vec_type.size());
    CHECK_RETURN(input_size.has_value());
    if(arg1.has_value())
      input_size = *input_size * 2;
    constant_exprt size =
      from_integer(*input_size, indices_type.element_type());

    for(std::size_t i = 0; i < indices_size; ++i)
    {
      // only the least significant bits of each mask element are considered
      mod_exprt mod_index{index_exprt{indices, from_integer(i, c_index_type())},
                          size};
      mod_index.add_source_location() = source_location;
      operands.push_back(std::move(mod_index));
    }

    return shuffle_vector_exprt{arg0, arg1, std::move(operands)};
  }
  else if(identifier == "__builtin_shufflevector")
  {
    // https://clang.llvm.org/docs/LanguageExtensions.html#langext-builtin-shufflevector
    if(arguments.size() < 2)
    {
      error().source_location = f_op.source_location();
      error() << "__builtin_shufflevector expects two or more arguments" << eom;
      throw 0;
    }

    exprt::operandst operands;
    operands.reserve(arguments.size() - 2);

    for(std::size_t i = 0; i < arguments.size(); ++i)
    {
      exprt &arg_i = arguments[i];

      if(i <= 1 && arg_i.type().id() != ID_vector)
      {
        error().source_location = f_op.source_location();
        error() << "__builtin_shufflevector expects two vectors as argument"
                << eom;
        throw 0;
      }
      else if(i > 1)
      {
        if(!is_signed_or_unsigned_bitvector(arg_i.type()))
        {
          error().source_location = f_op.source_location();
          error() << "__builtin_shufflevector expects integer index" << eom;
          throw 0;
        }

        make_constant(arg_i);

        const auto int_index = numeric_cast<mp_integer>(arg_i);
        CHECK_RETURN(int_index.has_value());

        if(*int_index == -1)
        {
          operands.push_back(from_integer(0, arg_i.type()));
          operands.back().add_source_location() = source_location;
        }
        else
          operands.push_back(arg_i);
      }
    }

    return shuffle_vector_exprt{
      arguments[0], arguments[1], std::move(operands)};
  }
  else
    UNREACHABLE;
}
