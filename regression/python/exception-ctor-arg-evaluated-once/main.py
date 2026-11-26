def note(log: list[int]) -> str:
    log.append(1)
    return "m"


log: list[int] = []
try:
    raise ValueError(note(log))
except ValueError as e:
    assert str(e) == "m"
    assert e.args == ("m",)
assert len(log) == 1
err = KeyError(note(log))
assert len(log) == 2
