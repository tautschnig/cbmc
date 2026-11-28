def build(n: int) -> list:
    return [i for i in range(n)]
xs = build(20)
assert len(xs) == 16
