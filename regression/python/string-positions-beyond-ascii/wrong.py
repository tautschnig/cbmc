__assert_k = nondet_int()
s = nondet_string(5)
__CPROVER_assume(s[0] == "é" and s[1] == "a" and s[2] == "€" and s[3] == "a" and s[4] == "z")
# The byte positions and byte slices a model counting bytes would give.
assert __assert_k != 0 or s.find("a") == 2
assert __assert_k != 1 or s.rfind("a") == 6
assert __assert_k != 2 or s[1:3] == "\u00a9a"
