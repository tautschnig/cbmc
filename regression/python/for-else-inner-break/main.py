hit = False
for x in [1, 2]:
    for y in [3, 4]:
        break
else:
    hit = True
assert hit
w = 0
while w < 2:
    w += 1
    for z in [5]:
        break
else:
    hit = False
assert not hit
