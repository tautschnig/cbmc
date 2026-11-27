s = nondet_string(3)
__CPROVER_assume(s[0] == "é" and s[1] == "a" and s[2] == "b")
assert s.startswith("a", 1) and s.endswith("a", 0, 2)
