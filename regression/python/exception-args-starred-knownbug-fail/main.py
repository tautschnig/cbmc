parts = ("bad", 3)
e = ValueError(*parts)
assert e.args == ("bad",)
