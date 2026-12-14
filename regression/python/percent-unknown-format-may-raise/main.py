def f(fmt: str, a: int) -> int:
    try:
        s = fmt % (a,)
    except (TypeError, ValueError):
        return 1
    return 0


r = f(nondet_str(), 1)
assert r == 0 or r == 1
