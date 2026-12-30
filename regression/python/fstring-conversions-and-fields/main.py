x = "ab"
assert f"{'a'!r}" == "'a'"
assert f"{x!r}" == "'ab'"
assert f"{x!s:>4}" == "  ab"
assert f"{'a'!a}" == "'a'"
assert f"{None}" == "None"
assert f"{'é'}" == "é"
assert f"{'é':>3}" == "  é"
assert repr("it's") == '"it\'s"'
assert repr(5) == "5"
assert ascii("a") == "'a'"
xs = [1]
ok = False
try:
    s = f"{[1]}{xs[9]}"
except IndexError:
    ok = True
assert ok
