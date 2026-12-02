/*******************************************************************\

Module: Unit test for allocate_objectst

Author: Diffblue Ltd

\*******************************************************************/

#include <util/c_types.h>
#include <util/symbol_table.h>

#include <ansi-c/allocate_objects.h>
#include <testing-utils/use_catch.h>

TEST_CASE(
  "Tests the absence of a bug that crashed allocate_objects",
  "[core][goto-programs][allocate_objects]")
{
  symbol_tablet symtab{};
  // Because __a_temp will return a const reference to temporary
  // irep_idt, and we stored the reference instead of copying the
  // value ...
  allocate_objectst allocate_object{
    ID_C, source_locationt{}, "__a_temp", symtab};
  // This crashed because it tried to access the invalid reference
  // to the name_prefix irep_idt
  allocate_object.allocate_automatic_local_object(size_type());
}

TEST_CASE(
  "allocate_object returns the object at its allocated type",
  "[core][goto-programs][allocate_objects]")
{
  symbol_tablet symtab{};
  allocate_objectst allocate_objects{
    ID_C, source_locationt{}, "__a_temp", symtab};
  code_blockt assignments;

  GIVEN("A void * target and a char object")
  {
    const symbol_exprt target{"target", pointer_type(void_type())};
    const auto lifetime =
      GENERATE(lifetimet::AUTOMATIC_LOCAL, lifetimet::STATIC_GLOBAL);

    const exprt object = allocate_objects.allocate_object(
      assignments, target, char_type(), lifetime);

    THEN("The object has type char, not void")
    {
      REQUIRE(object.id() == ID_symbol);
      REQUIRE(object.type() == char_type());
    }
  }

  GIVEN("A pointer to int target and an int object")
  {
    const symbol_exprt target{"target", pointer_type(signed_int_type())};

    const exprt object = allocate_objects.allocate_object(
      assignments, target, signed_int_type(), lifetimet::AUTOMATIC_LOCAL);

    THEN("The object is the new symbol")
    {
      REQUIRE(object.id() == ID_symbol);
      REQUIRE(object.type() == signed_int_type());
    }
  }
}
