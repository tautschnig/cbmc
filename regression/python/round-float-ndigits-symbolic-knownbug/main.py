def g(x: float) -> float:
    return round(x, 2)


assert g(3.14159) == 3.14
assert g(2.675) == 2.67
