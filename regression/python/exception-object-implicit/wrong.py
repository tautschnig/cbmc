__assert_k = nondet_int()
class AppError(Exception):
    def __init__(self, code: int, text: str) -> None:
        super().__init__(text)
        self.code = code


class Fatal(AppError):
    def __str__(self) -> str:
        return "fatal!"


def work(k: int) -> int:
    if k == 1:
        raise AppError(7, "seven")
    if k == 2:
        raise Fatal(9, "nine")
    if k == 3:
        raise KeyError("key")
    return 0


def run(k: int) -> str:
    try:
        work(k)
    except AppError as e:
        return str(e) + ":" + str(e.code)
    except LookupError as e:
        return str(e)
    return "none"



k = nondet_int()
r = run(k)
assert __assert_k != 0 or not ((r == "seven:7") == (k == 1))
assert __assert_k != 1 or not ((r == "fatal!:9") == (k == 2))
assert __assert_k != 2 or not ((r == "'key'") == (k == 3))
xs = [1, 2]
msg = "?"
try:
    v = xs[k]
except IndexError as e:
    msg = str(e)
    tagged = isinstance(e, LookupError) and not isinstance(e, KeyError)
    assert __assert_k != 3 or not (tagged)
assert __assert_k != 4 or not (msg == "?" or k < -2 or k > 1)
