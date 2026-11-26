s = nondet_string(2)
__CPROVER_assume(s.startswith("é"))
t = s[1:]
assert len(t) == 1
assert t != ""
u = nondet_string(1)
assert len(u[0:1]) == 1
assert u.find(u) == 0
