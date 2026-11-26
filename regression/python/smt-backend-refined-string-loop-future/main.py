s = nondet_string(16)
for ch in s:
    __CPROVER_assume(ch in "0123456789abcdef")
assert len(s) == 16
