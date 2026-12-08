from lib1 import *
import lib2

assert chk([3, 3]) == 3
assert chk([3, 4]) == -2
assert N == 4
df = {"N": ["x", "y"], "I": [1, 2]}
assert lib2.first(df) == "x"
