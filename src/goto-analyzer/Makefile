SRC = goto_analyzer_languages.cpp \
      goto_analyzer_main.cpp \
      goto_analyzer_parse_options.cpp \
      taint_analysis.cpp \
      taint_parser.cpp \
      unreachable_instructions.cpp \
      show_on_source.cpp \
      static_show_domain.cpp \
      static_simplifier.cpp \
      static_verifier.cpp \
      build_analyzer.cpp \
      perf-findings/perf_address_space.cpp \
      perf-findings/perf_bmc_check.cpp \
      perf-findings/perf_cache_tests.cpp \
      perf-findings/perf_critical_sections.cpp \
      perf-findings/perf_body_facts.cpp \
      perf-findings/perf_detect_f1.cpp \
      perf-findings/perf_detect_f2.cpp \
      perf-findings/perf_detect_f4.cpp \
      perf-findings/perf_detect_f6.cpp \
      perf-findings/perf_detect_f7.cpp \
      perf-findings/perf_detect_f8.cpp \
      perf-findings/perf_detect_f9.cpp \
      perf-findings/perf_detect_m1q.cpp \
      perf-findings/perf_detect_s1.cpp \
      perf-findings/perf_detect_tail.cpp \
      perf-findings/perf_detector.cpp \
      perf-findings/perf_findings.cpp \
      perf-findings/perf_function_context.cpp \
      perf-findings/perf_function_pointers.cpp \
      perf-findings/perf_gating.cpp \
      perf-findings/perf_input.cpp \
      perf-findings/perf_library.cpp \
      perf-findings/perf_library_ops.cpp \
      perf-findings/perf_layout.cpp \
      perf-findings/perf_memory_facts.cpp \
      perf-findings/perf_retention.cpp \
      perf-findings/perf_memory_probe.cpp \
      perf-findings/perf_output.cpp \
      perf-findings/perf_path.cpp \
      perf-findings/perf_jvm.cpp \
      perf-findings/perf_jvm_memory.cpp \
      perf-findings/perf_rust.cpp \
      perf-findings/perf_small_io.cpp \
      perf-findings/perf_summary.cpp \
      perf-findings/perf_summary_io.cpp \
      perf-findings/perf_tail.cpp \
      perf-findings/perf_util.cpp \
      perf-findings/perf_visibility.cpp \
      perf-findings/perf_whole_input.cpp \
      # Empty last line

OBJ += ../ansi-c/ansi-c$(LIBEXT) \
      ../bound-analysis/bound-analysis$(LIBEXT) \
      ../cpp/cpp$(LIBEXT) \
      ../linking/linking$(LIBEXT) \
      ../big-int/big-int$(LIBEXT) \
      ../goto-checker/goto-checker$(LIBEXT) \
      ../goto-programs/goto-programs$(LIBEXT) \
      ../goto-symex/goto-symex$(LIBEXT) \
      ../analyses/analyses$(LIBEXT) \
      ../pointer-analysis/pointer-analysis$(LIBEXT) \
      ../langapi/langapi$(LIBEXT) \
      ../json/json$(LIBEXT) \
      ../xmllang/xmllang$(LIBEXT) \
      ../assembler/assembler$(LIBEXT) \
      ../solvers/solvers$(LIBEXT) \
      ../util/util$(LIBEXT) \
      # Empty last line

INCLUDES= -I ..

LIBS =

include ../config.inc
include ../common

CLEANFILES = goto-analyzer$(EXEEXT)

all: goto-analyzer$(EXEEXT)

###############################################################################

goto-analyzer$(EXEEXT): $(OBJ)
	$(LINKBIN)

.PHONY: goto-analyzer-mac-signed

goto-analyzer-mac-signed: goto-analyzer$(EXEEXT)
	strip goto-analyzer$(EXEEXT) ; codesign -v -s $(OSX_IDENTITY) goto-analyzer$(EXEEXT)
