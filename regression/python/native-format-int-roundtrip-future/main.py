v = nondet_int()
__CPROVER_assume(v >= 0)
s = format(v, "016x")
assert len(s) == 16
assert int(s, 16) == v
