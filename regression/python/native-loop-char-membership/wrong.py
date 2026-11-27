s = nondet_string(3)
n = 0
for ch in s:
    if ch in "é€x":
        n += 1
__CPROVER_assume(s[0] == "é" and s[1] == "y" and s[2] == "€")
assert n == 3
