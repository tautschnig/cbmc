s = nondet_string(16)
for ch in s:
    __CPROVER_assume(ch in "0123456789abcdef")
a = int(s, 16)
assert a >= 0
assert len(s) == 16
