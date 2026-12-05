/*******************************************************************\

Module: Fortran Parser

Author: Kiro

\*******************************************************************/

/// \file
/// Internal interface of the Fortran parser.
///
/// The parser works on the normalised characters of one statement at a
/// time (see fortran_source.h). Fortran has no reserved words (F2023
/// 5.5.2p1) and, in fixed form, no significant blanks, so the parser
/// cannot tokenise a statement before knowing what kind of statement it
/// is. Instead, it tries the possible statement forms in turn, each as a
/// recursive-descent parse of the characters, and backtracks to the start
/// of the statement when a form does not match. As in compilers, a
/// statement that parses as an assignment is an assignment: thus
/// `DO 10 I = 1.10` assigns to `DO10I`.
///
/// Keywords are matched with fortran_parsert::accept_keyword: in fixed
/// form a keyword may run into the following name (`INTEGERX` declares
/// `X`), in free form it must end at a character that cannot continue a
/// name, and blanks shown in a keyword's spelling (`go to`, `end if`) are
/// optional.

#ifndef CPROVER_FORTRAN_FORTRAN_PARSER_CLASS_H
#define CPROVER_FORTRAN_FORTRAN_PARSER_CLASS_H

#include "fortran_parser.h"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

class fortran_parsert
{
public:
  explicit fortran_parsert(const fortran_prescan_resultt &_source)
    : source(_source)
  {
  }

  fortran_filet parse_file();

protected:
  /// thrown when the current alternative does not match
  struct mismatcht
  {
  };

  const fortran_prescan_resultt &source;

  // the current statement
  std::size_t index = 0;
  const fortran_source_statementt *statement = nullptr;
  const std::string *text = nullptr;
  std::size_t pos = 0;
  bool fixed = true;

  /// parsing the body of a derived-type definition, where type
  /// parameter, component and binding attributes are allowed
  bool in_type_definition = false;
  /// the SELECT CASE, SELECT TYPE and SELECT RANK constructs open at the
  /// current statement, innermost last: `TYPE IS (T)` is a type guard
  /// in a SELECT TYPE construct and could otherwise define a type IS
  std::vector<fortran_stmt_kindt> open_selects;

  // the furthest point any alternative reached in the current statement,
  // for error messages
  std::size_t error_pos = 0;
  std::string error_message;

  // ---- characters and tokens (fortran_parser.cpp) ----
  void skip_blanks();
  bool at_end();
  char peek();
  char peek_at(std::size_t offset);
  /// the character of the token after the next one, skipping blanks
  char peek_next();
  bool accept(char);
  bool accept(const char *);
  void expect(char);
  void expect(const char *);
  bool accept_keyword(const char *);
  bool peek_keyword(const char *);
  /// the statement continues with the letters of `prefix` (a necessary
  /// condition for accept_keyword(prefix)); nothing is consumed
  bool starts_with(const char *prefix);
  /// the statement has an `=` or `=>` that could make it an assignment
  bool has_assignment_form() const;
  void expect_keyword(const char *);
  std::optional<std::string> accept_name();
  std::string expect_name();
  /// a name followed by `=` (but not `==` or `=>`), consumed with the `=`
  std::optional<std::string> accept_keyword_equals();
  std::optional<std::string> accept_label();
  std::string expect_label();
  void expect_end();
  /// a `.op.` operator name (letters only), without consuming it
  std::optional<std::string> peek_dot_name();

  [[noreturn]] void fail(const std::string &message);
  source_locationt location_at(std::size_t offset) const;
  source_locationt location() const
  {
    return location_at(pos);
  }

  /// Run f; if it throws mismatcht, restore the position and return
  /// false.
  template <typename F>
  bool attempt(F f)
  {
    const std::size_t saved = pos;
    try
    {
      f();
      return true;
    }
    catch(const mismatcht &)
    {
      pos = saved;
      return false;
    }
  }

