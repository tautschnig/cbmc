// Package regexp's model (--go-no-regexp-dfa): classes of Unicode
// categories and scripts (\p{...}) look their tables up in unicode's maps
// of all categories and scripts, which needs a deep unwinding (the
// automata of the default rewrite instead build the class at conversion).
package main

import (
	"cprover"
	"regexp"
)

func main() {
	ascii := regexp.MustCompile(`[a-z]+`)
	cprover.Assert(ascii.MatchString("abc"), "classes without tables work")
	greek := regexp.MustCompile(`\p{Greek}`)
	_ = greek
}
