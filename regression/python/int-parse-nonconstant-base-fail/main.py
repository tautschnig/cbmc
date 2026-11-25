b = nondet_int()
__CPROVER_assume(b == 16 or b == 10)
s = nondet_string(2)
__CPROVER_assume(s == "10")
assert int(s, b) == 10
