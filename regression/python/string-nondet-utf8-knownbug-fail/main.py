s = nondet_string(3)
__CPROVER_assume(s.startswith("é€x"))
assert s[2] == "€"
