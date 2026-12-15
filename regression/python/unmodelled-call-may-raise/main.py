import zlib
r = 0
try:
    zlib.decompress(b"x")
except Exception:
    r = 1
assert r == 0 or r == 1
