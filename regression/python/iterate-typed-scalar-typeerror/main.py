x = 5
ok = 0
try:
    for c in x:
        pass
except TypeError:
    ok = 1
assert ok == 1
