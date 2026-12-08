/*******************************************************************\

Module: GOTO Program Utilities

Author: Diffblue Ltd.

\*******************************************************************/

#include "resolve_inherited_component.h"

#include <util/range.h>
#include <util/std_types.h>
#include <util/symbol_table_base.h>

#include <algorithm>
#include <iterator>
#include <vector>

/// See the operator() method comment
/// \param symbol_table: The symbol table to resolve the component against
resolve_inherited_componentt::resolve_inherited_componentt(
  const symbol_table_baset &symbol_table)
  : symbol_table(symbol_table)
{
}

/// Given a class and a component, identify the concrete field or method it is
/// resolved to. For example, a reference Child.abc refers to Child's method or
/// field if it exists, or else Parent.abc, and so on regarding Parent's
/// ancestors. If none are found, an empty string will be returned.
/// \param class_id: The name of the class the function is being called on
/// \param component_name: The base name of the component (i.e. without the
///   class specifier)
/// \param include_interfaces: If true, consider inheritance from interfaces
///   (parent types other than the first listed)
/// \param user_filter: Predicate that should return true for symbols that can
///   be returned. Those for which it returns false will be ignored.
/// \return The concrete component that has been resolved
std::optional<resolve_inherited_componentt::inherited_componentt>
resolve_inherited_componentt::operator()(
  const irep_idt &class_id,
  const irep_idt &component_name,
  bool include_interfaces,
  const std::function<bool(const symbolt &)> user_filter)
{
  PRECONDITION(!class_id.empty());
  PRECONDITION(!component_name.empty());

  std::vector<irep_idt> classes_to_visit;
  classes_to_visit.push_back(class_id);
  while(!classes_to_visit.empty())
  {
    irep_idt current_class = classes_to_visit.back();
    classes_to_visit.pop_back();

    const irep_idt &full_component_identifier=
      build_full_component_identifier(current_class, component_name);

    const symbolt *symbol = symbol_table.lookup(full_component_identifier);
    if(symbol && user_filter(*symbol))
    {
      return inherited_componentt(current_class, component_name);
    }

    const auto current_class_symbol_it =
      symbol_table.symbols.find(current_class);

    if(current_class_symbol_it != symbol_table.symbols.end())
    {
      const auto parents =
        make_range(to_struct_type(current_class_symbol_it->second.type).bases())
          .map([](const struct_typet::baset &base) {
            return base.type().get_identifier();
          });

      if(include_interfaces)
      {
        classes_to_visit.insert(
          classes_to_visit.end(), parents.begin(), parents.end());
      }
      else
      {
        if(!parents.empty())
          classes_to_visit.push_back(*parents.begin());
      }
    }
  }

  return {};
}

/// Build a component name as found in a GOTO symbol table equivalent to the
/// name of a concrete component component_name on class class_name
/// \param component_name: The name of the component
/// \param class_name: The class the implementation would be found on.
/// \return A name for looking up in the symbol table for classes `class_name`'s
///   component `component_name`
irep_idt resolve_inherited_componentt::build_full_component_identifier(
  const irep_idt &class_name, const irep_idt &component_name)
{
  // Verify the parameters are called in the correct order.
  PRECONDITION(id2string(class_name).find("::")!=std::string::npos);
  PRECONDITION(id2string(component_name).find("::")==std::string::npos);
  return id2string(class_name)+'.'+id2string(component_name);
}

/// Get the full name of this function
/// \return The symbol name for this function call
irep_idt resolve_inherited_componentt::inherited_componentt::
  get_full_component_identifier() const
{
  return resolve_inherited_componentt::build_full_component_identifier(
    class_identifier, component_identifier);
}

/// Find the method that \p call_basename resolves to in class \p classname,
/// considering only methods for which \p can_be_selected returns true. See
/// \ref get_inherited_method_implementation for the order of the search.
static std::optional<resolve_inherited_componentt::inherited_componentt>
get_method_implementation(
  const irep_idt &call_basename,
  const irep_idt &classname,
  const symbol_table_baset &symbol_table,
  const std::function<bool(const symbolt &)> &can_be_selected)
{
  resolve_inherited_componentt call_resolver{symbol_table};
  auto exclude_abstract_methods = [&](const symbolt &symbol)
  { return !symbol.type.get_bool(ID_C_abstract) && can_be_selected(symbol); };

  auto resolved_call =
    call_resolver(classname, call_basename, false, exclude_abstract_methods);
  if(!resolved_call)
  {
    // Check for a default implementation:
    resolved_call =
      call_resolver(classname, call_basename, true, exclude_abstract_methods);
  }
  if(!resolved_call)
  {
    // Finally accept any abstract definition, which will likely get stubbed:
    resolved_call =
      call_resolver(classname, call_basename, true, can_be_selected);
  }
  return resolved_call;
}

