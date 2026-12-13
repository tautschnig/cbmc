# Formerly KNOWNBUG (false proof, ty-010): `f` is annotated `-> str` but
# returns `(1,2,3)[1:]` (a tuple), so CPython's `f().upper()` raises
# AttributeError. The front end trusted the `-> str` annotation; now a return
# annotation does not convert the value (PLR 8.7) and a str method of a tagged
# value that is not a str raises AttributeError.
#
#
#
#
#
#
#
#
#
#
#
def f() -> str:
    return (1, 2, 3)[1:]


f().upper()
