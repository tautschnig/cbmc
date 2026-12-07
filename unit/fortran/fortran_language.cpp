/*******************************************************************\

Module: Unit tests of the Fortran languaget

Author: Kiro

\*******************************************************************/

/// \file
/// Unit tests of fortran_languaget: the modules a file provides and the
/// modules each of them depends on.

#include <util/message.h>

#include <fortran/fortran_language.h>
#include <testing-utils/use_catch.h>

#include <set>
#include <sstream>
#include <string>

TEST_CASE("Fortran modules and their dependencies", "[fortran]")
{
  std::istringstream source{
    "module a\n"
    "  use, intrinsic :: iso_fortran_env\n"
    "  use iso_c_binding\n"
    "end module a\n"
    "module b\n"
    "  use a\n"
    "  use, non_intrinsic :: ieee_arithmetic\n"
    "  use omp_lib\n"
    "contains\n"
    "  subroutine s\n"
    "    use c\n"
    "  end subroutine s\n"
    "end module b\n"
    "submodule (a) sa\n"
    "end submodule sa\n"
    "submodule (a:sa) sb\n"
    "  use d\n"
    "end submodule sb\n"
    "program main\n"
    "  use b\n"
    "  interface\n"
    "    subroutine f(x)\n"
    "      use e\n"
    "      real :: x\n"
    "    end subroutine f\n"
    "  end interface\n"
    "end program main\n"
    "subroutine g\n"
    "  block\n"
    "    use h\n"
    "  end block\n"
    "end subroutine g\n"};
  null_message_handlert message_handler;
  fortran_languaget language;
  REQUIRE_FALSE(language.parse(source, "dir/prog.f90", message_handler));

  std::set<std::string> provided;
  language.modules_provided(provided);
  REQUIRE(
    provided ==
    std::set<std::string>{"a.mod", "b.mod", "a@sa.smod", "a@sb.smod", "prog"});

  const auto dependencies = [&](const std::string &module)
  {
    std::set<std::string> result;
    language.dependencies(module, result);
    return result;
  };
  // the intrinsic modules of the standard are not files
  REQUIRE(dependencies("a.mod").empty());
  REQUIRE(
    dependencies("b.mod") ==
    std::set<std::string>{
      "a.mod", "ieee_arithmetic.mod", "omp_lib.mod", "c.mod"});
  REQUIRE(dependencies("a@sa.smod") == std::set<std::string>{"a.mod"});
  REQUIRE(
    dependencies("a@sb.smod") == std::set<std::string>{"a@sa.smod", "d.mod"});
  // the main program and the external subroutine, with an interface body
  // and a BLOCK construct
  REQUIRE(
    dependencies("prog") == std::set<std::string>{"b.mod", "e.mod", "h.mod"});
}