/// Given a class and a component, identify the concrete method it is
/// resolved to. For example, a reference Child.abc refers to Child's method or
/// field if it exists, or else Parent.abc, and so on regarding Parent's
/// ancestors. If none are found, an empty string will be returned.
/// This looks first for non-abstract methods inherited from the first base
/// (i.e., for Java the superclass), then for non-abstract methods inherited
/// otherwise (for Java, interface default methods), then for any abstract
/// declaration.
/// \param classname: The name of the class the function is being called on
/// \param call_basename: The base name of the component (i.e. without the
///   class specifier)
/// \param symbol_table: Global symbol table
/// \return The concrete component that has been resolved
std::optional<resolve_inherited_componentt::inherited_componentt>
get_inherited_method_implementation(
  const irep_idt &call_basename,
  const irep_idt &classname,
  const symbol_table_baset &symbol_table)
{
  return get_method_implementation(
    call_basename,
    classname,
    symbol_table,
    [](const symbolt &) { return true; });
}

/// The package of a Java class: its identifier up to the last dot, or the
/// empty string for a class in the unnamed package. JBMC has no class
/// loaders, so this stands for the run-time package of JVMS 5.3.
static std::string java_package(const irep_idt &class_id)
{
  const std::string &name = id2string(class_id);
  const std::size_t last_dot = name.rfind('.');
  return last_dot == std::string::npos ? std::string{}
                                       : name.substr(0, last_dot);
}

/// The access flag of a Java method as its class file declares it.
/// \param method: symbol of the method
/// \param class_id: the class that declares \p method
/// \param symbol_table: Global symbol table
/// \return ID_public, ID_protected, ID_private or ID_default, or the empty
///   string when the access is not known. The Java front end marks the stubs
///   it creates for methods that are missing from the class path private
///   (create_method_stub_symbol), so a private method is only reported as such
///   when its class lists it.
static irep_idt java_method_access(
  const symbolt &method,
  const irep_idt &class_id,
  const symbol_table_baset &symbol_table)
{
  const irep_idt &access = method.type.get(ID_access);
  if(access != ID_private)
    return access;

  const symbolt *class_symbol = symbol_table.lookup(class_id);
  if(class_symbol && can_cast_type<class_typet>(class_symbol->type))
  {
    for(const auto &declared : to_class_type(class_symbol->type).methods())
    {
      if(declared.get_name() == method.name)
        return ID_private;
    }
  }
  return irep_idt{};
}

/// Whether a Java method with access \p access declared in class \p class_id
/// can override a method with access \p overridden_access declared in class
/// \p overridden_class by the rules of JVMS 5.4.5 other than transitive
/// overriding (part (b) of the rule for methods with default access).
/// Methods whose access is not known are taken to be public.
static bool java_can_override_directly(
  const irep_idt &access,
  const irep_idt &class_id,
  const irep_idt &overridden_access,
  const irep_idt &overridden_class)
{
  if(access == ID_private || overridden_access == ID_private)
    return false;
  if(overridden_access == ID_default)
    return java_package(class_id) == java_package(overridden_class);
  return true;
}

/// The direct superclass of \p class_id, or the empty string if it has none or
/// is not in the symbol table.
static irep_idt direct_superclass(
  const irep_idt &class_id,
  const symbol_table_baset &symbol_table)
{
  const symbolt *class_symbol = symbol_table.lookup(class_id);
  if(!class_symbol || !can_cast_type<struct_typet>(class_symbol->type))
    return irep_idt{};
  const auto &bases = to_struct_type(class_symbol->type).bases();
  return bases.empty() ? irep_idt{} : bases.front().type().get_identifier();
}

