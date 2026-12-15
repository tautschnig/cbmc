default: test

test:
	@../test.pl -e -p -c '../chain.sh ../../../src/cbmc/cbmc'

tests.log: ../test.pl test

clean:
	find . -name '*.out' -execdir $(RM) '{}' \;
	$(RM) tests.log
