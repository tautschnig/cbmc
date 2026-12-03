/*******************************************************************\

Module: CBMC Command Line Option Processing

Author: Daniel Kroening, kroening@kroening.com

\*******************************************************************/

/// \file
/// CBMC Command Line Option Processing

#include "cbmc_parse_options.h"

#include <util/config.h>
#include <util/exit_codes.h>
#include <util/help_formatter.h>
#include <util/invariant.h>
#include <util/unicode.h>
#include <util/version.h>

#include <goto-programs/ensure_one_backedge_per_target.h>
#include <goto-programs/if_conversion.h>
#include <goto-programs/initialize_goto_model.h>
#include <goto-programs/loop_ids.h>
#include <goto-programs/process_goto_program.h>
#include <goto-programs/read_goto_binary.h>
#include <goto-programs/remove_function_pointers.h>
#include <goto-programs/remove_skip.h>
#include <goto-programs/set_properties.h>
#include <goto-programs/show_goto_functions.h>
#include <goto-programs/show_properties.h>
#include <goto-programs/show_symbol_table.h>
#include <goto-programs/write_goto_binary.h>

#include <ansi-c/c_preprocess.h>
#include <ansi-c/cprover_library.h>
#include <ansi-c/gcc_version.h>
#include <ansi-c/goto-conversion/link_to_library.h>
#include <assembler/remove_asm.h>
#include <cpp/cprover_library.h>
#include <go/go_model_accesses.h>
#include <go/go_ownership.h>
#include <goto-checker/all_properties_verifier.h>
#include <goto-checker/all_properties_verifier_with_fault_localization.h>
#include <goto-checker/all_properties_verifier_with_trace_storage.h>
#include <goto-checker/bmc_util.h>
#include <goto-checker/cover_goals_verifier_with_trace_storage.h>
#include <goto-checker/houdini_symex_checker.h>
#include <goto-checker/multi_path_symex_checker.h>
#include <goto-checker/multi_path_symex_only_checker.h>
#include <goto-checker/properties.h>
#include <goto-checker/report_util.h>
#include <goto-checker/single_loop_incremental_symex_checker.h>
#include <goto-checker/single_path_symex_checker.h>
#include <goto-checker/single_path_symex_only_checker.h>
#include <goto-checker/stop_on_fail_verifier.h>
#include <goto-checker/stop_on_fail_verifier_with_fault_localization.h>
#include <goto-instrument/contracts/dynamic-frames/dfcc_is_cprover_symbol.h>
#include <goto-instrument/cover.h>
#include <goto-instrument/full_slicer.h>
#include <goto-instrument/function_contract_candidates.h>
#include <goto-instrument/loop_invariant_candidates.h>
#include <goto-instrument/nondet_static.h>
#include <goto-instrument/reachability_slicer.h>
#include <goto-instrument/static_race_prepass.h>
#include <goto-instrument/thread_modular.h>
#include <goto-symex/path_storage.h>
#include <langapi/language.h>
#include <langapi/mode.h>
#include <pointer-analysis/add_failed_symbols.h>

#include "c_test_input_generator.h"

#include <cstdlib> // exit()
#include <fstream> // IWYU pragma: keep
#include <iostream>
#include <memory>

cbmc_parse_optionst::cbmc_parse_optionst(int argc, const char **argv)
  : parse_options_baset(
      CBMC_OPTIONS,
      argc,
      argv,
      std::string("CBMC ") + CBMC_VERSION)
{
  json_interface(cmdline, ui_message_handler);
  xml_interface(cmdline, ui_message_handler);
}

::cbmc_parse_optionst::cbmc_parse_optionst(
  int argc,
  const char **argv,
  const std::string &extra_options)
  : parse_options_baset(
      CBMC_OPTIONS + extra_options,
      argc,
      argv,
      std::string("CBMC ") + CBMC_VERSION)
{
  json_interface(cmdline, ui_message_handler);
  xml_interface(cmdline, ui_message_handler);
}

void cbmc_parse_optionst::set_default_options(optionst &options)
{
  // Default true
  options.set_option("built-in-assertions", true);
  options.set_option("propagation", true);
  options.set_option("if-conversion", true);
  options.set_option("simple-slice", true);
  options.set_option("simplify", true);
  options.set_option("show-goto-symex-steps", false);
  options.set_option("show-points-to-sets", false);
  options.set_option("show-array-constraints", false);

  // Other default
  options.set_option("arrays-uf", "auto");
  options.set_option("depth", UINT32_MAX);
}

void cbmc_parse_optionst::set_default_analysis_flags(
  optionst &options,
  const bool enabled)
{
  // Checks enabled by default in v6.0+.
  options.set_option("bounds-check", enabled);
  options.set_option("pointer-check", enabled);
  options.set_option("pointer-primitive-check", enabled);
  options.set_option("div-by-zero-check", enabled);
  options.set_option("signed-overflow-check", enabled);
  options.set_option("undefined-shift-check", enabled);

  // Unwinding assertions required in certain cases for sound verification
  // results. See https://github.com/diffblue/cbmc/issues/6561 for elaboration.
  // As the unwinding-assertions is processed earlier, we set it only if it has
  // not been set yet.
  if(!options.is_set("unwinding-assertions"))
  {
    options.set_option("unwinding-assertions", enabled);
  }

  if(enabled)
  {
    config.ansi_c.malloc_may_fail = true;
    config.ansi_c.malloc_failure_mode =
      configt::ansi_ct::malloc_failure_modet::malloc_failure_mode_return_null;
  }
  else
  {
    config.ansi_c.malloc_may_fail = false;
    config.ansi_c.malloc_failure_mode =
      configt::ansi_ct::malloc_failure_modet::malloc_failure_mode_none;
  }
}

