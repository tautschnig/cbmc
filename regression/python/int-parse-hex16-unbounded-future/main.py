s = nondet_string(16)
for ch in s:
    __CPROVER_assume(ch in "0123456789abcdef")
a = int(s, 16)
assert a >= 0
assert a < (1 << 64)
assert (a & 0xf) == int(s[15], 16)
