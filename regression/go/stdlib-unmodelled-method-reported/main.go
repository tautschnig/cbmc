// Methods of standard-library types without a model are reported, whether
// called directly or through an interface, and calling them fails a
// property; functions that are not called (direct) do not affect
// verification.
package main

import (
	"fmt"
	"text/scanner"
)

func direct() {
	var p scanner.Position
	_ = p.IsValid()
}

func main() {
	var s fmt.Stringer = scanner.Position{}
	_ = s.String()
}
