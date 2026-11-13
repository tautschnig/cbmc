// unicode.Is and In with the real tables, of which a program converts only
// those it names.
package main

import (
	"cprover"
	"unicode"
)

func main() {
	r := cprover.Nondet[rune]()
	if unicode.Is(unicode.Greek, r) {
		cprover.Assert(r >= 0x370, "greek above latin-1")
	}
	cprover.Assert(unicode.In('α', unicode.Greek, unicode.Latin), "alpha")
	cprover.Assert(!unicode.Is(unicode.Zs, 'a'), "not space")
	cprover.Assert(unicode.Is(unicode.Zs, r) == false, "should fail")
}
