// A map allocated on one of two paths (with arrays of different, path-
// dependent sizes) is merged after the branch: goto-symex simplified the
// array size in the type of the merged symbol with the value set, but not
// in the type of the value assigned to it, and value_sett::assign failed
// an invariant ("types should match").
package main

import "cprover"

func parse(limit int) (map[string][]string, bool) {
	m := make(map[string][]string)
	if limit < 1 {
		return m, false
	}
	m["name"] = append(m["name"], "al")
	return m, true
}

func main() {
	var pf map[string][]string
	vs, ok := parse(cprover.Nondet[int]())
	if ok {
		pf = vs
	}
	if pf == nil {
		pf = make(map[string][]string)
	}
	form := make(map[string][]string)
	for k, v := range pf {
		form[k] = append(form[k], v...)
	}
	cprover.Assert(len(form) <= 1, "copy")
}
