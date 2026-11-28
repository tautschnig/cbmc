from itertools import count
found = False
for x in count():
    if x == 20:
        found = True
        break
assert not found
