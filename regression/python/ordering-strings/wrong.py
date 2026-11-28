__assert_k = nondet_int()
import math
a = ["b"]
a.append("a")
s = sorted(a)
assert __assert_k != 0 or not (s[0] == "a" and s[1] == "b")
w = ["bb", "ba"]
w.append("a")
w.sort()
assert __assert_k != 1 or not (w == ["a", "ba", "bb"])
assert __assert_k != 2 or not (sorted(w, reverse=True) == ["bb", "ba", "a"])
assert __assert_k != 3 or not (min(w) == "a" and max(w) == "bb")
t = [(2, "x"), (1, "y")]
t.append((1, "a"))
assert __assert_k != 4 or not (sorted(t) == [(1, "a"), (1, "y"), (2, "x")])
assert __assert_k != 5 or not (min(t) == (1, "a") and max(t) == (2, "x"))
