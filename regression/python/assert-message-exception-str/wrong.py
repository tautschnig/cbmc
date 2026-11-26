__assert_k = nondet_int()
def check_const(x: int) -> None:
    assert x == 1, "bad x"


def check_fmt(x: int) -> None:
    assert x == 1, f"bad {x}"


def note(log: list[int]) -> str:
    log.append(1)
    return "m"


def check_call(x: int, log: list[int]) -> None:
    assert x < 10, note(log)


s = ""
try:
    check_const(2)
except AssertionError as e:
    s = str(e)
assert __assert_k != 0 or not (s == "bad x")
t = "?"
try:
    check_fmt(2)
except AssertionError as e:
    t = str(e)
assert __assert_k != 1 or not (t == "bad 2")
log: list[int] = []
check_call(3, log)
assert __assert_k != 2 or not (len(log) == 0)
try:
    check_call(12, log)
except AssertionError as e:
    assert __assert_k != 3 or not (str(e) == "m")
assert __assert_k != 4 or not (len(log) == 1)
