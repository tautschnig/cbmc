def later(n: int) -> int:
    return n + 1


class K:
    def m(self, n: int) -> int:
        return later(n) + after(n)


def after(n: int) -> int:
    return 10 * n


assert K().m(1) != 12
