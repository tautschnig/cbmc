import math


def user():
    return math.floor(2.5)


math.floor = lambda x: 7
assert user() == 7
