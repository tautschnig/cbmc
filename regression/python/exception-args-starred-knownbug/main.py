parts = ("bad", 3)
e = ValueError(*parts)
assert e.args == ("bad", 3)
assert str(e) == "('bad', 3)"
