s = nondet_string(4)
__CPROVER_assume(s[0] == "é" and s[1] == "x" and s[2] == "€")
assert len(s) == 3 or len(s) == 4
assert s[1] == "x" and s[0] != "x"
