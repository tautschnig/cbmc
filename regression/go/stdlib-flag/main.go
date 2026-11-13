// Package flag from source: parsing a command line, and an unknown flag,
// which prints the usage (to the arbitrary standard error) and fails.
package main

import (
	"cprover"
	"flag"
)

func main() {
	fs := flag.NewFlagSet("prog", flag.ContinueOnError)
	n := fs.Int("n", 3, "count")
	v := fs.Bool("v", false, "verbose")
	name := fs.String("name", "x", "name")
	err := fs.Parse([]string{"-n", "7", "-v", "rest"})
	cprover.Assert(err == nil, "parsed")
	cprover.Assert(*n == 7, "int")
	cprover.Assert(*v, "bool")
	cprover.Assert(*name == "x", "default")
	cprover.Assert(fs.NArg() == 1 && fs.Arg(0) == "rest", "rest")

	bad := flag.NewFlagSet("prog", flag.ContinueOnError)
	bad.Int("n", 3, "count")
	err = bad.Parse([]string{"-m"})
	cprover.Assert(err != nil, "unknown flag")
	cprover.Assert(err == nil, "should fail")
}
