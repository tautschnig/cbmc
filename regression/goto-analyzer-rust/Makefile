default: tests.log

include ../../src/config.inc
include ../../src/common

# These tests compile Rust with Kani and are skipped if Kani is not found
# (set KANI_HOME, default ~/.kani/kani-0.68.0).
KANI_HOME ?= $(HOME)/.kani/kani-0.68.0
# Tests tagged kani-references need a Kani that records the kind of Rust
# reference of each parameter (`#rust_reference`).
KANI_REFERENCES_HOME ?= $(HOME)/.kani-patched3/kani-0.68.0

test:
	@if [ -x "$(KANI_HOME)/bin/kani-compiler" ]; then \
	  ../test.pl -e -p -X kani-references -c '../chain.sh ../../../src/goto-cc/goto-cc ../../../src/goto-analyzer/goto-analyzer $(KANI_HOME)'; \
	else echo "Kani not found in $(KANI_HOME): skipping"; fi
	@if [ -x "$(KANI_REFERENCES_HOME)/bin/kani-compiler" ]; then \
	  ../test.pl -e -p -I kani-references -c '../chain.sh ../../../src/goto-cc/goto-cc ../../../src/goto-analyzer/goto-analyzer $(KANI_REFERENCES_HOME)'; \
	fi

tests.log: test

clean:
	$(RM) tests.log
