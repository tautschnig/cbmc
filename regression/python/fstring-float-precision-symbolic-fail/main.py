def g(x: float) -> str:
    return f"{x:.2f}"


assert not (g(3.14159) == "3.14")
