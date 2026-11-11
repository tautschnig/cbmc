package main

import (
	"cprover"
	"regexp"
)

// Go1.27 §Package_initialization: imported packages are initialised
// before the importing one. Parsing \d uses a table of package
// regexp/syntax (perlGroup, a package-level variable of its source),
// which must be initialised before this variable.
var re = regexp.MustCompile(`(\d)`)

func main() {
	cprover.Assert(re.NumSubexp() == 1, "one group")
}
