calls = []


def g(v):
    calls.append(1)
    return v


def f(val):
    match val:
        case True:
            return "T"
        case 1:
            return "one"
        case None:
            return "N"
        case "x":
            return "ex"
        case _:
            return "other"


assert f(True) == "T"
assert f(1) == "one"
assert f(1.0) == "one"
assert f(None) == "N"
assert f("x") == "ex"
assert f("y") == "other"
match g("x"):
    case "a":
        r = 1
    case "x" if len(calls) == 1:
        r = 2
    case _:
        r = 3
assert r == 2
assert len(calls) == 1
