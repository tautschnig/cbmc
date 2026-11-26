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


assert __assert_k != 0 or not (run(1) == "seven:7")
assert __assert_k != 1 or not (run(2) == "fatal!:9")
assert __assert_k != 2 or not (run(3) == "'key'")
assert __assert_k != 3 or not (run(0) == "none")
errs = [ValueError("a"), KeyError("b")]
assert __assert_k != 4 or not (isinstance(errs[1], LookupError) and not isinstance(errs[0], LookupError))
assert __assert_k != 5 or not (str(errs[0]) == "a" and str(errs[1]) == "'b'")
saved = None
try:
    raise Fatal(1, "x")
except Exception as e:
    saved = e
caught = ""
try:
    raise saved
except Fatal as f:
    caught = str(f)
assert __assert_k != 6 or not (caught == "fatal!")
try:
    raise ValueError("first")
except ValueError as e:
    try:
        raise KeyError("second")
    except KeyError as e:
        inner = str(e)
assert __assert_k != 7 or not (inner == "'second'")
assert __assert_k != 8 or not (str(ValueError()) == "" and str(ValueError(1, "a")) == "(1, 'a')")
