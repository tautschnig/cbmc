__assert_k = nondet_int()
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
assert __assert_k != 0 or not (err.args == ("x",))
assert __assert_k != 1 or not (len(err.args) == 1)
assert __assert_k != 2 or not (err.args[0] == "x")
assert __assert_k != 3 or not (err.args != ("y",))
assert __assert_k != 4 or not (ValueError().args == ())
k = nondet_int()
__CPROVER_assume(k >= 1 and k <= 4)
try:
    work(k)
except ValueError as e:
    assert __assert_k != 5 or not (k == 1)
    assert __assert_k != 6 or not (e.args == ("bad", 3))
    assert __assert_k != 7 or not (e.args[1] == 3)
except AppError as e:
    assert __assert_k != 8 or not (k == 2)
    assert __assert_k != 9 or not (e.args == ("five", 5))
    assert __assert_k != 10 or not (len(e.args) == 2)
except LookupError as e:
    assert __assert_k != 11 or not (e.args[0] == "key")
except RuntimeError as e:
    assert __assert_k != 12 or not (len(e.args) == 0)