void cbmc_parse_optionst::get_command_line_options(optionst &options)
{
  // Enable flags that in combination provide analysis with no surprises
  // (expected checks and no unsoundness by missing checks).
  cbmc_parse_optionst::set_default_analysis_flags(
    options, !cmdline.isset("no-standard-checks"));

  if(config.set(cmdline))
  {
    usage_error();
    exit(CPROVER_EXIT_USAGE_ERROR);
  }

  cbmc_parse_optionst::set_default_options(options);
  parse_c_object_factory_options(cmdline, options);

  if(cmdline.isset("function"))
    options.set_option("function", cmdline.get_value("function"));

  if(cmdline.isset("python-unbounded-ints"))
    options.set_option("python-unbounded-ints", true);
  if(cmdline.isset("python-ref-mutables"))
    options.set_option("python-ref-mutables", true);
  if(cmdline.isset("python-max-string-length"))
    options.set_option(
      "python-max-string-length",
      cmdline.get_value("python-max-string-length"));
  if(cmdline.isset("python-max-list-length"))
    options.set_option(
      "python-max-list-length", cmdline.get_value("python-max-list-length"));
  if(cmdline.isset("python-max-dict-size"))
    options.set_option(
      "python-max-dict-size", cmdline.get_value("python-max-dict-size"));
  if(cmdline.isset("python-no-body-check"))
    options.set_option("python-no-body-check", true);
  if(cmdline.isset("python-raising-ops-check"))
    options.set_option("python-raising-ops-check", true);
  if(cmdline.isset("python-strict-warnings"))
    options.set_option("python-strict-warnings", true);
  if(cmdline.isset("python-use-stdlib-source"))
    options.set_option("python-use-stdlib-source", true);
  if(cmdline.isset("python-smt-strings"))
    options.set_option("python-smt-strings", true);
  if(cmdline.isset("isolate-properties"))
    options.set_option("isolate-properties", true);

  if(cmdline.isset("solver-time-limit"))
    options.set_option(
      "solver-time-limit", cmdline.get_value("solver-time-limit"));

  if(cmdline.isset("python-smt-containers"))
    options.set_option("python-smt-containers", true);
  if(
    cmdline.isset("python-smt-containers") && !cmdline.isset("smt2") &&
    !cmdline.isset("z3") && !cmdline.isset("cvc5") && !cmdline.isset("cvc4") &&
    !cmdline.isset("outfile"))
  {
    // A hard error, not a warning: the flag's infinite-array
    // representation has no bit-blastable width (boolbv_width
    // invariant), and its closed-form container operations emit
    // forall/exists over SYMBOLIC ranges, which the SAT backend's
    // eager instantiation (constant bounds only) cannot expand --
    // its fallback introduces a fresh unconstrained literal, i.e.
    // potentially WRONG verdicts rather than a crash. --outfile
    // (SMT2 dump) counts as an SMT backend for inspection
    // workflows.
    throw invalid_command_line_argument_exceptiont{
      "requires an SMT backend: the flag models containers with infinite "
      "arrays and quantified operations that the SAT bit-blaster cannot "
      "represent",
      "--python-smt-containers",
      "pass --smt2, --z3 or --cvc5 (or --outfile for SMT2 dumps)"};
  }
  {
    // Both --python-smt-strings (native SMT-LIB String sort) and
    // --python-unbounded-ints (mathematical integer_typet) introduce
    // non-fixed-width sorts that the bit-vector (SAT) backend cannot reason
    // about: without an SMT backend the results are unreliable. Warn (rather
    // than abort) so dump/inspection workflows still run. --outfile (SMT2
    // dump) and any SMT solver flag count as "an SMT backend selected".
    const bool string_smt_solver = cmdline.isset("cvc5") || cmdline.isset("z3");
    const bool any_smt_solver =
      string_smt_solver || cmdline.isset("cvc4") || cmdline.isset("bitwuzla") ||
      cmdline.isset("boolector") || cmdline.isset("mathsat") ||
      cmdline.isset("smt2") || cmdline.isset("outfile");
    if(
      cmdline.isset("python-smt-strings") && !string_smt_solver &&
      !cmdline.isset("outfile"))
    {
      log.warning()
        << "--python-smt-strings selects the native SMT-LIB String backend, "
           "which requires an SMT String solver: pass --cvc5 or --z3. "
           "Without one the bit-vector backend cannot represent the String "
           "sort and results are unreliable."
        << messaget::eom;
    }
    if(
      cmdline.isset("python-smt-strings") &&
      cmdline.isset("incremental-smt2-solver"))
    {
      // The incremental SMT2 back-end's typed AST has no String
      // sort and no uninterpreted-function application (the native
      // backend's __cbmc_strtab), so the run would die on an
      // unimplemented-conversion invariant; reject cleanly.
      throw invalid_command_line_argument_exceptiont{
        "the native SMT String backend is not yet supported by the "
        "incremental SMT2 back-end",
        "--python-smt-strings",
        "use --z3 or --cvc5 (the legacy SMT2 back-end)"};
    }
    if(cmdline.isset("python-unbounded-ints") && !any_smt_solver)
    {
      log.warning()
        << "--python-unbounded-ints uses mathematical (arbitrary-precision) "
           "integers, which require an SMT solver: pass one of --cvc5 / --z3 "
           "(or another SMT backend). Without one the bit-vector backend "
           "cannot reason about them and results are unreliable."
        << messaget::eom;
    }
  }
  if(cmdline.isset("python-lazy-stubs"))
    options.set_option("python-lazy-stubs", true);
  if(cmdline.isset("python-no-exception-checks"))
    options.set_option("python-no-exception-checks", true);
  // --python-strict: an opt-in preset that enables the static-strictness family
  // (mypy-style). It does NOT change the default verification semantics (which
  // remain runtime-soundness oriented); it is purely a convenience that turns on
  // the declaration-enforcement + Any-erasure checks below. Runtime-exception
  // soundness (--python-raising-ops-check) is a separate axis and is
  // intentionally NOT implied here.
  const bool python_strict = cmdline.isset("python-strict");
  if(cmdline.isset("python-required-kwarg-checks") || python_strict)
    options.set_option("python-required-kwarg-checks", true);
  if(cmdline.isset("python-check-missing-methods") || python_strict)
    options.set_option("python-check-missing-methods", true);
  if(cmdline.isset("python-check-typeddict-fields") || python_strict)
    options.set_option("python-check-typeddict-fields", true);
  if(cmdline.isset("python-check-annotations") || python_strict)
    options.set_option("python-check-annotations", true);
  if(cmdline.isset("python-check-any-arg-attrs") || python_strict)
    options.set_option("python-check-any-arg-attrs", true);
  if(cmdline.isset("python-missing-return-check") || python_strict)
    options.set_option("python-missing-return-check", true);
  if(cmdline.isset("python-check-iter-none") || python_strict)
    options.set_option("python-check-iter-none", true);
  if(cmdline.isset("go-compiler"))
    options.set_option("go-compiler", cmdline.get_value("go-compiler"));
  if(cmdline.isset("go-no-deadlock-check"))
    options.set_option("go-no-deadlock-check", true);
  if(cmdline.isset("go-keep-unreachable"))
    options.set_option("go-keep-unreachable", true);
  // CBMC's contracts (DFCC), as goto-instrument's --dfcc, for programs
  // that goto-instrument cannot read, such as Go programs. Without --dfcc,
  // the harness is the program (for Go: go::$main).
  // --loop-invariant-candidates: the loop contracts are candidates that
  // Houdini decides (loop_invariant_candidates.h)
  const bool loop_candidates = cmdline.isset("loop-invariant-candidates");
  if(
    cmdline.isset(FLAG_DFCC) || cmdline.isset(FLAG_ENFORCE_CONTRACT) ||
    cmdline.isset(FLAG_REPLACE_CALL) || cmdline.isset(FLAG_LOOP_CONTRACTS) ||
    loop_candidates)
  {
    options.set_option(
      FLAG_LOOP_CONTRACTS,
      cmdline.isset(FLAG_LOOP_CONTRACTS) || loop_candidates);
    options.set_option(
      FLAG_DFCC,
      cmdline.isset(FLAG_DFCC) || !loop_candidates
        ? cmdline.get_value(FLAG_DFCC)
        : config.main.value_or("main"));
    // (the harness is the program's entry: it starts in the program's
    // initial state)
    options.set_option(
      "dfcc-harness-is-entry", !cmdline.isset(FLAG_DFCC) && loop_candidates);
    if(loop_candidates)
    {
      options.set_option("loop-invariant-candidates", true);
      options.set_option("houdini", true);
    }
    options.set_option(
      FLAG_ENFORCE_CONTRACT, cmdline.get_values(FLAG_ENFORCE_CONTRACT));
    options.set_option(
      FLAG_REPLACE_CALL, cmdline.get_values(FLAG_REPLACE_CALL));
  }

  // the data-race check of the memory model (--data-race-check)
  if(cmdline.isset("go-race-check"))
    options.set_option("data-race-check", true);
  if(cmdline.isset("go-modular"))
    options.set_option("go-modular", true);
  if(cmdline.isset("go-infer"))
    options.set_option("go-infer", true);
  if(cmdline.isset("thread-modular"))
    options.set_option("thread-modular", true);
  if(cmdline.isset("function-contract-candidates"))
  {
    options.set_option("function-contract-candidates", true);
    options.set_option("houdini", true);
  }
  if(cmdline.isset("thread-modular-infer"))
  {
    options.set_option("thread-modular-infer", true);
    options.set_option("houdini", true);
  }
  if(cmdline.isset("go-abstract-goroutine"))
  {
    options.set_option(
      "go-abstract-goroutine", cmdline.get_values("go-abstract-goroutine"));
  }
  if(cmdline.isset("houdini"))
    options.set_option("houdini", true);
  if(cmdline.isset("houdini-vacuity"))
    options.set_option("houdini-vacuity", true);
  // Houdini solves one formula many times, under different assumptions:
  // MiniSat's simplifier then pays off on the first solve only
  if(options.get_bool_option("houdini") || options.get_bool_option("go-infer"))
    options.set_option("sat-preprocessor-once", true);
  if(cmdline.isset("go-map-index"))
    options.set_option("go-map-index", true);
  if(cmdline.isset("go-no-regexp-dfa"))
    options.set_option("go-no-regexp-dfa", true);

  // PLR §3.2: Python integers have arbitrary precision — no overflow.
  // Disable signed overflow checks for Python source files.
  for(const auto &arg : cmdline.args)
  {
    if(arg.size() >= 3 && arg.substr(arg.size() - 3) == ".py")
    {
      // PLR §6.5: Python integers are unbounded but our model
      // uses 64-bit. Skip overflow checks by default for .py.
      // The user can opt back in with --signed-overflow-check
      // or --overflow-check (alias for both signed+unsigned).
      const bool want_overflow = cmdline.isset("signed-overflow-check") ||
                                 cmdline.isset("overflow-check");
      options.set_option("signed-overflow-check", want_overflow);
      options.set_option("div-by-zero-check", false);
      // PLR: pointer / bounds / primitive checks query CBMC's
      // C-language deallocated/dead/etc. machinery which doesn't
      // exist in Python mode. Disable them by default; users
      // can re-enable specific ones if needed.
      if(!cmdline.isset("pointer-check"))
        options.set_option("pointer-check", false);
      if(!cmdline.isset("bounds-check"))
        options.set_option("bounds-check", false);
      if(!cmdline.isset("pointer-primitive-check"))
        options.set_option("pointer-primitive-check", false);
      if(!cmdline.isset("undefined-shift-check"))
        options.set_option("undefined-shift-check", false);
      // The refined-string solver is a SAT-side procedure; every
      // SMT2 back-end (legacy or incremental) handles strings via
      // the SMT-LIB string theory / the native-strings lowering
      // instead. The incremental back-end was missing from this
      // list, so .py inputs defaulted refine-strings ON and the
      // solver factory's refine-strings precedence routed the run
      // into string_refinementt -- which crashes on the native
      // backend's __cbmc_strtab intrinsics.
      if(
        !cmdline.isset("z3") && !cmdline.isset("smt2") &&
        !cmdline.isset("cvc5") && !cmdline.isset("incremental-smt2-solver"))
        options.set_option("refine-strings", true);
      // Cross-function Any-erasure detection: catches calls to a
      // method on an Any-typed parameter when the caller's
      // concrete class doesn't have that method. Zero false
      // positives on the AWS Python benchmark suite, gains real
      // bug detection (e.g. wrong client class). Default-on for
      // .py inputs; users can override via
      // --no-python-check-any-arg-attrs (not currently a flag —
      // pass via explicit set_option to disable).
      if(!options.is_set("python-check-any-arg-attrs"))
        options.set_option("python-check-any-arg-attrs", true);
      // Slice the SMT formula to retain only assertions relevant
      // to a property's reachability. Massive win on cvc5
      // outliers (s3_backup_restore: 64 s -> 3 s; full-suite cvc5
      // wall total 338 s -> ~157 s when combined with the parse
      // daemon). Default backend gains ~2 % too.
      //
      // Until commit 3c2a693177 the slicer dropped CPROVER
      // string-refinement intrinsic calls (cprover_string_*_func,
      // cprover_associate_*_func) because their SSA-level return
      // code was unused. Now those calls are preserved and the
      // flag is safe for Python source. See
      // doc/architectural/python-perf-analysis.md.
      if(!cmdline.isset("no-slice-formula"))
        options.set_option("slice-formula", true);
      break;
    }
  }

  if(cmdline.isset("cover") && cmdline.isset("unwinding-assertions"))
  {
    log.error()
      << "--cover and --unwinding-assertions must not be given together"
      << messaget::eom;
    exit(CPROVER_EXIT_USAGE_ERROR);
  }

  // We want to warn the user that if we are using standard checks (that enables
  // unwinding-assertions) and we did not disable them manually.
  if(
    cmdline.isset("cover") && !cmdline.isset("no-standard-checks") &&
    !cmdline.isset("no-unwinding-assertions"))
  {
    log.warning() << "--cover is incompatible with --unwinding-assertions, so "
                     "unwinding-assertions will be defaulted to false"
                  << messaget::eom;
  }

  // We want to set the unwinding-assertions option as early as we can,
  // otherwise we come across two issues: 1) there's no way to deactivate it
  // with `--no-unwinding-assertions`, as the `--no-xxx` flags are set by
  // `goto_check_c` which doesn't provide handling for the options, and 2) we
  // handle it only when we use `--no-standard-checks`, but if we do so, we have
  // already printed a couple times to the screen that `--unwinding-assertions`
  // must be passed because of some activation/sensitive further down below.
  if(cmdline.isset("unwinding-assertions"))
  {
    options.set_option("unwinding-assertions", true);
    options.set_option("paths-symex-explore-all", true);
  }
  else if(cmdline.isset("no-unwinding-assertions"))
  {
    options.set_option("unwinding-assertions", false);
    options.set_option("paths-symex-explore-all", false);
  }

  if(cmdline.isset("max-field-sensitivity-array-size"))
  {
    options.set_option(
      "max-field-sensitivity-array-size",
      cmdline.get_value("max-field-sensitivity-array-size"));
  }

  if(cmdline.isset("no-array-field-sensitivity"))
  {
    if(cmdline.isset("max-field-sensitivity-array-size"))
    {
      log.error()
        << "--no-array-field-sensitivity and --max-field-sensitivity-array-size"
        << " must not be given together" << messaget::eom;
      exit(CPROVER_EXIT_USAGE_ERROR);
    }
    options.set_option("no-array-field-sensitivity", true);
  }

  if(cmdline.isset("reachability-slice") &&
     cmdline.isset("reachability-slice-fb"))
  {
    log.error()
      << "--reachability-slice and --reachability-slice-fb must not be "
      << "given together" << messaget::eom;
    exit(CPROVER_EXIT_USAGE_ERROR);
  }

  if(cmdline.isset("full-slice"))
    options.set_option("full-slice", true);

  if(cmdline.isset("show-symex-strategies"))
  {
    log.status() << show_path_strategies() << messaget::eom;
    exit(CPROVER_EXIT_SUCCESS);
  }

  parse_path_strategy_options(cmdline, options, ui_message_handler);

  if(cmdline.isset("program-only"))
    options.set_option("program-only", true);

  if(cmdline.isset("show-byte-ops"))
    options.set_option("show-byte-ops", true);

  if(cmdline.isset("show-vcc"))
    options.set_option("show-vcc", true);

  if(cmdline.isset("cover"))
  {
    parse_cover_options(cmdline, options);
    // The default unwinding assertions option needs to be switched off when
    // performing coverage checks because we intend to solve for coverage rather
    // than assertions.
    options.set_option("unwinding-assertions", false);
  }

  if(cmdline.isset("mm"))
    options.set_option("mm", cmdline.get_value("mm"));

  if(cmdline.isset("symex-complexity-limit"))
  {
    options.set_option(
      "symex-complexity-limit", cmdline.get_value("symex-complexity-limit"));
    log.warning() << "**** WARNING: Complexity-limited analysis may yield "
                     "unsound verification results"
                  << messaget::eom;
  }

  if(cmdline.isset("symex-complexity-failed-child-loops-limit"))
  {
    options.set_option(
      "symex-complexity-failed-child-loops-limit",
      cmdline.get_value("symex-complexity-failed-child-loops-limit"));
    if(!cmdline.isset("symex-complexity-limit"))
    {
      log.warning() << "**** WARNING: Complexity-limited analysis may yield "
                       "unsound verification results"
                    << messaget::eom;
    }
  }

  if(cmdline.isset("property"))
    options.set_option("property", cmdline.get_values("property"));

  if(cmdline.isset("drop-unused-functions"))
    options.set_option("drop-unused-functions", true);

  if(cmdline.isset("string-abstraction"))
    options.set_option("string-abstraction", true);

  if(cmdline.isset("reachability-slice-fb"))
    options.set_option("reachability-slice-fb", true);

  if(cmdline.isset("reachability-slice"))
    options.set_option("reachability-slice", true);

  if(cmdline.isset("nondet-static"))
    options.set_option("nondet-static", true);

  if(cmdline.isset("no-simplify"))
    options.set_option("simplify", false);

  if(cmdline.isset("stop-on-fail") ||
     cmdline.isset("dimacs") ||
     cmdline.isset("outfile"))
    options.set_option("stop-on-fail", true);

  if(
    cmdline.isset("trace") || cmdline.isset("compact-trace") ||
    cmdline.isset("stack-trace") || cmdline.isset("stop-on-fail") ||
    (ui_message_handler.get_ui() != ui_message_handlert::uit::PLAIN &&
     !cmdline.isset("cover")))
  {
    options.set_option("trace", true);
  }

  if(cmdline.isset("export-symex-ready-goto"))
  {
    options.set_option(
      "export-symex-ready-goto", cmdline.get_value("export-symex-ready-goto"));
    if(options.get_option("export-symex-ready-goto").empty())
    {
      log.error()
        << "ERROR: Please provide a filename to write the goto-binary to."
        << messaget::eom;
      exit(CPROVER_EXIT_INTERNAL_ERROR);
    }
  }

  if(cmdline.isset("localize-faults"))
    options.set_option("localize-faults", true);

  if(cmdline.isset("unwind"))
  {
    options.set_option("unwind", cmdline.get_value("unwind"));
    if(
      !options.get_bool_option("unwinding-assertions") &&
      !cmdline.isset("unwinding-assertions"))
    {
      log.warning() << "**** WARNING: Use --unwinding-assertions to obtain "
                       "sound verification results"
                    << messaget::eom;
    }
  }

  if(cmdline.isset("depth"))
  {
    options.set_option("depth", cmdline.get_value("depth"));
    log.warning()
      << "**** WARNING: Depth-bounded analysis may yield unsound verification "
         "results"
      << messaget::eom;
  }

  if(cmdline.isset("slice-by-trace"))
  {
    log.error() << "--slice-by-trace has been removed" << messaget::eom;
    exit(CPROVER_EXIT_USAGE_ERROR);
  }

  if(cmdline.isset("unwindset"))
  {
    options.set_option(
      "unwindset", cmdline.get_comma_separated_values("unwindset"));
    if(
      !options.get_bool_option("unwinding-assertions") &&
      !cmdline.isset("unwinding-assertions"))
    {
      log.warning() << "**** WARNING: Use --unwinding-assertions to obtain "
                       "sound verification results"
                    << messaget::eom;
    }
  }

  // constant propagation
  if(cmdline.isset("no-propagation"))
    options.set_option("propagation", false);

  // if-conversion of side-effect-free conditional assignments (only used in
  // --paths mode, to avoid forking the symbolic-execution path tree)
  if(cmdline.isset("no-if-conversion"))
    options.set_option("if-conversion", false);

  // transform self loops to assumptions
  options.set_option(
    "self-loops-to-assumptions",
    !cmdline.isset("no-self-loops-to-assumptions"));

  // all (other) checks supported by goto_check
  PARSE_OPTIONS_GOTO_CHECK(cmdline, options);

  if(cmdline.isset("partial-loops"))
  {
    options.set_option("partial-loops", true);
    log.warning()
      << "**** WARNING: --partial-loops may yield unsound verification results"
      << messaget::eom;
  }

  // remove unused equations
  if(cmdline.isset("slice-formula"))
    options.set_option("slice-formula", true);

  if(cmdline.isset("arrays-uf-always"))
    options.set_option("arrays-uf", "always");
  else if(cmdline.isset("arrays-uf-never"))
    options.set_option("arrays-uf", "never");

  if(cmdline.isset("show-array-constraints"))
    options.set_option("show-array-constraints", true);

  if(cmdline.isset("refine-concurrency"))
    options.set_option("refine-concurrency", true);
  if(cmdline.isset("refine-scheduling"))
    options.set_option("refine-scheduling", true);
  if(cmdline.isset("refine-scheduling-time-limit"))
  {
    options.set_option(
      "refine-scheduling-time-limit",
      cmdline.get_value("refine-scheduling-time-limit"));
  }
  if(cmdline.isset("data-race-check"))
    options.set_option("data-race-check", true);
  if(
    options.get_bool_option("data-race-check") &&
    !options.get_option("mm").empty() && options.get_option("mm") != "sc")
  {
    // see postprocess_equation: the races of the sequentially consistent
    // executions are those of the program
    log.error() << "--data-race-check checks the sequentially consistent "
                   "executions (--mm sc), whose races are those of the "
                   "program; check other properties under --mm "
                << options.get_option("mm") << " separately" << messaget::eom;
    exit(CPROVER_EXIT_USAGE_ERROR);
  }
  // the static data-race analysis as a pre-pass of the data-race check
  if(cmdline.isset("static-race-check"))
  {
    if(!options.get_bool_option("data-race-check"))
    {
      log.error() << "--static-race-check requires --data-race-check"
                  << messaget::eom;
      exit(CPROVER_EXIT_USAGE_ERROR);
    }
    options.set_option("static-race-check", true);
    // (properties that the user selects, see static_race_prepass.h)
    if(cmdline.isset("claim") || cmdline.isset("property"))
      options.set_option("static-race-selected-properties", true);
  }
  // With --thread-modular, the threads are verified one at a time: the
  // data-race check is the mode's own (race mode: every access check
  // without exceptions, see thread_modular.h), not the memory model's
  if(
    options.get_bool_option("data-race-check") &&
    (options.get_bool_option("thread-modular") ||
     options.get_bool_option("thread-modular-infer")))
  {
    options.set_option("data-race-check", false);
    options.set_option("thread-modular-race-check", true);
  }

  if(cmdline.isset("refine-strings"))
  {
    // The refined-string solver is a SAT (bit-vector refinement) procedure and
    // cannot run on an SMT2 back-end. The SMT2 back-end instead lowers string
    // operations to the SMT-LIB theory of strings directly. Reject the
    // contradictory combination rather than silently ignoring one of them.
    if(cmdline.isset("smt2") || cmdline.isset("incremental-smt2-solver"))
    {
      log.error() << "--refine-strings is not supported with an SMT2 back-end; "
                     "the SMT2 back-end handles strings via the SMT-LIB theory "
                     "of strings"
                  << messaget::eom;
      exit(CPROVER_EXIT_USAGE_ERROR);
    }

    options.set_option("refine-strings", true);
    options.set_option("string-printable", cmdline.isset("string-printable"));
  }

  options.set_option(
    "symex-cache-dereferences", cmdline.isset("symex-cache-dereferences"));

  // Houdini decides its candidates by solving the formula of all paths
  // again and again under assumptions (houdini_symex_checkert): the other
  // checkers would check the candidates as plain assertions, and the
  // incremental SMT back end has no assumptions.
  if(options.get_bool_option("houdini") || options.get_bool_option("go-infer"))
  {
    bool unsupported = false;
    for(const char *const option :
        {"paths",
         "stop-on-fail",
         "graphml-witness",
         "localize-faults",
         "incremental-loop",
         "incremental-smt2-solver"})
    {
      if(cmdline.isset(option))
      {
        log.error()
          << "--" << option
          << " is not supported with Houdini's candidate invariants"
             " (--houdini, --loop-invariant-candidates,"
             " --function-contract-candidates, --thread-modular-infer)"
          << messaget::eom;
        unsupported = true;
      }
    }
    if(unsupported)
      exit(CPROVER_EXIT_USAGE_ERROR);
  }

  if(cmdline.isset("incremental-loop"))
  {
    options.set_option(
      "incremental-loop", cmdline.get_value("incremental-loop"));
    options.set_option("refine", true);
    options.set_option("refine-arrays", true);

    if(cmdline.isset("unwind-min"))
      options.set_option("unwind-min", cmdline.get_value("unwind-min"));

    if(cmdline.isset("unwind-max"))
      options.set_option("unwind-max", cmdline.get_value("unwind-max"));

    if(cmdline.isset("ignore-properties-before-unwind-min"))
      options.set_option("ignore-properties-before-unwind-min", true);

    if(cmdline.isset("paths"))
    {
      log.error() << "--paths not supported with --incremental-loop"
                  << messaget::eom;
      exit(CPROVER_EXIT_USAGE_ERROR);
    }
  }

  if(cmdline.isset("graphml-witness"))
  {
    options.set_option("graphml-witness", cmdline.get_value("graphml-witness"));
    options.set_option("stop-on-fail", true);
    options.set_option("trace", true);
  }

  if(cmdline.isset("symex-coverage-report"))
  {
    options.set_option(
      "symex-coverage-report",
      cmdline.get_value("symex-coverage-report"));
    options.set_option("paths-symex-explore-all", true);
  }

  if(cmdline.isset("validate-ssa-equation"))
  {
    options.set_option("validate-ssa-equation", true);
  }

  if(cmdline.isset("validate-goto-model"))
  {
    options.set_option("validate-goto-model", true);
  }

  if(cmdline.isset("show-goto-symex-steps"))
    options.set_option("show-goto-symex-steps", true);

  if(cmdline.isset("show-points-to-sets"))
    options.set_option("show-points-to-sets", true);

  PARSE_OPTIONS_GOTO_TRACE(cmdline, options);

  // Options for process_goto_program
  options.set_option("rewrite-rw-ok", true);
  options.set_option("rewrite-union", true);

  if(cmdline.isset("smt1"))
  {
    log.error() << "--smt1 is no longer supported" << messaget::eom;
    exit(CPROVER_EXIT_USAGE_ERROR);
  }

  parse_solver_options(cmdline, options);
}

