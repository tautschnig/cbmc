def rebind_name() -> None:
    global g
    g = "ab"


s = nondet_string(3)
__CPROVER_assume(s == "a€b")
hits = 0
for c in s:
    if c in "x€yab":
        hits += 1
assert hits == 3
n = 0
for c in s:
    c = c + c
    if c in "aa€€":
        n += 1
assert n == 2
m = 0
for g in s:
    rebind_name()
    if g in "zab":
        m += 1
assert m == 3
k = 0
for c in s:
    if c in "":
        k += 1
assert k == 0
