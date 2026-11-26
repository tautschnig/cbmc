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


assert run(1) == "seven:7"
assert run(2) == "fatal!:9"
assert run(3) == "'key'"
assert run(0) == "none"
errs = [ValueError("a"), KeyError("b")]
assert isinstance(errs[1], LookupError) and not isinstance(errs[0], LookupError)
assert str(errs[0]) == "a" and str(errs[1]) == "'b'"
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
assert caught == "fatal!"
try:
    raise ValueError("first")
except ValueError as e:
    try:
        raise KeyError("second")
    except KeyError as e:
        inner = str(e)
assert inner == "'second'"
assert str(ValueError()) == "" and str(ValueError(1, "a")) == "(1, 'a')"
