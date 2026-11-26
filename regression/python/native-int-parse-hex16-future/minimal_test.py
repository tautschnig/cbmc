s = nondet_string(3)
for ch in s:
    __CPROVER_assume(ch in '0123456789abdef')
a = int(s, 16)
assert a >= 0
