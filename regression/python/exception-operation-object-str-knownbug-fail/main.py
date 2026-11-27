d = {"a": 1}
k = "b"
msg = ""
try:
    d[k]
except KeyError as e:
    msg = str(e)
assert msg == "b"
