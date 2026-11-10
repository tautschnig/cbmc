// Go1.27 §Order_of_evaluation: "when evaluating the operands of an
// expression, assignment, or return statement, all function calls, method
// calls, receive operations, and binary logical operations are evaluated in
// lexical left-to-right order."
package main

import "cprover"

var n int

func g() int { n = n * 2; return n }
func h() int { n = n + 1; return n }
func f(a, b int) int { return a*10 + b }

type S struct{ x int }

func (s S) m(a, b int) int { return s.x + a*10 + b }

func main() {
	// g() = 2, then h() = 3.
	n = 1
	cprover.Assert(f(g(), h()) == 23, "function")
	n = 1
	cprover.Assert(S{100}.m(g(), h()) == 123, "method")
	n = 1
	fs := []func(int, int) int{f}
	cprover.Assert(fs[0](g(), h()) == 23, "function value")
}
