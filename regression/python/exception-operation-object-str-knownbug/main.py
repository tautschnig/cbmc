d = {"a": 1}
k = "b"
msg = ""
n = 0
try:
    d[k]
except KeyError as e:
    msg = str(e)
    n = len(e.args)
assert msg == "'b'" and n == 1
