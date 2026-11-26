s = nondet_string(16)
for ch in s:
    __CPROVER_assume(ch in "0123456789abcdef")
__CPROVER_assume(s[0] in "01234567")
a = int(s, 16)
assert a >= 0
assert (a & 0xf) == int(s[15], 16)
