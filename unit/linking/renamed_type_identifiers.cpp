/*******************************************************************\

Module: Unit tests for renamed_type_identifiers

Author: Michael Tautschnig

\*******************************************************************/

#include <util/pointer_expr.h>
#include <util/std_expr.h>
#include <util/std_types.h>
#include <util/symbol_table.h>

#include <ansi-c/anonymous_tag.h>
#include <linking/renamed_type_identifiers.h>
#include <testing-utils/use_catch.h>

#include <regex>

static const signedbv_typet int_type{32};
static const signedbv_typet long_type{64};

static pointer_typet pointer_to(const irep_idt &tag)
{
  return pointer_typet{struct_tag_typet{"tag-" + id2string(tag)}, 64};
}

static void add_struct(
  symbol_tablet &symbol_table,
  const irep_idt &tag,
  struct_typet::componentst components)
{
  struct_typet type{std::move(components)};
  type.set_tag(tag);
  if(type.components().empty())
    type.make_incomplete();
  type_symbolt symbol{"tag-" + id2string(tag), type, ID_C};
  symbol.base_name = tag;
  symbol_table.add(symbol);
}

static irep_idt identity(const irep_idt &identifier)
{
  return identifier;
}

static std::unordered_map<irep_idt, irep_idt> rename(
  const symbol_tablet &symbol_table,
  const std::unordered_set<irep_idt> &renamed)
{
  return renamed_type_identifiers(symbol_table, renamed, identity);
}

TEST_CASE(
  "renamed_type_identifiers: identifiers are short and identify definitions",
  "[core][linking][renamed_type_identifiers]")
{
  // struct X { int a; int b; }; struct Y { struct X *x; struct Z *z; };
  // with struct Z complete in one symbol table and incomplete in the other
  symbol_tablet table1, table2;
  for(symbol_tablet *table : {&table1, &table2})
  {
    add_struct(*table, "X", {{"a", int_type}, {"b", int_type}});
    add_struct(*table, "Y", {{"x", pointer_to("X")}, {"z", pointer_to("Z")}});
  }
  add_struct(table1, "Z", {{"z", int_type}});
  add_struct(table2, "Z", {});

  const auto ids1 = rename(table1, {"tag-X", "tag-Y"});
  const auto ids2 = rename(table2, {"tag-X", "tag-Y"});

  const std::regex form{"tag-[XY]\\$[0-9a-f]{16}"};
  REQUIRE(std::regex_match(id2string(ids1.at("tag-X")), form));
  REQUIRE(std::regex_match(id2string(ids1.at("tag-Y")), form));
  REQUIRE(id2string(ids1.at("tag-X")).substr(0, 6) == "tag-X$");

  // Z is not renamed: it is merged with the struct Z linked so far, so that
  // the Y of both tables are the same type after renaming
  REQUIRE(ids1 == ids2);

  SECTION("another definition of X gives other identifiers for X and Y")
  {
    symbol_tablet table3;
    add_struct(table3, "X", {{"a", int_type}, {"c", long_type}});
    add_struct(table3, "Y", {{"x", pointer_to("X")}, {"z", pointer_to("Z")}});
    const auto ids3 = rename(table3, {"tag-X", "tag-Y"});
    REQUIRE(ids3.at("tag-X") != ids1.at("tag-X"));
    REQUIRE(ids3.at("tag-Y") != ids1.at("tag-Y"));
  }

  SECTION("whether a tag that is referred to is renamed matters")
  {
    // Y refers to the X linked so far, not to a renamed one
    const auto ids3 = rename(table1, {"tag-Y"});
    REQUIRE(ids3.at("tag-Y") != ids1.at("tag-Y"));
  }

  SECTION("comments do not matter")
  {
    symbol_tablet table3;
    typet b_type = int_type;
    b_type.set(ID_C_typedef, "int_t");
    b_type.add_source_location().set_line(42);
    add_struct(table3, "X", {{"a", int_type}, {"b", b_type}});
    add_struct(table3, "Y", {{"x", pointer_to("X")}, {"z", pointer_to("Z")}});
    REQUIRE(rename(table3, {"tag-X", "tag-Y"}) == ids1);
  }
}

TEST_CASE(
  "renamed_type_identifiers: recursive types",
  "[core][linking][renamed_type_identifiers]")
{
  // struct A { struct B *b; int v; }; struct B { struct A *a; };
  const auto make = [](symbol_tablet &table, const typet &v_type)
  {
    add_struct(table, "A", {{"b", pointer_to("B")}, {"v", v_type}});
    add_struct(table, "B", {{"a", pointer_to("A")}});
  };

  symbol_tablet table1, table2, table3;
  make(table1, int_type);
  make(table2, int_type);
  make(table3, long_type);

  const auto ids1 = rename(table1, {"tag-A", "tag-B"});
  REQUIRE(rename(table2, {"tag-A", "tag-B"}) == ids1);

  const auto ids3 = rename(table3, {"tag-A", "tag-B"});
  REQUIRE(ids3.at("tag-A") != ids1.at("tag-A"));
  REQUIRE(ids3.at("tag-B") != ids1.at("tag-B"));
}

TEST_CASE(
  "renamed_type_identifiers: base identifiers",
  "[core][linking][renamed_type_identifiers]")
{
  symbol_tablet table;
  add_struct(table, "X", {{"a", int_type}});

  // a suffix added by an earlier link is replaced
  struct_typet x_type = to_struct_type(table.lookup_ref("tag-X").type);
  table.add(type_symbolt{"tag-X$0123456789abcdef", x_type, ID_C});

  // all anonymous tags have the same base identifier
  struct_typet anonymous_type{{{"a", int_type}}};
  const irep_idt anonymous = anonymous_tag_name("ST[S32'a']").identifier;
  table.add(type_symbolt{anonymous, anonymous_type, ID_C});

  const auto ids =
    rename(table, {"tag-X", "tag-X$0123456789abcdef", anonymous});
  REQUIRE(ids.at("tag-X$0123456789abcdef") == ids.at("tag-X"));

  const std::regex anonymous_form{"tag-#anon#\\$[0-9a-f]{16}"};
  REQUIRE(std::regex_match(id2string(ids.at(anonymous)), anonymous_form));
}

TEST_CASE(
  "renamed_type_identifiers: identifiers after linking",
  "[core][linking][renamed_type_identifiers]")
{
  // struct X { int a[n]; } where n is a symbol, renamed to n$link1 or not
  symbol_tablet table;
  const array_typet array_type{
    int_type, symbol_exprt{"n", unsignedbv_typet{64}}};
  add_struct(table, "X", {{"a", array_type}});

  const auto ids1 = rename(table, {"tag-X"});
  const auto ids2 = renamed_type_identifiers(
    table,
    {"tag-X"},
    [](const irep_idt &identifier)
    { return identifier == "n" ? irep_idt{"n$link1"} : identifier; });
  REQUIRE(ids1.at("tag-X") != ids2.at("tag-X"));
}
