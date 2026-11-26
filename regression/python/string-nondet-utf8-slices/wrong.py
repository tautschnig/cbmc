__assert_k = nondet_int()
s = nondet_string(2)
__CPROVER_assume(s.startswith("é"))
t = s[1:]
assert __assert_k != 0 or not (len(t) == 1)
assert __assert_k != 1 or not (t != "")
u = nondet_string(1)
assert __assert_k != 2 or not (len(u[0:1]) == 1)
assert __assert_k != 3 or not (u.find(u) == 0)
