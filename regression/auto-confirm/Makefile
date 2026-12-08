default: tests.log

include ../../src/config.inc
include ../../src/common

ifeq ($(BUILD_ENV_),MSVC)
test:

tests.log:

else
tools = ../../../src/goto-cc/goto-cc \
        ../../../src/goto-instrument/goto-instrument \
        ../../../src/goto-harness/goto-harness \
        ../../../src/cbmc/cbmc

test:
	@../test.pl -e -p -c '../chain.sh $(tools)'

tests.log:
	@../test.pl -e -p -c '../chain.sh $(tools)'

endif

clean:
	find . -name 'result.json' -execdir $(RM) '{}' \;
	find . -name '*.o' -execdir $(RM) '{}' \;
	find . -name '*.out' -execdir $(RM) '{}' \;
	$(RM) tests.log
