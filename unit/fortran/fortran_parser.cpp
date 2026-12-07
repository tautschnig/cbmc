/*******************************************************************\

Module: Unit tests for the Fortran source-form processing and parser

Author: Kiro

\*******************************************************************/

#include <fortran/fortran_parser.h>
#include <fortran/fortran_source.h>
#include <testing-utils/use_catch.h>

#include <filesystem>
#include <sstream>
#include <string>

static std::string reprint(const std::string &source, fortran_source_formt form)
{
  const auto prescanned = fortran_prescan(source, "test.f", form);
  const auto file = fortran_parse(prescanned);
  std::ostringstream out;
  print_fortran(out, file);
  return out.str();
}

static std::string fixed(const std::string &source)
{
  return reprint(source, fortran_source_formt::FIXED);
}

static std::string free_form(const std::string &source)
{
  return reprint(source, fortran_source_formt::FREE);
}

TEST_CASE("Fortran fixed source form", "[fortran]")
{
  SECTION("columns, comments and continuation (F2023 6.3.3)")
  {
    REQUIRE(
      fixed(
        "C comment\n"
        "* comment\n"
        "      X = 1 +\n"
        "     1    2" +
        std::string(61, ' ') +
        "SEQUENCE\n"
        "  100 CONTINUE\n"
        "      END\n") ==
      "x = 1 + 2\n"
      "100 continue\n"
      "end\n");
  }

  SECTION("blanks are insignificant (F2023 6.3.3.1p2)")
  {
    REQUIRE(
      fixed("      DO 10 I = 1.10\n"
            "      D O 1 0 I = 1 , 1 0\n"
            "   10 CONTINUE\n"
            "      END\n") ==
      "do10i = 1.10\n"
      "do 10 i = 1, 10\n"
      "10   continue\n"
      "end\n");
  }

  SECTION("keywords run into names")
  {
    REQUIRE(
      fixed("      REAL FUNCTION F(X)\n"
            "      INTEGERI,J\n"
            "      IF(X.GT.1.E5)GOTO10\n"
            "      F = X\n"
            "   10 RETURN\n"
            "      END\n") ==
      "real function f(x)\n"
      "integer :: i, j\n"
      "if (x > 1.e5) go to 10\n"
      "f = x\n"
      "10 return\n"
      "end\n");
  }

  SECTION("character literals continued to column 72")
  {
    REQUIRE(
      fixed("      C = 'AB\n"
            "     1CD'\n"
            "      END\n") == "c = 'AB" + std::string(59, ' ') +
                                "CD'\n"
                                "end\n");
  }

  SECTION("Hollerith constants (FORTRAN 66)")
  {
    REQUIRE(
      fixed("      CHARACTER*2 H\n"
            "      DATA C/N*2H  /\n"
            "      CALL XERROR(6HA B C ,6)\n"
            "      END\n") ==
      "character*2 :: h\n"
      "data c /n*2h  /\n"
      "call xerror(6hA B C , 6)\n"
      "end\n");
  }
}

TEST_CASE("Fortran free source form", "[fortran]")
{
  SECTION("continuation, comments, labels and semicolons (F2023 6.3.2)")
  {
    REQUIRE(
      free_form("program p ! comment\n"
                "  x = 1 + &\n"
                "      & 2; y = 3\n"
                "  s = 'a&\n"
                "  &b'\n"
                "10 end program p\n") ==
      "program p\n"
      "x = 1 + 2\n"
      "y = 3\n"
      "s = 'ab'\n"
      "10 end program p\n");
  }

  SECTION("blanks separate keywords and names")
  {
    REQUIRE(
      free_form("integerx = 1\n"
                "endif = 2\n"
                "if (endif == 2) then\n"
                "end if\n"
                "end\n") ==
      "integerx = 1\n"
      "endif = 2\n"
      "if (endif == 2) then\n"
      "end if\n"
      "end\n");
  }
}

TEST_CASE("Fortran expressions", "[fortran]")
{
  // F2023 10.1.2: ** is right-associative and binds tighter than a sign;
  // the other binary operators associate to the left
  REQUIRE(
    free_form("x = -a**2 + b - c - (d - e)\n"
              "y = a**b**c / d / e\n"
              "l = .not. a .and. b .or. c .eqv. d\n"
              "z = a // b // c\n"
              "end\n") ==
    "x = -a**2 + b - c - (d - e)\n"
    "y = a**b**c / d / e\n"
    "l = .not. a .and. b .or. c .eqv. d\n"
    "z = a // b // c\n"
    "end\n");

  // the signed mult-operand extension, as in Flang
  REQUIRE(
    free_form("x = a * -b**2 + c ** -d * e\n"
              "end\n") ==
    "x = a * -b**2 + c**-d * e\n"
    "end\n");

  SECTION("1.eq.2 is an integer and an operator")
  {
    REQUIRE(
      fixed("      L = 1.EQ.2 .AND. 1.E2.GT.X\n"
            "      END\n") ==
      "l = 1 == 2 .and. 1.e2 > x\n"
      "end\n");
  }
}

