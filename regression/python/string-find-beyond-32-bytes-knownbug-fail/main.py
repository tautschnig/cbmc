t = nondet_string(1)
__CPROVER_assume(t == "a")
s = "€" * 11 + t
assert s.find("a") == 33
