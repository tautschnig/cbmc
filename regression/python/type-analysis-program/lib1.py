N = 4


def chk(xs, msg=""):
    if len(xs) == 0:
        return -1
    for v in xs:
        if v != xs[0]:
            return -2
    return xs[0]