/// invoke main modules
int cbmc_parse_optionst::doit()
{
  if(cmdline.isset("version"))
  {
    std::cout << CBMC_VERSION << '\n';
    return CPROVER_EXIT_SUCCESS;
  }

  //
  // command line options
  //

  optionst options;
  get_command_line_options(options);

  messaget::eval_verbosity(
    cmdline.get_value("verbosity"), messaget::M_STATUS, ui_message_handler);

  log_version_and_architecture("CBMC");

  //
  // Unwinding of transition systems is done by hw-cbmc.
  //

  if(cmdline.isset("module") ||
     cmdline.isset("gen-interface"))
  {
    log.error() << "This version of CBMC has no support for "
                   " hardware modules. Please use hw-cbmc."
                << messaget::eom;
    return CPROVER_EXIT_USAGE_ERROR;
  }

  if(cmdline.isset("show-points-to-sets"))
  {
    if(!cmdline.isset("json-ui") || cmdline.isset("xml-ui"))
    {
      log.error() << "--show-points-to-sets supports only"
                     " json output. Use --json-ui."
                  << messaget::eom;
      return CPROVER_EXIT_USAGE_ERROR;
    }
  }

  if(cmdline.isset("show-array-constraints"))
  {
    if(!cmdline.isset("json-ui") || cmdline.isset("xml-ui"))
    {
      log.error() << "--show-array-constraints supports only"
                     " json output. Use --json-ui."
                  << messaget::eom;
      return CPROVER_EXIT_USAGE_ERROR;
    }
  }

  register_languages();

  // configure gcc, if required
  if(config.ansi_c.preprocessor == configt::ansi_ct::preprocessort::GCC)
  {
    gcc_versiont gcc_version;
    gcc_version.get("gcc");
    configure_gcc(gcc_version);
  }

  if(cmdline.isset("test-preprocessor"))
    return test_c_preprocessor(ui_message_handler)
             ? CPROVER_EXIT_PREPROCESSOR_TEST_FAILED
             : CPROVER_EXIT_SUCCESS;

  if(cmdline.isset("preprocess"))
  {
    preprocessing(options);
    return CPROVER_EXIT_SUCCESS;
  }

  if(cmdline.isset("show-parse-tree"))
  {
    if(
      cmdline.args.size() != 1 ||
      is_goto_binary(cmdline.args[0], ui_message_handler))
    {
      log.error() << "Please give exactly one source file" << messaget::eom;
      return CPROVER_EXIT_INCORRECT_TASK;
    }

    std::string filename=cmdline.args[0];

    std::ifstream infile(widen_if_needed(filename));

    if(!infile)
    {
      log.error() << "failed to open input file '" << filename << "'"
                  << messaget::eom;
      return CPROVER_EXIT_INCORRECT_TASK;
    }

    std::unique_ptr<languaget> language=
      get_language_from_filename(filename);

    if(language==nullptr)
    {
      log.error() << "failed to figure out type of file '" << filename << "'"
                  << messaget::eom;
      return CPROVER_EXIT_INCORRECT_TASK;
    }

    language->set_language_options(options, ui_message_handler);

    log.status() << "Parsing " << filename << messaget::eom;

    if(language->parse(infile, filename, ui_message_handler))
    {
      log.error() << "PARSING ERROR" << messaget::eom;
      return CPROVER_EXIT_INCORRECT_TASK;
    }

    language->show_parse(std::cout, ui_message_handler);
    return CPROVER_EXIT_SUCCESS;
  }

  int get_goto_program_ret =
    get_goto_program(goto_model, options, cmdline, ui_message_handler);

  if(get_goto_program_ret!=-1)
    return get_goto_program_ret;

  if(cmdline.isset("show-claims") || // will go away
     cmdline.isset("show-properties")) // use this one
  {
    show_properties(goto_model, ui_message_handler);
    return CPROVER_EXIT_SUCCESS;
  }

  if(set_properties())
    return CPROVER_EXIT_SET_PROPERTIES_FAILED;

  // At this point, our goto-model should be in symex-ready-goto form (all of
  // the transformations have been run and the program is ready to be given
  // to the solver).
  if(options.is_set("export-symex-ready-goto"))
  {
    auto symex_ready_goto_filename =
      options.get_option("export-symex-ready-goto");

    bool success = !write_goto_binary(
      symex_ready_goto_filename, goto_model, ui_message_handler);

    if(!success)
    {
      log.error() << "ERROR: Unable to export goto-program in file "
                  << symex_ready_goto_filename << messaget::eom;
      return CPROVER_EXIT_INTERNAL_ERROR;
    }
    else
    {
      log.status() << "Exported goto-program in symex-ready-goto form at "
                   << symex_ready_goto_filename << messaget::eom;
      return CPROVER_EXIT_SUCCESS;
    }
  }

  if(
    options.get_bool_option("program-only") ||
    options.get_bool_option("show-vcc") ||
    options.get_bool_option("show-byte-ops"))
  {
    if(options.get_bool_option("paths"))
    {
      all_properties_verifiert<single_path_symex_only_checkert> verifier(
        options, ui_message_handler, goto_model);
      (void)verifier();
    }
    else
    {
      all_properties_verifiert<multi_path_symex_only_checkert> verifier(
        options, ui_message_handler, goto_model);
      (void)verifier();
    }

    return CPROVER_EXIT_SUCCESS;
  }

  if(
    options.get_bool_option("dimacs") || !options.get_option("outfile").empty())
  {
    if(options.get_bool_option("paths"))
    {
      stop_on_fail_verifiert<single_path_symex_checkert> verifier(
        options, ui_message_handler, goto_model);
      (void)verifier();
    }
    else
    {
      stop_on_fail_verifiert<multi_path_symex_checkert> verifier(
        options, ui_message_handler, goto_model);
      (void)verifier();
    }

    return CPROVER_EXIT_SUCCESS;
  }

  if(options.is_set("cover"))
  {
    cover_goals_verifier_with_trace_storaget<multi_path_symex_checkert>
      verifier(options, ui_message_handler, goto_model);
    (void)verifier();
    verifier.report();

    if(options.get_bool_option("show-test-suite"))
    {
      c_test_input_generatort test_generator(ui_message_handler, options);
      test_generator(verifier.get_traces());
    }

    return CPROVER_EXIT_SUCCESS;
  }

  // a proof of race freedom and nothing else to verify
  if(options.get_bool_option("static-race-only"))
  {
    propertiest properties = initialize_properties(goto_model);
    for(auto it = properties.begin(); it != properties.end();)
    {
      if(it->first == STATIC_RACE_PROPERTY_ID)
        (it++)->second.status = property_statust::PASS;
      else
        it = properties.erase(it);
    }
    output_properties(properties, 1, ui_message_handler);
    output_overall_result(resultt::PASS, ui_message_handler);
    return CPROVER_EXIT_VERIFICATION_SAFE;
  }

  std::unique_ptr<goto_verifiert> verifier = nullptr;

  if(options.is_set("incremental-loop"))
  {
    if(options.get_bool_option("stop-on-fail"))
    {
      verifier = std::make_unique<
        stop_on_fail_verifiert<single_loop_incremental_symex_checkert>>(
        options, ui_message_handler, goto_model);
    }
    else
    {
      verifier = std::make_unique<all_properties_verifier_with_trace_storaget<
        single_loop_incremental_symex_checkert>>(
        options, ui_message_handler, goto_model);
    }
  }
  else if(
    options.get_bool_option("stop-on-fail") && options.get_bool_option("paths"))
  {
    verifier =
      std::make_unique<stop_on_fail_verifiert<single_path_symex_checkert>>(
        options, ui_message_handler, goto_model);
  }
  else if(
    options.get_bool_option("stop-on-fail") &&
    !options.get_bool_option("paths"))
  {
    if(options.get_bool_option("localize-faults"))
    {
      verifier =
        std::make_unique<stop_on_fail_verifier_with_fault_localizationt<
          multi_path_symex_checkert>>(options, ui_message_handler, goto_model);
    }
    else
    {
      verifier =
        std::make_unique<stop_on_fail_verifiert<multi_path_symex_checkert>>(
          options, ui_message_handler, goto_model);
    }
  }
  else if(
    !options.get_bool_option("stop-on-fail") &&
    options.get_bool_option("paths"))
  {
    verifier = std::make_unique<
      all_properties_verifier_with_trace_storaget<single_path_symex_checkert>>(
      options, ui_message_handler, goto_model);
  }
  else if(
    !options.get_bool_option("stop-on-fail") &&
    !options.get_bool_option("paths"))
  {
    if(options.get_bool_option("localize-faults"))
    {
      verifier =
        std::make_unique<all_properties_verifier_with_fault_localizationt<
          multi_path_symex_checkert>>(options, ui_message_handler, goto_model);
    }
    else if(
      options.get_bool_option("houdini") || options.get_bool_option("go-infer"))
    {
      // the candidate invariants (__CPROVER_candidate) decided by Houdini,
      // also those of the inference of the Go front-end
      verifier = std::make_unique<
        all_properties_verifier_with_trace_storaget<houdini_symex_checkert>>(
        options, ui_message_handler, goto_model);
    }
    else
    {
      verifier = std::make_unique<
        all_properties_verifier_with_trace_storaget<multi_path_symex_checkert>>(
        options, ui_message_handler, goto_model);
    }
  }
  else
  {
    UNREACHABLE;
  }

  const resultt result = (*verifier)();
  verifier->report();

  return result_to_exit_code(result);
}

