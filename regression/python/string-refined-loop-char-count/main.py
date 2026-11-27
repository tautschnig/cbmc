s = nondet_string(4)
__CPROVER_assume(s[0] == "é" and s[1] == "a" and s[2] == "€" and s[3] == "😀")
n = 0
k = 0
for ch in s:
    k += 1
    if ch == "a":
        continue
    n += 1
assert k == 4 and n == 3
