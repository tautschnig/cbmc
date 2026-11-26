s = nondet_string(3)
__CPROVER_assume(s[0] == "é" and s[1] == "x")
assert s.find("x") == 2
