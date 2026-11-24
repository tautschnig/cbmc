/*******************************************************************\

Module: Unit tests of src/goto-cc/linker_script_inputs.cpp

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Unit tests of src/goto-cc/linker_script_inputs.cpp

#include <goto-cc/linker_script_inputs.h>
#include <testing-utils/use_catch.h>

#include <sstream>

static std::optional<std::vector<linker_script_inputt>>
parse(const std::string &text)
{
  std::istringstream in{text};
  return parse_linker_script_inputs(in);
}

TEST_CASE(
  "Input files of glibc's libc.so linker script",
  "[core][goto-cc][linker_script_inputs]")
{
  const auto inputs = parse(
    "/* GNU ld script\n"
    "   Use the shared library, but some functions are only in\n"
    "   the static library, so try that secondarily.  */\n"
    "OUTPUT_FORMAT(elf64-littleaarch64)\n"
    "GROUP ( /lib/libc.so.6 /usr/lib/libc_nonshared.a "
    " AS_NEEDED ( /lib/ld-linux-aarch64.so.1 ) )\n");
  REQUIRE(inputs.has_value());
  REQUIRE(inputs->size() == 3);

  CHECK((*inputs)[0].name == "/lib/libc.so.6");
  CHECK((*inputs)[0].in_group);
  CHECK_FALSE((*inputs)[0].as_needed);
  CHECK_FALSE((*inputs)[0].is_library);

  CHECK((*inputs)[1].name == "/usr/lib/libc_nonshared.a");
  CHECK((*inputs)[1].in_group);
  CHECK_FALSE((*inputs)[1].as_needed);

  CHECK((*inputs)[2].name == "/lib/ld-linux-aarch64.so.1");
  CHECK((*inputs)[2].in_group);
  CHECK((*inputs)[2].as_needed);
}

TEST_CASE(
  "INPUT with separating commas, libraries and quoted names",
  "[core][goto-cc][linker_script_inputs]")
{
  const auto inputs =
    parse("INPUT(libncurses.so.6,-ltinfo)\nINPUT(\"-lfile\" b.o)");
  REQUIRE(inputs.has_value());
  REQUIRE(inputs->size() == 4);

  CHECK((*inputs)[0].name == "libncurses.so.6");
  CHECK_FALSE((*inputs)[0].is_library);
  CHECK_FALSE((*inputs)[0].in_group);

  CHECK((*inputs)[1].name == "tinfo");
  CHECK((*inputs)[1].is_library);

  // a quoted name is a file name
  CHECK((*inputs)[2].name == "-lfile");
  CHECK_FALSE((*inputs)[2].is_library);

  CHECK((*inputs)[3].name == "b.o");
}

TEST_CASE("Other commands are skipped", "[core][goto-cc][linker_script_inputs]")
{
  const auto inputs = parse(
    "ENTRY(_start)\n"
    "SECTIONS { .text : { *(.text) } }\n"
    "PROVIDE(sym = 0x10);\n"
    "INPUT(a.o)");
  REQUIRE(inputs.has_value());
  REQUIRE(inputs->size() == 1);
  CHECK((*inputs)[0].name == "a.o");
}

TEST_CASE(
  "Files that are not linker scripts naming input files",
  "[core][goto-cc][linker_script_inputs]")
{
  // no INPUT or GROUP command
  CHECK_FALSE(parse("OUTPUT_FORMAT(elf64-littleaarch64)\n").has_value());
  CHECK_FALSE(parse("int main(void) { return 0; }\n").has_value());
  CHECK_FALSE(parse("").has_value());
  // binary data
  const std::string elf_header{
    "\x7f"
    "ELF\x02\x01\x01\0INPUT(a)",
    16};
  CHECK_FALSE(parse(elf_header).has_value());
  // malformed
  CHECK_FALSE(parse("INPUT(a.o").has_value());
  CHECK_FALSE(parse("/* INPUT(a.o)").has_value());
  CHECK_FALSE(parse("INPUT a.o").has_value());
  CHECK_FALSE(parse("GROUP(a.a AS_NEEDED b.so)").has_value());
  CHECK_FALSE(parse("INPUT(\"a.o)").has_value());
}
