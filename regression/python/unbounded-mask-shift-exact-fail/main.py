# PLR 6.8/6.9 under --python-unbounded-ints: x & (2**k - 1) is x % 2**k,
# x & -(2**k) is x - x % 2**k, x >> k is floor division by 2**k, for every
# x (negative and beyond 64 bits included).
a = nondet_int()
__CPROVER_assume(a >= -(1 << 80) and a <= (1 << 80))
lo = a & 0xff
hi = a >> 8
assert 0 <= lo and lo <= 255
assert (hi << 8) + lo == a + 1
assert (a & -256) == a - lo
m = a & 0x3c
assert 0 <= m and m <= 60 and m % 4 == 0
if a < 0:
    assert hi < 0
b = -(1 << 70) - 3
assert (b >> 1) == -(1 << 69) - 2
assert (b & 7) == 5
