s = nondet_string(2)
__CPROVER_assume(s == "10")
assert int(s, 16) == 10
