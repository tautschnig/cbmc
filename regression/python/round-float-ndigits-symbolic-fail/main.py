def g(x: float) -> float:
    return round(x, 2)


assert not (g(3.14159) == 3.14)
