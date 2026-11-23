# A nondet_*() call is one value, also where an operator or builtin uses its
# operand more than once.
r = nondet_int() % 10
assert 0 <= r and r < 10
q = nondet_int() % -3
assert -3 < q and q <= 0
hi = max(nondet_int(), 2)
assert hi >= 2
lo = min(nondet_int(), 9)
assert lo <= 9
dm = divmod(nondet_int(), 4)
assert 0 <= dm[1] and dm[1] < 4
pair = [nondet_int() % 3 for _ in range(2)]
same = pair[0] == pair[1]
assert same
