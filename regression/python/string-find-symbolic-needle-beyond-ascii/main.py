s = nondet_string(3)
__CPROVER_assume(s[0] == "é" and s[1] == "a" and s[2] == "b")
n = nondet_string(1)
__CPROVER_assume(n == "b" or n == "a")
r = s.find(n)
assert r == 1 or r == 2
assert (r == 2) == (n == "b")
