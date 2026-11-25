s = nondet_string(17)
__CPROVER_assume(s == "-8000000000000000")
assert int(s, 16) == -0x7fffffffffffffff - 1
t = nondet_string(17)
__CPROVER_assume(t == "+7fffffffffffffff")
assert int(t, 16) == 0x7fffffffffffffff
