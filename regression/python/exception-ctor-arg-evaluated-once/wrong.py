__assert_k = nondet_int()
def note(log: list[int]) -> str:
    log.append(1)
    return "m"


log: list[int] = []
try:
    raise ValueError(note(log))
except ValueError as e:
    assert __assert_k != 0 or not (str(e) == "m")
    assert __assert_k != 1 or not (e.args == ("m",))
assert __assert_k != 2 or not (len(log) == 1)
err = KeyError(note(log))
assert __assert_k != 3 or not (len(log) == 2)
