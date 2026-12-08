def f(val):
    match val:
        case None:
            return "N"
        case _:
            return "other"


assert f("x") == "N"
