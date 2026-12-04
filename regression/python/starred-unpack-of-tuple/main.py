p = (1, 2, 3, 4)
a, *b, c = p
assert a == 1
assert b == [2, 3]
assert c == 4
*h, z = (5,)
assert h == []
assert z == 5
for first, *rest in [(1, 2, 3)]:
    assert rest == [2, 3]