bool cbmc_parse_optionst::set_properties()
{
  if(cmdline.isset("claim")) // will go away
    ::set_properties(goto_model, cmdline.get_values("claim"));

  if(cmdline.isset("property")) // use this one
  {
    // (and Houdini's candidates: their assertions are how Houdini drops
    // those that fail, without which it keeps all of them, and assumes
    // them, see houdini_symex_checker)
    std::list<std::string> properties = cmdline.get_values("property");
    for(const auto &f : goto_model.goto_functions.function_map)
    {
      for(const auto &instruction : f.second.body.instructions)
      {
        if(
          instruction.is_assert() &&
          instruction.source_location().get_property_class() == "candidate")
        {
          properties.push_back(
            id2string(instruction.source_location().get_property_id()));
        }
      }
    }
    ::set_properties(goto_model, properties);
  }

  return false;
}

int cbmc_parse_optionst::get_goto_program(
  goto_modelt &goto_model,
  optionst &options,
  const cmdlinet &cmdline,
  ui_message_handlert &ui_message_handler)
{
  messaget log{ui_message_handler};
  if(cmdline.args.empty())
  {
    log.error() << "Please provide a program to verify" << messaget::eom;
    return CPROVER_EXIT_INCORRECT_TASK;
  }

  goto_model = initialize_goto_model(cmdline.args, ui_message_handler, options);

  update_max_malloc_size(goto_model, ui_message_handler);

  if(cmdline.isset("show-symbol-table"))
  {
    show_symbol_table(goto_model, ui_message_handler);
    return CPROVER_EXIT_SUCCESS;
  }

  if(cbmc_parse_optionst::process_goto_program(goto_model, options, log))
    return CPROVER_EXIT_INTERNAL_ERROR;

  if(cmdline.isset("validate-goto-model"))
  {
    goto_model.validate();
  }

  // show it?
  if(cmdline.isset("show-loops"))
  {
    show_loop_ids(ui_message_handler.get_ui(), goto_model);
    return CPROVER_EXIT_SUCCESS;
  }

  // show it?
  if(
    cmdline.isset("show-goto-functions") ||
    cmdline.isset("list-goto-functions"))
  {
    show_goto_functions(
      goto_model, ui_message_handler, cmdline.isset("list-goto-functions"));
    return CPROVER_EXIT_SUCCESS;
  }

  log.statistics() << config.object_bits_info() << messaget::eom;

  return -1; // no error, continue
}

