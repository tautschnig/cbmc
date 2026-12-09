/*******************************************************************\

Module: Unit tests for shared libraries recorded in goto binaries

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Unit tests for shared libraries recorded in goto binaries

#include <util/symbol_table.h>

#include <goto-programs/shared_library_references.h>

#include <testing-utils/use_catch.h>

#include <filesystem>

TEST_CASE(
  "shared library references are recorded in the symbol table",
  "[core][goto-programs][shared_libraries]")
{
  symbol_tablet symbol_table;
  REQUIRE(get_shared_library_references(symbol_table).empty());

  set_shared_library_references(
    symbol_table,
    {{"../lib/liba.so", "/build/lib/liba.so"},
     {"libb.so.1", "/build/bin/libb.so.1"},
     {"liba.so", "/build/lib/liba.so"}});

  REQUIRE(symbol_table.has_symbol(SHARED_LIBRARIES_SYMBOL));
  const shared_library_referencest references =
    get_shared_library_references(symbol_table);

  // the third reference has the same absolute path as the first one
  REQUIRE(references.size() == 2);
  REQUIRE(references[0].relative_path == "../lib/liba.so");
  REQUIRE(references[0].absolute_path == "/build/lib/liba.so");
  REQUIRE(references[1].relative_path == "libb.so.1");
  REQUIRE(references[1].absolute_path == "/build/bin/libb.so.1");

  // without absolute paths, references with the same relative path name the
  // same library
  set_shared_library_references(
    symbol_table,
    {{"../lib/liba.so", ""}, {"libb.so.1", ""}, {"../lib/liba.so", ""}});
  const shared_library_referencest relative_references =
    get_shared_library_references(symbol_table);
  REQUIRE(relative_references.size() == 2);
  REQUIRE(relative_references[0].relative_path == "../lib/liba.so");
  REQUIRE(relative_references[0].absolute_path.empty());
  REQUIRE(relative_references[1].relative_path == "libb.so.1");
  REQUIRE(relative_references[1].absolute_path.empty());

  set_shared_library_references(symbol_table, {});
  REQUIRE(!symbol_table.has_symbol(SHARED_LIBRARIES_SYMBOL));
}

TEST_CASE(
  "shared library references are relative to the goto binary",
  "[core][goto-programs][shared_libraries]")
{
  const std::filesystem::path base =
    std::filesystem::weakly_canonical(std::filesystem::current_path()) /
    "shared-libraries-test-tree";
  const std::string library = (base / "lib" / "libc.so.1").string();
  const std::string goto_binary = (base / "bin" / "main").string();

  // the absolute path names a directory of the build, and is not recorded
  shared_library_referencet reference =
    make_shared_library_reference(library, goto_binary);
  REQUIRE(reference.relative_path == "../lib/libc.so.1");
  REQUIRE(reference.absolute_path.empty());

  shared_library_referencest references{reference};
  rebase_shared_library_references(
    references, goto_binary, (base / "main").string());
  REQUIRE(references[0].relative_path == "lib/libc.so.1");
  REQUIRE(references[0].absolute_path.empty());
}

TEST_CASE(
  "shared library references in a symbol table can be rebased",
  "[core][goto-programs][shared_libraries]")
{
  const std::filesystem::path base =
    std::filesystem::weakly_canonical(std::filesystem::current_path()) /
    "shared-libraries-test-tree";
  const std::string library = (base / "lib" / "libc.so.1").string();
  const std::string goto_binary = (base / "bin" / "main").string();

  symbol_tablet symbol_table;
  // nothing recorded: nothing to rebase, and no record is created
  rebase_shared_library_references(
    symbol_table, goto_binary, (base / "out" / "main").string());
  REQUIRE(!symbol_table.has_symbol(SHARED_LIBRARIES_SYMBOL));

  set_shared_library_references(
    symbol_table, {make_shared_library_reference(library, goto_binary)});
  rebase_shared_library_references(
    symbol_table, goto_binary, (base / "out" / "sub" / "main").string());

  const shared_library_referencest references =
    get_shared_library_references(symbol_table);
  REQUIRE(references.size() == 1);
  REQUIRE(references[0].relative_path == "../../lib/libc.so.1");
  REQUIRE(references[0].absolute_path.empty());
}
