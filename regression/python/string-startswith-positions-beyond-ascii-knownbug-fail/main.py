s = nondet_string(3)
__CPROVER_assume(s[0] == "é" and s[1] == "a" and s[2] == "b")
assert s.startswith("b", 1)
