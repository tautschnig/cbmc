default: tests.log

include ../../src/config.inc
include ../../src/common

ifeq ($(BUILD_ENV_),MSVC)
test:

tests.log:

else
tools = --goto-cc ../../../src/goto-cc/goto-cc \
        --goto-instrument ../../../src/goto-instrument/goto-instrument \
        --cbmc ../../../src/cbmc/cbmc

test:
	@../test.pl -e -p -c 'python3 ../../../scripts/cost_witness.py $(tools)'

tests.log:
	@../test.pl -e -p -c 'python3 ../../../scripts/cost_witness.py $(tools)'
endif

clean:
	$(RM) tests.log
	find . -name '*.out' -execdir $(RM) '{}' \;
