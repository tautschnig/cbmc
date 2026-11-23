# The length of a constant str read from a container is a constant during
# symbolic execution, so a loop it bounds is unwound exactly that often.
cols = {'K': ['0x0003zz']}
s = cols['K'][0]
n = len(s)
k = 0
while k < n:
    k = k + 1
assert k == 8
