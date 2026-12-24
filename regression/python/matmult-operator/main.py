def mat_mult(a: int, b: int) -> int:
    # PLR 6.7: `@` is for matrix multiplication; no built-in type implements
    # it, so `int @ int` raises TypeError
    return a @ b


def aug_mat_mult(x: int) -> int:
    y: int = x
    y @= 5
    return y


k = 0
try:
    mat_mult(3, 4)
except TypeError:
    k = 1
assert k == 1
j = 0
try:
    aug_mat_mult(6)
except TypeError:
    j = 1
assert j == 1
