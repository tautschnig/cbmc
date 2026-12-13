# A comprehension over a possibly empty list whose body may raise: the
# representative row's range holds only for a non-empty list, and the
# program after the comprehension is reached with zero rows.
from typing import List, TypedDict
from typing_extensions import NotRequired


class Row(TypedDict):
    a: int
    b: NotRequired[int]


def fetch() -> List[Row]: ...


xs = fetch()
zs = [r['b'] for r in xs]
assert len(xs) > 0