TEST_CASE("Fortran constructs", "[fortran]")
{
  SECTION("nesting is shown by indentation")
  {
    REQUIRE(
      fixed("      DO 10 I = 1, N\n"
            "      DO 10 J = 1, N\n"
            "      IF (I .EQ. J) THEN\n"
            "        A(I, J) = 1\n"
            "      ELSE\n"
            "        A(I, J) = 0\n"
            "      END IF\n"
            "   10 CONTINUE\n"
            "      END\n") ==
      "do 10 i = 1, n\n"
      "  do 10 j = 1, n\n"
      "    if (i == j) then\n"
      "      a(i, j) = 1\n"
      "    else\n"
      "      a(i, j) = 0\n"
      "    end if\n"
      "10     continue\n"
      "end\n");
  }

  SECTION("construct names and nesting are checked (R1134, R1119)")
  {
    REQUIRE_THROWS_AS(
      free_form("a: if (x) then\nend if b\nend\n"), fortran_syntax_errort);
    REQUIRE_THROWS_AS(
      free_form("do i = 1, 2\nif (x) then\nend do\nend if\nend\n"),
      fortran_syntax_errort);
    REQUIRE_THROWS_AS(
      free_form("do 10 i = 1, 2\nend do\nend\n"), fortran_syntax_errort);
    REQUIRE_THROWS_AS(
      free_form("select case (i)\nx = 1\ncase (1)\nend select\nend\n"),
      fortran_syntax_errort);
    REQUIRE_THROWS_AS(
      free_form("if (x) then\nelse\nelse\nend if\nend\n"),
      fortran_syntax_errort);
    REQUIRE_THROWS_AS(free_form("do i = 1, 2\nend\n"), fortran_syntax_errort);
  }
}

TEST_CASE("Fortran format specifications", "[fortran]")
{
  // F2023 13.3, with Flang's extensions
  REQUIRE(
    fixed("  100 FORMAT(1X,I5,2(F8.3,1PE15.8),A,'X''Y',3HABC,T10,TL2,/,:,$)\n"
          "      END\n") ==
    "100 format(1x,i5,2(f8.3,1pe15.8),a,'X''Y',3hABC,t10,tl2,/,:,$)\n"
    "end\n");
  REQUIRE_THROWS_AS(
    fixed("   10 FORMAT(I5,)\n      END\n"), fortran_syntax_errort);
  REQUIRE_THROWS_AS(
    fixed("   10 FORMAT(F8)\n      END\n"), fortran_syntax_errort);
  REQUIRE_THROWS_AS(
    fixed("   10 FORMAT(Q5)\n      END\n"), fortran_syntax_errort);
}

TEST_CASE("Fortran coarrays", "[fortran]")
{
  REQUIRE(
    free_form("integer, allocatable :: a(:)[:], b[:, :]\n"
              "real :: c[*]\n"
              "allocate(a(10)[*], b[2, *])\n"
              "a(1)[2] = c[3]\n"
              "sync all\n"
              "end\n") ==
    "integer, allocatable :: a(:)[:], b[:, :]\n"
    "real :: c[*]\n"
    "allocate(a(10)[*], b[2, *])\n"
    "a(1)[2] = c[3]\n"
    "sync all\n"
    "end\n");
  REQUIRE_THROWS_AS(free_form("real :: c[*, 2]\nend\n"), fortran_syntax_errort);
}

TEST_CASE("Fortran C preprocessor line markers", "[fortran]")
{
  // the output of the C preprocessor names the original lines
  const std::string source =
    "# 1 \"main.F90\"\n"
    "program p\n"
    "# 1 \"inc.h\" 1\n"
    "integer :: i\n"
    "# 7 \"main.F90\" 2\n"
    "x = (1\n"
    "end\n";
  const auto prescanned =
    fortran_prescan(source, "main.F90", fortran_source_formt::FREE);
  REQUIRE(prescanned.statements.size() == 4);
  const auto location = [&](std::size_t i)
  { return prescanned.location(prescanned.statements[i].start); };
  REQUIRE(location(1).get_file() == "inc.h");
  REQUIRE(location(1).get_line() == "1");
  REQUIRE(location(2).get_file() == "main.F90");
  REQUIRE(location(2).get_line() == "7");
  // relative file names are relative to the working directory
  REQUIRE(
    location(2).get_working_directory() ==
    std::filesystem::current_path().string());
  REQUIRE_THROWS_AS(fortran_parse(prescanned), fortran_syntax_errort);
}

TEST_CASE("Fortran line markers and other directives", "[fortran]")
{
  // file names are unescaped; a directive that the C preprocessor
  // passes on is ignored with a warning, as gfortran does
  const std::string source =
    "# 1 \"dir\\\\main.F90\"\n"
    "#pragma omp parallel\n"
    "program p\n"
    "end\n";
  const auto prescanned =
    fortran_prescan(source, "main.F90", fortran_source_formt::FREE);
  REQUIRE(prescanned.statements.size() == 2);
  const auto location = prescanned.location(prescanned.statements[0].start);
  REQUIRE(location.get_file() == "dir\\main.F90");
  REQUIRE(location.get_line() == "2");
  REQUIRE(prescanned.warnings.size() == 1);
  REQUIRE(prescanned.warnings[0].first.line == 1);
  REQUIRE(prescanned.warnings[0].second == "preprocessor directive ignored");
}

TEST_CASE("Fortran syntax errors", "[fortran]")
{
  REQUIRE_THROWS_AS(free_form("x = \n"), fortran_syntax_errort);
  REQUIRE_THROWS_AS(free_form("x = 1\n"), fortran_syntax_errort);
  REQUIRE_THROWS_AS(free_form("x = 1\nreal y\nend\n"), fortran_syntax_errort);
  REQUIRE_THROWS_AS(
    free_form("subroutine s\nend function\n"), fortran_syntax_errort);
  REQUIRE_THROWS_AS(fixed("      X = 'AB\n      END\n"), fortran_source_errort);
}