void cbmc_parse_optionst::preprocessing(const optionst &options)
{
  if(cmdline.args.size() != 1)
  {
    log.error() << "Please provide one program to preprocess" << messaget::eom;
    return;
  }

  std::string filename = cmdline.args[0];

  std::ifstream infile(filename);

  if(!infile)
  {
    log.error() << "failed to open input file" << messaget::eom;
    return;
  }

  std::unique_ptr<languaget> language = get_language_from_filename(filename);

  if(language == nullptr)
  {
    log.error() << "failed to figure out type of file" << messaget::eom;
    return;
  }

  language->set_language_options(options, ui_message_handler);

  if(language->preprocess(infile, filename, std::cout, ui_message_handler))
    log.error() << "PREPROCESSING ERROR" << messaget::eom;
}

/// CBMC's contracts (DFCC, as goto-instrument's --dfcc): check the contract
/// of the function of --enforce-contract, and replace the calls of those of
/// --replace-call-with-contract by their contracts.
/// \return true on error
static bool
apply_contracts(goto_modelt &goto_model, const optionst &options, messaget &log)
{
  irep_idt harness = options.get_option(FLAG_DFCC);
  if(goto_model.symbol_table.has_symbol("go::$main"))
  {
    // The harness of a Go program is the program (go::$main, which
    // __CPROVER__start calls after the initialisation of static-lifetime
    // variables).
    if(harness.empty())
      harness = "go::$main";
    // It starts in the initial state of the program: DFCC must not make
    // Go's static-lifetime variables (including the state of the runtime
    // and of the models of the standard library) arbitrary.
    for(auto it = goto_model.symbol_table.begin();
        it != goto_model.symbol_table.end();
        ++it)
    {
      if(it->second.mode == "go" && it->second.is_static_lifetime)
      {
        it.get_writeable_symbol().value.set(
          ID_C_no_nondet_initialization, true);
      }
    }
    // The panic state of the goroutine is the runtime's: the implicit
    // clauses of each contract (no panic on entry or on return) cover it.
    for(const char *ghost :
        {"go::$panicking",
         "go::$panic_value",
         "go::$panic_site",
         "go::$defer_token"})
    {
      dfcc_add_ghost_static_symbol(ghost);
    }
  }
  else if(options.get_bool_option("dfcc-harness-is-entry"))
  {
    // The harness is the program's entry (--loop-invariant-candidates
    // without --dfcc): as for Go, it starts in the program's initial
    // state, which DFCC must not make arbitrary. (Variables whose
    // initial value is already nondeterministic stay so: on them, the flag
    // would mean no initialisation at all.)
    for(auto it = goto_model.symbol_table.begin();
        it != goto_model.symbol_table.end();
        ++it)
    {
      const symbolt &symbol = it->second;
      if(
        symbol.is_static_lifetime && !symbol.is_type &&
        symbol.value.id() != ID_nondet &&
        !(symbol.value.is_nil() && symbol.is_extern))
      {
        it.get_writeable_symbol().value.set(
          ID_C_no_nondet_initialization, true);
      }
    }
  }
  // The state of the runtime of --thread-modular (library/thread_modular.c)
  // and of the threads of the pthread model (pthread_lib.c)
  // is the thread's bookkeeping, not the program's: its writes are not
  // checked against the write sets (and not havocked by loop contracts:
  // the runtime keeps it, for each iteration, as the mutexes are locked
  // and released).
  for(const char *ghost :
      {CPROVER_PREFIX "lock_invariant_evaluating",
       CPROVER_PREFIX "locks_held",
       CPROVER_PREFIX "locks_read_held",
       CPROVER_PREFIX "lock_invariants",
       CPROVER_PREFIX "lock_invariant_count",
       CPROVER_PREFIX "lock_invariant_object",
       CPROVER_PREFIX "thread_modular_child",
       CPROVER_PREFIX "thread_modular_acquiring",
       CPROVER_PREFIX "thread_modular_atomic_section",
       CPROVER_PREFIX "next_thread_id",
       CPROVER_PREFIX "threads_exited",
       CPROVER_PREFIX "thread_modular_started",
       CPROVER_PREFIX "thread_modular_racy_read",
       CPROVER_PREFIX "thread_id"})
  {
    if(goto_model.symbol_table.has_symbol(ghost))
      dfcc_add_ghost_static_symbol(ghost);
  }
  // (but the count of the threads that the thread started and has not
  // joined, which the loops that start or join threads change, and whose
  // value after such a loop says whether other threads may run: their
  // contracts havoc it, see thread_modular.cpp's candidates of the loops)
  if(goto_model.symbol_table.has_symbol(CPROVER_PREFIX
                                        "thread_modular_children"))
  {
    dfcc_add_loop_target_symbol(CPROVER_PREFIX "thread_modular_children");
  }
  // (and the ghost progress state of the threads, thread_modular.cpp)
  for(const auto &entry : goto_model.symbol_table.symbols)
  {
    const std::string &id = id2string(entry.first);
    if(
      id.rfind(CPROVER_PREFIX "thread_modular_is$", 0) == 0 ||
      id == CPROVER_PREFIX "thread_modular_is_main" ||
      // (the snapshots of the ghost counts, which their facts write before
      // they read them; not their totals and contributions, which loops
      // change)
      id.rfind("thread_modular$ghost_count$snapshot$", 0) == 0 ||
      id.rfind(CPROVER_PREFIX "thread_modular_joined$", 0) == 0 ||
      id.rfind(CPROVER_PREFIX "thread_modular_witness$", 0) == 0 ||
      // (the pool objects of the ghost counts, which the first start of a
      // thread sets, in a loop's first iteration)
      id.rfind(CPROVER_PREFIX "thread_modular_tracked$", 0) == 0 ||
      id.rfind(CPROVER_PREFIX "thread_modular_ghost$", 0) == 0)
    {
      dfcc_add_ghost_static_symbol(entry.first);
    }
  }
  if(harness.empty())
  {
    log.error() << "--" FLAG_DFCC " is required for this program"
                << messaget::eom;
    return true;
  }

  // as goto-instrument does before dfcc
  remove_function_pointers(log.get_message_handler(), goto_model, false);
  ensure_one_backedge_per_target(goto_model);

  const auto &to_enforce = options.get_list_option(FLAG_ENFORCE_CONTRACT);
  const auto &replace = options.get_list_option(FLAG_REPLACE_CALL);

  // DFCC's write sets are those of the calling thread: the writes of
  // threads that a function starts, and the effects of synchronisation
  // (atomic sections: Go's channels, sync and sync/atomic), are not in
  // them. Contracts are for sequential code only.
  const auto concurrent = [&goto_model](const irep_idt &root)
  {
    std::set<irep_idt> seen{root};
    std::vector<irep_idt> todo{root};
    while(!todo.empty())
    {
      const irep_idt f = todo.back();
      todo.pop_back();
      const auto it = goto_model.goto_functions.function_map.find(f);
      if(it == goto_model.goto_functions.function_map.end())
        continue;
      for(const auto &instruction : it->second.body.instructions)
      {
        if(instruction.is_start_thread() || instruction.is_atomic_begin())
          return std::optional<irep_idt>{f};
        if(
          instruction.is_function_call() &&
          instruction.call_function().id() == ID_symbol)
        {
          const irep_idt &callee =
            to_symbol_expr(instruction.call_function()).identifier();
          if(seen.insert(callee).second)
            todo.push_back(callee);
        }
      }
    }
    return std::optional<irep_idt>{};
  };
  std::vector<std::string> with_contracts{to_enforce.begin(), to_enforce.end()};
  with_contracts.insert(with_contracts.end(), replace.begin(), replace.end());
  for(const std::string &entry : with_contracts)
  {
    // function[/contract]
    const irep_idt function = entry.substr(0, entry.find('/'));
    if(const auto where = concurrent(function))
    {
      log.error() << "the contract of " << function
                  << " is not supported: it may start a thread or "
                     "synchronise (in "
                  << *where << ")" << messaget::eom;
      return true;
    }
  }

  dfcc(
    options,
    goto_model,
    harness,
    to_enforce.empty() ? std::optional<irep_idt>{}
                       : std::optional<irep_idt>{to_enforce.front()},
    false,
    std::set<irep_idt>{replace.begin(), replace.end()},
    loop_contract_configt{options.get_bool_option(FLAG_LOOP_CONTRACTS)},
    {},
    log.get_message_handler());
  return false;
}