  // ---- program units (fortran_parser.cpp) ----
  bool next_statement();
  fortran_stmt_ptrt parse_statement(bool unit_start);
  fortran_stmt_ptrt parse_action_statement();
  std::unique_ptr<fortran_program_unitt>
  parse_program_unit(fortran_stmt_ptrt first, bool interface_body);
  void parse_interface_block(fortran_stmtt &);
  bool is_unit_end(const fortran_stmtt &) const;

  // ---- expressions (fortran_parser_expr.cpp) ----
  fortran_expr_ptrt parse_expr();
  fortran_expr_ptrt parse_level5();
  fortran_expr_ptrt parse_equiv_operand();
  fortran_expr_ptrt parse_or_operand();
  fortran_expr_ptrt parse_and_operand();
  fortran_expr_ptrt parse_level4();
  fortran_expr_ptrt parse_level3();
  fortran_expr_ptrt parse_level2();
  fortran_expr_ptrt parse_add_operand();
  fortran_expr_ptrt parse_mult_operand();
  fortran_expr_ptrt parse_signed_mult_operand();
  fortran_expr_ptrt parse_level1();
  fortran_expr_ptrt parse_primary();
  fortran_expr_ptrt parse_literal();
  fortran_expr_ptrt parse_number();
  fortran_expr_ptrt parse_char_literal(const std::string &kind_prefix);
  fortran_expr_ptrt parse_array_constructor();
  fortran_expr_ptrt parse_percent_function();
  /// `name`, `name(args)`, `x%name`, substrings
  fortran_expr_ptrt parse_designator();
  fortran_expr_ptrt continue_designator(fortran_expr_ptrt base);
  /// the contents of a parenthesised argument or subscript list, after
  /// the `(`, up to and including the `)`
  void parse_arguments(fortran_exprst &, bool allow_alt_return);
  fortran_expr_ptrt parse_argument(bool allow_alt_return);
  fortran_expr_ptrt parse_range_rest(fortran_expr_ptrt lower);
  /// `( items , v = first, last [, step] )`; item parses one item
  template <typename F>
  fortran_expr_ptrt parse_implied_do(F item);
  fortran_expr_ptrt parse_io_item();
  fortran_expr_ptrt
    make_binary(fortran_binary_opt, fortran_expr_ptrt, fortran_expr_ptrt);
  fortran_expr_ptrt make_unary(fortran_unary_opt, fortran_expr_ptrt);

  // ---- declarations (fortran_parser_decl.cpp) ----
  bool parse_type_spec(fortran_type_spect &, bool allow_selector);
  void parse_kind_selector(fortran_type_spect &);
  void parse_char_selector(fortran_type_spect &);
  fortran_expr_ptrt parse_char_length();
  /// after the opening `(` or, for a coarray spec (R811), `[`
  fortran_array_spect parse_array_spec(bool coarray);
  fortran_entityt parse_entity(bool allow_init);
  void check_pointer_initialization(const fortran_exprt &, bool procedure);
  fortran_stmt_ptrt parse_bind_statement();
  fortran_stmt_ptrt parse_cray_pointer();
  fortran_stmt_ptrt parse_image_control(fortran_stmt_kindt);
  void parse_attribute(std::vector<fortran_attributet> &);
  fortran_stmt_ptrt parse_type_declaration();
  fortran_stmt_ptrt parse_unit_statement(bool allow_function_prefix);
  void parse_dummy_list(fortran_unit_stmtt &);
  void parse_suffix(fortran_unit_stmtt &);
  fortran_stmt_ptrt parse_end_statement();
  fortran_stmt_ptrt parse_implicit();
  fortran_stmt_ptrt parse_parameter();
  fortran_stmt_ptrt parse_attribute_statement(fortran_stmt_kindt, bool arrays);
  fortran_stmt_ptrt parse_common();
  fortran_stmt_ptrt parse_equivalence();
  fortran_stmt_ptrt parse_data();
  fortran_data_valuet parse_data_value();
  fortran_stmt_ptrt parse_namelist();
  fortran_stmt_ptrt parse_format();
  fortran_stmt_ptrt parse_use();
  fortran_stmt_ptrt parse_interface();
  fortran_stmt_ptrt parse_procedure_declaration();
  fortran_stmt_ptrt parse_procedure_statement();
  std::string parse_generic_spec();
  fortran_stmt_ptrt parse_access_statement(fortran_stmt_kindt);

