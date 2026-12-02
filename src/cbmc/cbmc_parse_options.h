/*******************************************************************\

Module: CBMC Command Line Option Processing

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

/// \file
/// CBMC Command Line Option Processing

#ifndef CPROVER_CBMC_CBMC_PARSE_OPTIONS_H
#define CPROVER_CBMC_CBMC_PARSE_OPTIONS_H

#include <util/parse_options.h>
#include <util/timestamper.h>
#include <util/ui_message.h>
#include <util/validation_interface.h>

#include <goto-programs/goto_model.h>
#include <goto-programs/goto_trace.h>

#include <ansi-c/ansi_c_language.h>
#include <ansi-c/goto-conversion/goto_check_c.h>
#include <goto-checker/bmc_util.h>
#include <goto-instrument/contracts/contracts.h>
#include <goto-instrument/contracts/dynamic-frames/dfcc.h>
#include <goto-instrument/cover.h>
#include <json/json_interface.h>
#include <langapi/language.h>
#include <solvers/strings/string_refinement.h>
#include <xmllang/xml_interface.h>

class optionst;

// clang-format off
#define CBMC_OPTIONS \
  OPT_BMC \
  "(no-standard-checks)" \
  "(preprocess)(slice-by-trace):" \
  OPT_FUNCTIONS \
  "(no-simplify)(full-slice)" \
  OPT_REACHABILITY_SLICER \
  "(no-propagation)(no-simplify-if)" \
  "(no-if-conversion)" \
  "(document-subgoals)(test-preprocessor)" \
  "(show-array-constraints)"  \
  OPT_CONFIG_C_CPP \
  OPT_CONFIG_PLATFORM \
  OPT_CONFIG_BACKEND \
  OPT_CONFIG_LIBRARY \
  OPT_GOTO_CHECK \
  OPT_XML_INTERFACE \
  OPT_JSON_INTERFACE \
  OPT_SOLVER \
  OPT_STRING_REFINEMENT_CBMC \
  OPT_SHOW_GOTO_FUNCTIONS \
  OPT_SHOW_PROPERTIES \
  "(show-symbol-table)(show-parse-tree)" \
  "(drop-unused-functions)" \
  "(property):(stop-on-fail)(trace)" \
  "(verbosity):(no-library)" \
  "(nondet-static)" \
  "(version)" \
  "(export-symex-ready-goto):" \
  OPT_COVER \
  "(symex-coverage-report):" \
  "(mm):" \
  OPT_TIMESTAMP \
  "(arrays-uf-always)(arrays-uf-never)" \
  OPT_FLUSH \
  "(localize-faults)" \
  OPT_GOTO_TRACE \
  OPT_VALIDATE \
  OPT_ANSI_C_LANGUAGE \
  "(python-unbounded-ints)" \
  "(python-max-string-length):" \
  "(python-max-list-length):" \
  "(python-max-dict-size):" \
  "(python-ref-mutables)" \
  "(python-no-body-check)" \
  "(python-strict-warnings)" \
  "(python-use-stdlib-source)" \
  "(python-smt-strings)" \
"(isolate-properties)" \
  "(solver-time-limit):" \
    "(python-smt-containers)" \
  "(python-lazy-stubs)" \
  "(python-no-exception-checks)" \
  "(python-raising-ops-check)" \
  "(python-required-kwarg-checks)" \
  "(python-check-missing-methods)" \
  "(python-check-typeddict-fields)" \
  "(python-check-annotations)" \
  "(python-check-any-arg-attrs)" \
  "(python-missing-return-check)" \
  "(python-check-iter-none)" \
  "(python-strict)" \
  "(go-compiler):(go-no-deadlock-check)(go-keep-unreachable)(go-race-check)" \
  "(go-map-index)(go-no-regexp-dfa)(go-modular)(go-infer)(houdini)" \
  "(go-abstract-goroutine):(thread-modular)(thread-modular-infer)(loop-invariant-candidates)(function-contract-candidates)(houdini-vacuity)" \
  OPT_DFCC "(" FLAG_ENFORCE_CONTRACT "):(" FLAG_REPLACE_CALL "):" \
  "(" FLAG_LOOP_CONTRACTS ")" \
  "(claim):(show-claims)(floatbv)(all-claims)(all-properties)" // legacy, and will eventually disappear // NOLINT(whitespace/line_length)
// clang-format on

class cbmc_parse_optionst : public parse_options_baset
{
public:
  virtual int doit() override;
  virtual void help() override;

  cbmc_parse_optionst(int argc, const char **argv);
  cbmc_parse_optionst(
    int argc,
    const char **argv,
    const std::string &extra_options);

  /// \brief Set the options that have default values
  ///
  /// This function can be called from clients that wish to emulate CBMC's
  /// default behaviour, for example unit tests.
  static void set_default_options(optionst &);

  /// \brief Setup default analysis flags.
  ///
  /// This function sets up the default analysis checks as discussed
  /// in RFC https://github.com/diffblue/cbmc/issues/7975.
  static void set_default_analysis_flags(optionst &, const bool enabled);
  /// Process the GOTO program for verification. A proof of the static
  /// data-race analysis (--static-race-check) changes \p options (see
  /// static_race_prepass.h).
  static bool process_goto_program(goto_modelt &, optionst &, messaget &);

  static int get_goto_program(
    goto_modelt &,
    optionst &,
    const cmdlinet &,
    ui_message_handlert &);

protected:
  goto_modelt goto_model;

  void register_languages() override;
  void get_command_line_options(optionst &);
  void preprocessing(const optionst &);
  bool set_properties();
};

#endif // CPROVER_CBMC_CBMC_PARSE_OPTIONS_H
