# Indexing a str that may hold characters beyond ASCII.
s = nondet_string(3)
k = nondet_int()
__CPROVER_assume(0 <= k and k < 3)
__CPROVER_assume(s[k] == "€")
assert "€" not in s

h = nondet_string(1)
__CPROVER_assume(h[0] in "0123456789abcdef")
a = int(h, 16)
assert 0 <= a and a < 16

t = nondet_string(2)
__CPROVER_assume(t[0] == "é" and t[-1] == "x")
assert t == "éx"