  // ---- executable statements (fortran_parser_exec.cpp) ----
  fortran_stmt_ptrt parse_assignment();
  fortran_stmt_ptrt parse_executable(const std::string &construct_name);
  fortran_stmt_ptrt parse_construct_statement(const std::string &name);
  fortran_stmt_ptrt parse_if(const std::string &construct_name);
  fortran_stmt_ptrt parse_else();
  fortran_stmt_ptrt parse_do(const std::string &construct_name);
  fortran_stmt_ptrt parse_goto();
  fortran_stmt_ptrt parse_assign();
  fortran_stmt_ptrt parse_call();
  fortran_stmt_ptrt
  parse_simple(fortran_stmt_kindt, bool allow_expr, bool allow_name);
  fortran_stmt_ptrt parse_select_case(const std::string &construct_name);
  fortran_stmt_ptrt parse_case();
  fortran_stmt_ptrt parse_allocation(fortran_stmt_kindt);
  fortran_stmt_ptrt parse_io(fortran_stmt_kindt);
  void parse_io_control(fortran_io_stmtt &);
  void parse_io_items(fortran_exprst &);
  void check_io_specifiers(fortran_stmt_kindt, const fortran_io_stmtt &);

  // ---- Fortran 2003 and later (fortran_parser_f2003.cpp) ----
  fortran_stmt_ptrt parse_type_definition();
  void parse_type_definition_body(fortran_stmtt &);
  void check_type_body_statement(const fortran_stmtt &, bool &seen_component);
  fortran_stmt_ptrt parse_type_bound_procedure();
  fortran_stmt_ptrt parse_generic_binding();
  fortran_stmt_ptrt parse_enum();
  void parse_enum_body(fortran_stmtt &);
  void parse_concurrent_header(fortran_concurrent_headert &);
  void parse_locality(fortran_do_stmtt &);
  fortran_stmt_ptrt parse_where(const std::string &construct_name);
  fortran_stmt_ptrt parse_elsewhere();
  fortran_stmt_ptrt parse_forall(const std::string &construct_name);
  fortran_stmt_ptrt
  parse_block(fortran_stmt_kindt, const std::string &construct_name);
  fortran_stmt_ptrt parse_associate(const std::string &construct_name);
  fortran_stmt_ptrt
  parse_select_type(fortran_stmt_kindt, const std::string &construct_name);
  fortran_stmt_ptrt parse_type_guard();
  fortran_stmt_ptrt parse_rank_case();
  void parse_type_parameter_values(fortran_exprst &);

  // ---- helpers ----
  fortran_stmt_ptrt make_stmt(fortran_stmt_kindt) const;
  fortran_expr_ptrt make_expr(fortran_exprt::kindt) const;
};

template <typename F>
fortran_expr_ptrt fortran_parsert::parse_implied_do(F item)
{
  auto result = make_expr(fortran_exprt::kindt::IMPLIED_DO);
  expect('(');
  while(true)
  {
    {
      const std::size_t saved = pos;
      if(accept_keyword_equals().has_value() && !result->operands.empty())
      {
        pos = saved;
        break;
      }
      pos = saved;
    }
    result->operands.push_back(item());
    expect(',');
  }
  auto variable = make_expr(fortran_exprt::kindt::NAME);
  variable->text = *accept_keyword_equals();
  result->control.push_back(std::move(variable));
  result->control.push_back(parse_expr());
  expect(',');
  result->control.push_back(parse_expr());
  if(accept(','))
    result->control.push_back(parse_expr());
  expect(')');
  return result;
}

#endif // CPROVER_FORTRAN_FORTRAN_PARSER_CLASS_H