bool cbmc_parse_optionst::process_goto_program(
  goto_modelt &goto_model,
  optionst &options,
  messaget &log)
{
  // (before any instrumentation of data races, see static_race_prepass.h)
  static_race_prepass(goto_model, options, log.get_message_handler());

  // --no-built-in-assertions removes every assertion that is not the
  // user's (transform_assertions_assumptions), also the checks that these
  // analyses rely on: the data-race and thread-modular checks, the lock
  // invariants, the capacity limits of the runtime, the candidates' and the
  // loop contracts' checks. The analyses would then prove anything. (After
  // a proof of the static analysis with nothing else to verify, they are
  // off, see static_race_prepass.h.)
  if(
    !options.get_bool_option("built-in-assertions") &&
    (options.get_bool_option("thread-modular") ||
     options.get_bool_option("thread-modular-infer") ||
     options.get_bool_option("loop-invariant-candidates") ||
     options.get_bool_option("function-contract-candidates")))
  {
    throw invalid_command_line_argument_exceptiont{
      "would remove the checks of --thread-modular, --thread-modular-infer, "
      "--loop-invariant-candidates and --function-contract-candidates",
      "--no-built-in-assertions"};
  }

  // Remove inline assembler; this needs to happen before
  // adding the library.
  remove_asm(goto_model, log.get_message_handler());

  // likely contracts (H2), of the program's functions only
  if(options.get_bool_option("function-contract-candidates"))
    add_function_contract_candidates(goto_model, log.get_message_handler());

  // lock invariants, and --thread-modular (which call library functions)
  thread_modular(
    goto_model,
    options.get_bool_option("thread-modular"),
    options.get_bool_option("thread-modular-infer"),
    log.get_message_handler(),
    options.get_bool_option("loop-invariant-candidates") ||
      options.is_set(FLAG_DFCC),
    options.get_bool_option("thread-modular-race-check"));

  // add the library
  log.status() << "Adding CPROVER library (" << config.ansi_c.arch << ")"
               << messaget::eom;
  link_to_library(
    goto_model, log.get_message_handler(), cprover_cpp_library_factory);
  link_to_library(
    goto_model, log.get_message_handler(), cprover_c_library_factory);
  // library functions may introduce inline assembler
  while(has_asm(goto_model))
  {
    remove_asm(goto_model, log.get_message_handler());
    link_to_library(
      goto_model, log.get_message_handler(), cprover_cpp_library_factory);
    link_to_library(
      goto_model, log.get_message_handler(), cprover_c_library_factory);
  }

  if(options.get_bool_option("loop-invariant-candidates"))
    add_loop_invariant_candidates(goto_model, log.get_message_handler());
  // (not after a proof of race freedom with nothing else to verify, where
  // contracts are those of the candidates only, static_race_prepass.h)
  if(
    options.is_set(FLAG_DFCC) && !options.get_bool_option("static-race-only") &&
    apply_contracts(goto_model, options, log))
  {
    return true;
  }
  if(options.get_bool_option("loop-invariant-candidates"))
    label_loop_invariant_candidates(goto_model);

  // In --paths mode every GOTO branch forks the path tree. Replace simple
  // conditional assignments (in the user program and the just-linked CPROVER
  // library alike) with branch-free guarded assignments first. This must
  // happen before goto_check (run by ::process_goto_program below) so that the
  // safety checks of the generated conditional expressions stay guarded by the
  // branch condition.
  if(
    options.get_bool_option("paths") &&
    options.get_bool_option("if-conversion"))
    if_conversion(goto_model, log.get_message_handler());

  // Common removal of types and complex constructs
  if(::process_goto_program(goto_model, options, log))
    return true;

  // ignore default/user-specified initialization
  // of variables with static lifetime
  if(options.get_bool_option("nondet-static"))
  {
    log.status() << "Adding nondeterministic initialization "
                    "of static/global variables"
                 << messaget::eom;
    nondet_static(goto_model);
  }

  // the accesses of Go's models of sync and sync/atomic for the data-race
  // check of the memory model (see doc/architectural/go-data-races.md)
  if(options.get_bool_option("data-race-check"))
    go_mark_model_accesses(goto_model);

  // the checks of ownership of Go programs that use it (go_ownership.cpp)
  go_ownership(goto_model);

  // add failed symbols
  // needs to be done before pointer analysis
  add_failed_symbols(goto_model.symbol_table);

  // remove skips such that trivial GOTOs are deleted and not considered
  // for coverage annotation:
  remove_skip(goto_model);

  // instrument cover goals
  if(options.is_set("cover"))
  {
    const auto cover_config = get_cover_config(
      options, goto_model.symbol_table, log.get_message_handler());
    if(instrument_cover_goals(
         cover_config, goto_model, log.get_message_handler()))
      return true;
  }

  // label the assertions
  // This must be done after adding assertions and
  // before using the argument of the "property" option.
  // Do not re-label after using the property slicer because
  // this would cause the property identifiers to change.
  if(options.get_bool_option("houdini-vacuity"))
    add_houdini_reachability_goals(goto_model);
  label_properties(goto_model);
  if(options.get_bool_option("houdini-vacuity"))
    name_houdini_reachability_goals(goto_model);

  // reachability slice?
  if(options.get_bool_option("reachability-slice-fb"))
  {
    log.status() << "Performing a forwards-backwards reachability slice"
                 << messaget::eom;
    if(options.is_set("property"))
    {
      reachability_slicer(
        goto_model,
        options.get_list_option("property"),
        true,
        log.get_message_handler());
    }
    else
      reachability_slicer(goto_model, true, log.get_message_handler());
  }

  if(options.get_bool_option("reachability-slice"))
  {
    log.status() << "Performing a reachability slice" << messaget::eom;
    if(options.is_set("property"))
    {
      reachability_slicer(
        goto_model,
        options.get_list_option("property"),
        log.get_message_handler());
    }
    else
      reachability_slicer(goto_model, log.get_message_handler());
  }

  // full slice?
  if(options.get_bool_option("full-slice"))
  {
    log.warning() << "**** WARNING: Experimental option --full-slice, "
                  << "analysis results may be unsound. See "
                  << "https://github.com/diffblue/cbmc/issues/260"
                  << messaget::eom;
    log.status() << "Performing a full slice" << messaget::eom;
    if(options.is_set("property"))
      property_slicer(
        goto_model,
        options.get_list_option("property"),
        log.get_message_handler());
    else
      full_slicer(goto_model, log.get_message_handler());
  }

  // remove any skips introduced since coverage instrumentation
  remove_skip(goto_model);

  if(options.get_bool_option("static-race-proved"))
    add_static_race_property(goto_model);

  return false;
}

