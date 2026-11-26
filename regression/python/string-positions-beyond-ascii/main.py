s = nondet_string(5)
__CPROVER_assume(s[0] == "é" and s[1] == "a" and s[2] == "€" and s[3] == "a" and s[4] == "z")
assert s.find("a") == 1
assert s.rfind("a") == 3
assert s.find("a", 2) == 3
assert s.find("a", 2, 3) == -1
assert s.index("€") == 2
assert s.rindex("a", 0, 3) == 1
assert s.find("€a") == 2
assert s.find("q") == -1
assert s[1:3] == "a€"
assert s[-2:] == "az"
assert s[:1] == "é"
assert len(s[2:]) == 3
t = s[2:4]
assert t.find("a") == 1
