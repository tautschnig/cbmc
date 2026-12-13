import random
from random import choice, randint

x = random.randrange(10, 0, -2)
assert x != 10
assert x in (10, 8, 6, 4, 2)
assert 1 <= randint(1, 3) <= 3
s = choice(["a", "b"])
assert len(s) == 1
assert random.choice([1, 2]) in (1, 2)
v = [1, 2, 3]
random.shuffle(v)
assert sorted(v) == [1, 2, 3]
p = random.sample([1, 2, 3], 2)
assert len(p) == 2 and p[0] != p[1]
assert len(random.choices([1, 2], k=3)) == 3
u = random.uniform(5.0, 1.0)
assert 1.0 <= u <= 5.0
assert 1.0 <= random.triangular(1.0, 5.0) <= 5.0
assert random.expovariate(-1.0) <= 0.0
assert 0 <= random.Random(7).randrange(3) < 3
