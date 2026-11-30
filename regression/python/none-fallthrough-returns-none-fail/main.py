def pick(c: bool) -> int:
    if c:
        return 3


class Box:
    def get(self, c: bool) -> int:
        if c:
            return 4

    def touch(self):
        self.seen = True


def flag(c: bool) -> bool:
    if c:
        return True


b = Box()
assert pick(False) is None
assert pick(False) == 3
assert pick(True) == 3
assert b.get(False) is None
assert b.get(True) == 4
assert b.touch() is None
assert flag(False) is None
assert flag(True)
