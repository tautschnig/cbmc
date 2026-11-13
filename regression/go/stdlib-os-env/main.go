// The environment is arbitrary where the program has neither read nor
// changed it, and consistent afterwards.
package main

import (
	"cprover"
	"os"
)

func main() {
	v, ok := os.LookupEnv("FOO")
	cprover.Assert(ok || v == "", "unset is empty")
	w, ok2 := os.LookupEnv("FOO")
	cprover.Assert(ok == ok2, "read twice")
	cprover.Assert(v != "abc", "may be anything")

	cprover.Assert(os.Setenv("BAR", "x") == nil, "set")
	cprover.Assert(os.Getenv("BAR") == "x", "read back")
	cprover.Assert(os.Setenv("A=B", "x") != nil, "invalid name")
	cprover.Assert(os.Unsetenv("BAR") == nil, "unset")
	_, ok = os.LookupEnv("BAR")
	cprover.Assert(!ok, "gone")

	os.Clearenv()
	_, ok = os.LookupEnv("BAZ")
	cprover.Assert(!ok, "cleared")
	cprover.Assert(os.ExpandEnv("a${BAZ}b") == "ab", "expand")
	cprover.Assert(os.TempDir() == "/tmp", "default temporary directory")
	_ = w
}
