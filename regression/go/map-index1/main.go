package main

import "cprover"

func main() {
	// Integer keys: with --go-map-index, found through the index.
	m := map[int64]int{}
	for i := 0; i < 3; i++ {
		m[cprover.Nondet[int64]()] = i
	}
	k := cprover.Nondet[int64]()
	v, ok := m[k]
	if ok {
		cprover.Assert(v >= 0 && v < 3, "value in range")
	}
	m[k] = 7
	cprover.Assert(m[k] == 7, "updated")
	delete(m, k)
	_, ok = m[k]
	cprover.Assert(!ok, "deleted")
	cprover.Assert(len(m) <= 3, "at most 3 entries")
	n := 0
	for key, value := range m {
		cprover.Assert(m[key] == value, "range sees the entries")
		n++
	}
	cprover.Assert(n == len(m), "range visits all")
	clear(m)
	_, ok = m[k]
	cprover.Assert(!ok && len(m) == 0, "cleared")

	// Boolean keys, from a literal.
	b := map[bool]string{true: "yes", false: "no"}
	cprover.Assert(b[cprover.Nondet[bool]()] != "", "both present")
	delete(b, true)
	cprover.Assert(b[false] == "no" && len(b) == 1, "false stays")
	cprover.Assert(b[true] == "yes", "true is gone") // fails
}
