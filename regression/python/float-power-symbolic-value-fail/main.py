def g(x: float, y: float) -> float:
    return x ** y


assert not (g(4.0, 0.5) == 2.0)
