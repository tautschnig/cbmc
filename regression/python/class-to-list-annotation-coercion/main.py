# A return annotation does not convert the value (PLR 8.7, 8.11):
# `return r.get("items", [])` under `-> List[...]` returns the Resp
# instance Resp.get makes, and len() of it raises TypeError: Resp has
# __iter__ but no __len__ (PLR 3.3, 3.3.7), as in CPython. (The converter
# had turned the instance into a list through its __iter__ for library
# stubs of this shape; a stub should return what the library returns.)
from typing import Any, Dict, List


class Resp:
    def get(self, k, default=None):
        return Resp()

    def __iter__(self):
        return iter([])


def fetch() -> Any:
    return Resp()


def lst() -> List[Dict[str, Any]]:
    r: Any = fetch()
    return r.get("items", [])


ms = lst()
assert len(ms) == 0
