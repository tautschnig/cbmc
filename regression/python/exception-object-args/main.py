class AppError(Exception):
    def __init__(self, code: int, text: str) -> None:
        super().__init__(text, code)
        self.code = code


def work(k: int) -> None:
    if k == 1:
        raise ValueError("bad", 3)
    if k == 2:
        raise AppError(5, "five")
    if k == 3:
        raise KeyError("key")
    if k == 4:
        raise RuntimeError


err = ValueError("x")
assert err.args == ("x",)
assert len(err.args) == 1
assert err.args[0] == "x"
assert err.args != ("y",)
assert ValueError().args == ()
k = nondet_int()
__CPROVER_assume(k >= 1 and k <= 4)
try:
    work(k)
except ValueError as e:
    assert k == 1
    assert e.args == ("bad", 3)
    assert e.args[1] == 3
except AppError as e:
    assert k == 2
    assert e.args == ("five", 5)
    assert len(e.args) == 2
except LookupError as e:
    assert e.args[0] == "key"
except RuntimeError as e:
    assert len(e.args) == 0
