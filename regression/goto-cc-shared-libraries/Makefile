default: tests.log

include ../../src/config.inc
include ../../src/common

ifeq ($(BUILD_ENV_),MSVC)
test:

tests.log: ../test.pl

else
ifeq ($(BUILD_ENV_),OSX)
  # Hybrid shared libraries require ELF and objcopy.
  not_gnu_ld = -X gnu-ld-only
endif

tools = ../../../src/goto-cc/goto-cc \
	../../../src/goto-cc/goto-gcc \
	../../../src/cbmc/cbmc \
	../../../src/goto-instrument/goto-instrument \
	../../../src/goto-analyzer/goto-analyzer \
	../../../src/goto-harness/goto-harness \
	../../../src/goto-synthesizer/goto-synthesizer

test: ../../src/goto-cc/goto-gcc
	@../test.pl -e -p -c '../chain.sh $(tools)' $(not_gnu_ld)

tests.log: ../test.pl ../../src/goto-cc/goto-gcc
	@../test.pl -e -p -c '../chain.sh $(tools)' $(not_gnu_ld)

../../src/goto-cc/goto-gcc: ../../src/goto-cc/goto-cc
	@ln -sf goto-cc ../../src/goto-cc/goto-gcc
endif

clean:
	find . -name '*.out' -execdir $(RM) '{}' \;
	find . -name work -type d -prune -exec $(RM) -r '{}' \;
	$(RM) tests.log
