default: tests.log

include ../../src/config.inc
include ../../src/common

# These tests compile Rust with Kani and are skipped if Kani is not found
# (set KANI_HOME, default ~/.kani/kani-0.68.0).
KANI_HOME ?= $(HOME)/.kani/kani-0.68.0

test:
	@if [ -x "$(KANI_HOME)/bin/kani-compiler" ]; then \
	  ../test.pl -e -p -c '../chain.sh ../../../src/goto-cc/goto-cc ../../../src/goto-analyzer/goto-analyzer $(KANI_HOME)'; \
	else echo "Kani not found in $(KANI_HOME): skipping"; fi

tests.log: test

clean:
	$(RM) tests.log
