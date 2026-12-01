/*******************************************************************\

Module: Unit tests for link_goto_model

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Unit tests for link_goto_model

#include <util/arith_tools.h>
#include <util/c_types.h>
#include <util/symbol.h>

#include <goto-programs/goto_model.h>
#include <goto-programs/link_goto_model.h>

#include <ansi-c/ansi_c_language.h>
#include <langapi/mode.h>
#include <testing-utils/message.h>
#include <testing-utils/use_catch.h>

/// Add a function \p name with a body that only ends the function to
/// \p model.
/// \param model: the goto model to add the function to
/// \param name: the name of the function
/// \param is_weak: whether the function is a weak definition
static void
add_function(goto_modelt &model, const irep_idt &name, const bool is_weak)
{
  symbolt function{name, code_typet{{}, empty_typet{}}, ID_C};
  function.base_name = name;
  function.pretty_name = name;
  function.is_weak = is_weak;
  function.set_compiled();
  model.symbol_table.add(function);

  model.goto_functions.function_map[name].body.add(
    goto_programt::make_end_function());
}

TEST_CASE(
  "link_goto_model drops the functions that an object overrides",
  "[core][goto-programs][link_goto_model]")
{
  // the linking diagnostics print the types of C symbols
  if(get_language_from_mode(ID_C) == nullptr)
    register_language(new_ansi_c_language);

  // a goto binary with a weak definition of foo and a definition of bar
  goto_modelt functions;
  add_function(functions, "foo", true);
  add_function(functions, "bar", false);

  // a goto binary that defines an object foo
  goto_modelt objects;
  symbolt object{"foo", signed_int_type(), ID_C};
  object.base_name = "foo";
  object.pretty_name = "foo";
  object.value = from_integer(42, signed_int_type());
  object.is_static_lifetime = true;
  object.is_lvalue = true;
  object.is_state_var = true;
  objects.symbol_table.add(object);

  // link them one at a time, as read_objects_and_link does
  goto_modelt dest;
  REQUIRE(link_goto_model(dest, std::move(functions), null_message_handler)
            .has_value());
  REQUIRE(dest.goto_functions.function_map.count("foo") == 1);
  REQUIRE(link_goto_model(dest, std::move(objects), null_message_handler)
            .has_value());

  // The object overrides the weak function foo: the symbol foo is the
  // object, and the goto function foo is gone. bar is kept.
  REQUIRE(dest.symbol_table.lookup_ref("foo").type == signed_int_type());
  REQUIRE(dest.goto_functions.function_map.count("foo") == 0);
  REQUIRE(dest.goto_functions.function_map.count("bar") == 1);
}
