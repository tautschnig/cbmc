s = nondet_string(4)
__CPROVER_assume(s == "-7fA")
assert int(s, 16) == -2042
t = nondet_string(17)
__CPROVER_assume(t == "+0000000000000010")
assert int(t, 16) == 16
u = nondet_string(16)
__CPROVER_assume(u[0] == "f")
v = int(u, 16)
x = nondet_string(2)
__CPROVER_assume(x == "11")
assert int(x, 2) == 3 and int(x, 36) == 37
