from typing import List


class Box:
    def __len__(self):
        return 3


def box() -> List[int]:
    return Box()


def seven() -> int:
    return [7]


def pair(c) -> List[int]:
    if c:
        return [1, 2]
    return (1, 2)


assert len(box()) == 0
x = seven()
assert x[0] == 7
assert len(x) == 1
assert pair(True) == [1, 2]
assert pair(False)[1] == 2
