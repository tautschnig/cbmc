x = input()
if x == 'a':
    s = {''}
else:
    s = {x, 'a'}
    assert len(s) == 2
    assert x in s
c = {y for y in ['a', 'a']}
d = {y + '' for y in ['', '', 'a']}
assert not len(d) == 2
