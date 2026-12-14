def name(i: int) -> str:
    return ("MO", "TU", "WE")[i]


assert name(1) == "TU" and name(-1) == "WE"
assert name(0) == "TU"
