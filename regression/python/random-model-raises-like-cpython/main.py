import random
from random import randint

n = 0
try:
    randint(3, 1)
except ValueError:
    n += 1
try:
    random.randrange(0)
except ValueError:
    n += 1
try:
    random.randrange(0, 10, 0)
except ValueError:
    n += 1
try:
    random.randrange(1.5)
except TypeError:
    n += 1
try:
    random.choice([])
except IndexError:
    n += 1
try:
    random.sample([1, 2], 3)
except ValueError:
    n += 1
try:
    random.sample({1, 2}, 1)
except TypeError:
    n += 1
try:
    random.choices([1, 2], [1])
except ValueError:
    n += 1
try:
    random.expovariate(0)
except ZeroDivisionError:
    n += 1
try:
    random.gammavariate(-1.0, 1.0)
except ValueError:
    n += 1
assert n == 10
