// A function with an unsupported construct that is not called does not
// affect verification.
package main

import (
	"cprover"
	"mime"
)

func upper(s string) string { return mime.TypeByExtension(s) }

func main() {
	n := cprover.Nondet[int]()
	cprover.Assume(n < 100 && n > -100)
	cprover.Assert(2*n%2 == 0, "even")
}