/// display command line help
void cbmc_parse_optionst::help()
{
  // clang-format off
  std::cout << '\n' << banner_string("CBMC", CBMC_VERSION) << '\n'
            << align_center_with_border("Copyright (C) 2001-2018") << '\n'
            << align_center_with_border("Daniel Kroening, Edmund Clarke") << '\n' // NOLINT(*)
            << align_center_with_border("Carnegie Mellon University, Computer Science Department") << '\n' // NOLINT(*)
            << align_center_with_border("kroening@kroening.com") << '\n' // NOLINT(*)
            << align_center_with_border("Protected in part by U.S. patent 7,225,417") << '\n'; // NOLINT(*)

  std::cout << help_formatter(
    "\n"
    "Usage:                     \tPurpose:\n"
    "\n"
    " {bcbmc} [{y-?}] [{y-h}] [{y--help}] \t show this help\n"
    " {bcbmc} {y--version} \t show version and exit\n"
    " {bcbmc} [options] {ufile.c} {u...} \t perform bounded model checking\n"
    "\n"
    "Analysis options:\n"
    HELP_SHOW_PROPERTIES
    " {y--symex-coverage-report} {uf} \t generate a Cobertura XML coverage"
    " report in {uf}\n"
    " {y--property} {uid} \t only check one specific property\n"
    " {y--trace} \t give a counterexample trace for failed properties\n"
    " {y--houdini} \t keep the largest set of the candidate invariants"
    " ({y__CPROVER_candidate}) that hold together: each candidate {uc} is"
    " assumed as {y!__CPROVER_candidate}(\"{uc}\") || {uc} and asserted"
    " so, with description \"candidate invariant: {uc}\"; the others are"
    " dropped (Houdini); not with {y--paths}, {y--stop-on-fail},"
    " {y--graphml-witness}, {y--localize-faults}, {y--incremental-loop} or"
    " {y--incremental-smt2-solver}\n"
    " {y--stop-on-fail} \t stop analysis once a failed property is detected"
    " (implies {y--trace})\n"
    " {y--localize-faults} \t localize faults (experimental)\n"
    "\n"
    "C/C++ frontend options:\n"
    " {y--preprocess} \t stop after preprocessing\n"
    " {y--test-preprocessor} \t stop after preprocessing, discard output\n"
    HELP_CONFIG_C_CPP
    HELP_ANSI_C_LANGUAGE
    HELP_FUNCTIONS
    "\n"
    "Python frontend options:\n"
    " {y--python-max-dict-size} {uN} \t model dicts with {uN} slots"
    " (defaults to the list capacity)\n"
    " {y--python-max-list-length} {uN} \t model lists/dicts with capacity {uN}"
    " (default 16)\n"
    " {y--python-max-string-length} {uN} \t bound modelled string length to"
    " {uN}\n"
    " {y--python-unbounded-ints} \t arbitrary-precision int semantics"
    " (requires an SMT backend, e.g. {y--cvc5})\n"
    " {y--solver-time-limit} {us} \t per-query time limit for external"
    " SMT solvers (seconds)\n"
    " {y--isolate-properties} \t one solver query per property"
    " (keeps quantifier-heavy encodings tractable)\n"
    " {y--python-smt-containers} \t unbounded (infinite-array) lists"
    " (P1: core ops; see doc/python-frontend-unbounded-containers-plan.md)\n"
    " {y--python-smt-strings} \t native SMT-LIB String backend for str"
    " (requires {y--cvc5} or {y--z3})\n"
    " {y--python-strict} \t enable the static-strictness family below in one"
    " switch\n"
    " {y--python-check-annotations} \t report values/returns/arguments that"
    " do not match declared annotations\n"
    " {y--python-missing-return-check} \t report reachable implicit"
    " fall-through of non-None-annotated functions\n"
    " {y--python-required-kwarg-checks} \t report missing Required[...]"
    " TypedDict keys at call sites\n"
    " {y--python-check-missing-methods} \t report a call to a method not"
    " declared on the receiver's class even when an enclosing handler would"
    " catch the AttributeError (static strictness; part of --python-strict)\n"
    " {y--python-check-typeddict-fields} \t report unknown keys when"
    " constructing a TypedDict\n"
    " {y--python-check-any-arg-attrs} \t report attribute accesses on"
    " Any-typed arguments not supported by any known class\n"
    " {y--python-check-iter-none} \t report iteration over a possibly-None"
    " value\n"
    " {y--python-raising-ops-check} \t model possibly-raising operations"
    " (int()/float() of non-constant strings, os.* file ops, ...) as"
    " may-raise instead of silently succeeding\n"
    " {y--python-no-exception-checks} \t do not report uncaught-exception"
    " properties\n"
    " {y--python-no-body-check} \t report calls to functions without a"
    " modelled body\n"
    " {y--python-strict-warnings} \t treat front-end conversion warnings as"
    " errors\n"
    " {y--python-lazy-stubs} \t suppress missing-method checks for stub-like"
    " classes\n"
    " {y--python-use-stdlib-source} \t prefer the real CPython stdlib source"
    " over the bundled models where available\n"
    " {y--python-ref-mutables} \t (experimental) reference semantics for"
    " nested mutable containers\n"
    "Go frontend options:\n"
    " {y--go-compiler} {ucompiler} \t model the choices of the Go compiler"
    " {ucompiler} where the specification leaves them open: {ygc} (go1.27),"
    " {ytinygo} (0.44) or {yany} (default: {ygc} if the {ygo} command is gc"
    " go1.27, else {yany})\n"
    " {y--go-no-deadlock-check} \t do not report deadlocks (all goroutines"
    " blocked)\n"
    " {y--go-keep-unreachable} \t convert also the functions of imported"
    " packages that the program cannot reach (e.g., to survey unsupported"
    " constructs)\n"
    " {y--go-race-check} \t report data races (Go memory model): a property"
    " per pair of accesses that fails if they may race (the same as"
    " {y--data-race-check})\n"
    " {y--go-modular} \t verify the goroutines one at a time: each go "
    "statement runs its goroutine in a branch of its own, and what other "
    "goroutines may change is arbitrary (after Lock, for the objects of "
    "cprover.LockInvariant); accesses of shared objects are checked\n"
    " {y--go-infer} \t with {y--go-modular}, infer which fields mutexes "
    "protect, and candidate lock invariants, of which cbmc keeps those that "
    "hold together (Houdini; the others are reported as dropped)\n"
    " {y--go-abstract-goroutine} {uf} \t (without {y--go-modular}) the"
    " goroutines of go statements that call function {uf} (of the program's"
    " package) are not run, but an environment: once, it may lock a"
    " mutex of a cprover.LockInvariant, give the protected objects"
    " arbitrary values that satisfy the invariant, and unlock it; it"
    " asserts {uf}'s preconditions, and calls Done on its *sync.WaitGroup"
    " parameters (for verifying {uf} by its contract, with"
    " {y--go-modular})\n"
    " {y--go-map-index} \t (experimental) find the entries of maps with"
    " integer or boolean keys through an array indexed by the key, rather"
    " than a search\n"
    " {y--go-no-regexp-dfa} \t match constant regular expressions with the"
    " model of package regexp, rather than with automata built from them\n"
    "\n"
    "Platform options:\n"
    HELP_CONFIG_PLATFORM
    "\n"
    "Program representations:\n"
    " {y--show-parse-tree} \t show parse tree\n"
    " {y--show-symbol-table} \t show loaded symbol table\n"
    HELP_SHOW_GOTO_FUNCTIONS
    HELP_VALIDATE
    " {y--export-symex-ready-goto} {uf} \t "
    "serialise goto-program in symex-ready-goto form in {uf}\n"
    "\n"
    "Program instrumentation options:\n"
    HELP_GOTO_CHECK
    HELP_COVER
    " {y--mm} {uMM} \t memory consistency model for concurrent programs"
    " (default: {ysc})\n"
    " {y--thread-modular} \t verify the threads of pthread_create one at a"
    " time: each runs in a branch of its own; after pthread_mutex_lock, the"
    " objects of __CPROVER_lock_invariant(mutex, inv, object, size) have"
    " arbitrary values that satisfy inv; while threads run, each access of a"
    " global variable that threads write must be protected by a lock"
    " invariant whose mutex the thread holds; ticket locks (a counter of"
    " tickets taken by atomic fetch-and-increments, one of the ticket served,"
    " waits until it is the thread's ticket), recognised or declared by"
    " __CPROVER_ticket_lock(&next, &served), are mutexes; with"
    " {y--data-race-check}, the accesses' checks are data-race properties"
    " without exceptions (a read without the mutex fails), so that their"
    " success proves the program free of data races for any number of"
    " threads\n"
    " {y--houdini-vacuity} \t with Houdini, report the properties that hold"
    " only because the kept candidates make them unreachable (a"
    " reachability goal per assertion of the program)\n"
    " {y--function-contract-candidates} \t candidate pre- and"
    " postconditions of the program's functions (comparisons of integer"
    " parameters and results with 0, the function's constants and each"
    " other; pointers not null), asserted at calls and returns, of which"
    " Houdini keeps those that hold together in the bounded executions:"
    " likely contracts, for {y--enforce-contract} to check\n"
    " {y--loop-invariant-candidates} \t give each loop without an invariant"
    " candidate invariants (comparisons of its integer variables with each"
    " other, with its constants and with their values on entry; its"
    " pointers stay in their objects), of which Houdini keeps those that"
    " are inductive together (DFCC's loop contracts, harness {ymain} unless"
    " {y--dfcc} is given)\n"
    " {y--thread-modular-infer} \t {y--thread-modular} with the lock"
    " invariants inferred: each shared global variable is protected by the"
    " mutex held at all its accesses, with the candidate invariants that hold"
    " together (Houdini)\n"
    HELP_CONFIG_LIBRARY
    HELP_REACHABILITY_SLICER
    " {y--full-slice} \t run full slicer (experimental)\n"
    " {y--drop-unused-functions} \t drop functions trivially unreachable from"
    " main function\n"
    "\n"
    "Semantic transformations:\n"
    " {y--nondet-static} \t add nondeterministic initialization of variables"
    " with static lifetime\n"
    "\n"
    "BMC options:\n"
    HELP_BMC
    "\n"
    "Backend options:\n"
    HELP_CONFIG_BACKEND
    HELP_SOLVER
    HELP_STRING_REFINEMENT_CBMC
    " {y--arrays-uf-never} \t never turn arrays into uninterpreted functions\n"
    " {y--arrays-uf-always} \t always turn arrays into uninterpreted"
    " functions\n"
    " {y--show-array-constraints} \t show array theory constraints added"
    " during post processing. Requires {y--json-ui}.\n"
    "\n"
    "User-interface options:\n"
    HELP_XML_INTERFACE
    HELP_JSON_INTERFACE
    HELP_GOTO_TRACE
    HELP_FLUSH
    " {y--verbosity} {u#} \t verbosity level (default 6)\n"
    HELP_TIMESTAMP
    "\n");
  // clang-format on
}
