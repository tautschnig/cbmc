import helper

r = helper.pick([4], k=3)
assert r == [4, 4, 4]
assert helper.pick([5]) == [5]