/// Whether the Java instance method \p method declared in class \p class_id
/// can override the method \p overridden declared in class
/// \p overridden_class (JVMS 5.4.5), including transitive overriding through
/// methods of the same name and descriptor declared in the classes between
/// them.
static bool java_can_override(
  const symbolt &method,
  const irep_idt &class_id,
  const symbolt &overridden,
  const irep_idt &overridden_class,
  const irep_idt &component_name,
  const symbol_table_baset &symbol_table)
{
  const irep_idt access = java_method_access(method, class_id, symbol_table);
  const irep_idt overridden_access =
    java_method_access(overridden, overridden_class, symbol_table);
  if(java_can_override_directly(
       access, class_id, overridden_access, overridden_class))
  {
    return true;
  }
  // Only a method with default access can be overridden transitively.
  if(overridden_access != ID_default)
    return false;

  // Instance methods of the same name and descriptor declared in the classes
  // strictly between class_id and overridden_class, as {access, class} pairs,
  // from the most derived class upwards.
  std::vector<std::pair<irep_idt, irep_idt>> between;
  for(irep_idt current = direct_superclass(class_id, symbol_table);
      current != overridden_class;
      current = direct_superclass(current, symbol_table))
  {
    // overridden_class is not a superclass of class_id
    if(current.empty())
      return false;

    const symbolt *declaration = symbol_table.lookup(
      resolve_inherited_componentt::build_full_component_identifier(
        current, component_name));
    if(declaration && !declaration->type.get_bool(ID_is_static))
    {
      between.emplace_back(
        java_method_access(*declaration, current, symbol_table), current);
    }
  }

  // The declarations that can override `overridden`, starting with itself:
  // a declaration can if it can directly override one that is above it.
  std::vector<std::pair<irep_idt, irep_idt>> overriders{
    {overridden_access, overridden_class}};
  for(auto it = between.rbegin(); it != between.rend(); ++it)
  {
    const auto &candidate = *it;
    if(std::any_of(
         overriders.begin(),
         overriders.end(),
         [&candidate](const std::pair<irep_idt, irep_idt> &above)
         {
           return java_can_override_directly(
             candidate.first, candidate.second, above.first, above.second);
         }))
    {
      overriders.push_back(candidate);
    }
  }

  return std::any_of(
    std::next(overriders.begin()),
    overriders.end(),
    [&](const std::pair<irep_idt, irep_idt> &above)
    {
      return java_can_override_directly(
        access, class_id, above.first, above.second);
    });
}

/// Whether a virtual call whose resolved method is \p resolved_method can
/// select \p method, declared in class \p class_id, for objects of that class
/// (JVMS 5.4.6). For Java this is the case only for the resolved method itself
/// and for instance methods that are not private and can override the
/// resolved method (JVMS 5.4.5): a method with default (package) access is
/// overridden only by methods declared in the same package, or transitively
/// through a method that overrides it. Methods of other languages are always
/// taken to override the resolved method.
/// \param method: symbol of the candidate method
/// \param class_id: the class that declares \p method
/// \param component_name: the method's name and descriptor, without the class
/// \param resolved_method: the method that the call resolves to in the class
///   it names, as found by \ref get_inherited_method_implementation, if any
/// \param symbol_table: Global symbol table
/// \return True if \p method may be the target of the call
bool can_select_method(
  const symbolt &method,
  const irep_idt &class_id,
  const irep_idt &component_name,
  const std::optional<resolve_inherited_componentt::inherited_componentt>
    &resolved_method,
  const symbol_table_baset &symbol_table)
{
  const symbolt *resolved_symbol =
    resolved_method.has_value()
      ? symbol_table.lookup(resolved_method->get_full_component_identifier())
      : nullptr;

  if(resolved_symbol && resolved_symbol->name == method.name)
    return true;

  // Other languages do not set the attributes checked below.
  if(method.mode != ID_java)
    return true;

  // JVMS 5.4.6: only an instance method is selected, and a private method
  // only if it is the resolved method.
  if(
    method.type.get_bool(ID_is_static) ||
    java_method_access(method, class_id, symbol_table) == ID_private)
  {
    return false;
  }

  if(!resolved_symbol || resolved_symbol->mode != ID_java)
    return true;

  return java_can_override(
    method,
    class_id,
    *resolved_symbol,
    resolved_method->get_class_identifier(),
    component_name,
    symbol_table);
}

/// Find the method that a virtual call whose resolved method is
/// \p resolved_method selects for objects of class \p classname: as
/// \ref get_inherited_method_implementation, but skipping methods for which
/// \ref can_select_method is false, such as static methods and methods that
/// do not override \p resolved_method because of their packages.
/// \param call_basename: The base name of the component (i.e. without the
///   class specifier)
/// \param classname: The class of the object the method is called on
/// \param resolved_method: the method that the call resolves to in the class
///   it names, if any
/// \param symbol_table: Global symbol table
/// \return The selected component, if any
std::optional<resolve_inherited_componentt::inherited_componentt>
get_selected_method_implementation(
  const irep_idt &call_basename,
  const irep_idt &classname,
  const std::optional<resolve_inherited_componentt::inherited_componentt>
    &resolved_method,
  const symbol_table_baset &symbol_table)
{
  const std::size_t suffix_length = id2string(call_basename).size() + 1;
  return get_method_implementation(
    call_basename,
    classname,
    symbol_table,
    [&](const symbolt &symbol)
    {
      // The resolver looks up <class>.<call_basename>.
      const std::string &name = id2string(symbol.name);
      const irep_idt class_id = name.substr(0, name.size() - suffix_length);
      return can_select_method(
        symbol, class_id, call_basename, resolved_method, symbol_table);
    });
}
