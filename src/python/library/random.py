"""
Verification model of the `random` module (CPython 3.12, Lib/random.py).

The functions follow CPython's code over two nondet primitives,
`_randbelow(n)` (any int in [0, n)) and `random()` (any float in
[0.0, 1.0)), so that every value and every exception CPython can produce
is a behaviour of the model: the same checks (ValueError for an empty
range, IndexError for an empty sequence, TypeError for a non-integer
bound), the same arithmetic (uniform is a + (b - a) * random()), and the
same selection algorithms (shuffle is Fisher-Yates, sample draws k
distinct positions). Continuous distributions whose CPython code needs
transcendental functions are nondet floats constrained only by facts
that hold for every input (the sign of expovariate, the range of
betavariate), with the parameter checks CPython makes.
"""
import math


def _randbelow(n: int) -> int:
    """Random._randbelow(n): an int in [0, n); callers ensure n > 0."""
    k: int = nondet_int()
    __ESBMC_assume(k >= 0 and k < n)
    return k


def _index(x):
    """operator.index for the bounds of randrange."""
    if not isinstance(x, int):
        raise TypeError("'%s' object cannot be interpreted as an integer")
    return x


def _random() -> float:
    """Random.random(): a float in [0.0, 1.0). The functions below call
    it by this name: `import random` binds the name random to the module
    in the program's namespace, which the converter's function names
    share."""
    f: float = nondet_float()
    __ESBMC_assume(f >= 0.0 and f < 1.0)
    return f


def random() -> float:
    """random.random() (the converter lowers `random.random()` itself,
    to the same value set)."""
    return _random()


def uniform(a, b):
    """random.uniform(a, b): a + (b - a) * _random(), as CPython computes
    it (b may or may not be reached; a > b is allowed)."""
    return a + (b - a) * _random()


def triangular(low=0.0, high=1.0, mode=None):
    u = _random()
    try:
        c = 0.5 if mode is None else (mode - low) / (high - low)
    except ZeroDivisionError:
        return low
    if u > c:
        u = 1.0 - u
        c = 1.0 - c
        low, high = high, low
    return low + (high - low) * math.sqrt(u * c)


def randrange(start, stop=None, step=1) -> int:
    istart = _index(start)
    if stop is None:
        if step != 1:
            raise TypeError("Missing a non-None stop argument")
        if istart > 0:
            return _randbelow(istart)
        raise ValueError("empty range for randrange()")
    istop = _index(stop)
    width = istop - istart
    istep = _index(step)
    if istep == 1:
        if width > 0:
            return istart + _randbelow(width)
        raise ValueError("empty range in randrange()")
    if istep > 0:
        n = (width + istep - 1) // istep
    elif istep < 0:
        n = (width + istep + 1) // istep
    else:
        raise ValueError("zero step for randrange()")
    if n <= 0:
        raise ValueError("empty range in randrange()")
    return istart + istep * _randbelow(n)


def randint(a, b) -> int:
    """random.randint(a, b): randrange(a, b + 1)."""
    return randrange(a, b + 1)


def getrandbits(k: int) -> int:
    """random.getrandbits(k): an int in [0, 2**k); ValueError for k < 0.

    The converter intercepts `random.getrandbits(k)` for a constant k;
    this body is the fallback (no upper bound for a symbolic k)."""
    if k < 0:
        raise ValueError("number of bits must be non-negative")
    if k == 0:
        return 0
    n: int = nondet_int()
    __ESBMC_assume(n >= 0)
    return n


def choice(seq):
    if not len(seq):
        raise IndexError("Cannot choose from an empty sequence")
    return seq[_randbelow(len(seq))]


def choices(population, weights=None, *, cum_weights=None, k=1):
    """random.choices: k picks with replacement. With weights, any index
    of the population is a possible pick (CPython never picks an index
    of zero weight; the model may)."""
    n = len(population)
    if cum_weights is None:
        if weights is None:
            if not isinstance(k, int):
                raise TypeError("'float' object cannot be interpreted as an integer")
            result = []
            for i in range(k):
                result.append(population[_randbelow(n) if n > 0 else 0])
            return result
        cum_weights = list(weights)
    elif weights is not None:
        raise TypeError("Cannot specify both weights and cumulative weights")
    if len(cum_weights) != n:
        raise ValueError("The number of weights does not match the population")
    if not isinstance(k, int):
        raise TypeError("'float' object cannot be interpreted as an integer")
    result = []
    for i in range(k):
        result.append(population[_randbelow(n)])
    return result


def sample(population, k, *, counts=None):
    # (a frozenset is a set in the model)
    if isinstance(population, (set, dict)):
        raise TypeError("Population must be a sequence.  "
                        "For dicts or sets, use sorted(d).")
    n = len(population)
    if counts is not None:
        if len(counts) != n:
            raise ValueError("The number of counts does not match the population")
        expanded = []
        for i in range(n):
            for _ in range(counts[i]):
                expanded.append(population[i])
        if len(expanded) <= 0:
            raise ValueError("Total of counts must be greater than zero")
        return sample(expanded, k)
    if not 0 <= k <= n:
        raise ValueError("Sample larger than population or is negative")
    result = []
    pool = list(population)
    for i in range(k):
        j = _randbelow(n - i)
        result.append(pool[j])
        pool[j] = pool[n - i - 1]
    return result


def shuffle(x):
    """random.shuffle(x): Fisher-Yates, in place."""
    for i in reversed(range(1, len(x))):
        j = _randbelow(i + 1)
        x[i], x[j] = x[j], x[i]


def gauss(mu=0.0, sigma=1.0) -> float:
    """mu + z * sigma: any float (nan and inf for such parameters)."""
    return nondet_float()


def normalvariate(mu=0.0, sigma=1.0) -> float:
    return nondet_float()


def lognormvariate(mu, sigma) -> float:
    """exp(normalvariate(mu, sigma)): never negative (0.0 on underflow,
    nan for nan parameters)."""
    f: float = nondet_float()
    __ESBMC_assume(not (f < 0.0))
    return f


def expovariate(lambd=1.0) -> float:
    """-log(1.0 - random()) / lambd: ZeroDivisionError for lambd == 0;
    the sign of lambd otherwise (-log of a value in (0, 1] is >= 0)."""
    if lambd == 0:
        raise ZeroDivisionError("float division by zero")
    f: float = nondet_float()
    if lambd > 0:
        __ESBMC_assume(f >= 0.0)
    elif lambd < 0:
        __ESBMC_assume(f <= 0.0)
    return f


def vonmisesvariate(mu, kappa) -> float:
    """An angle in [0, 2*pi] (a remainder modulo 2*pi), for a finite
    mu; 2*pi*random() when kappa <= 1e-6."""
    if kappa <= 1e-6:
        return 6.283185307179586 * _random()
    f: float = nondet_float()
    if mu - mu == 0.0:
        __ESBMC_assume(f >= 0.0 and f <= 6.283185307179586)
    return f


def gammavariate(alpha, beta) -> float:
    """ValueError unless alpha > 0 and beta > 0 (nan passes the check);
    never negative for non-nan parameters (0.0 on underflow, inf on
    overflow)."""
    if alpha <= 0.0 or beta <= 0.0:
        raise ValueError("gammavariate: alpha and beta must be > 0.0")
    f: float = nondet_float()
    if alpha == alpha and beta == beta:
        __ESBMC_assume(f >= 0.0)
    return f


def betavariate(alpha, beta) -> float:
    """y / (y + gammavariate(beta, 1.0)) for y = gammavariate(alpha, 1.0),
    0.0 when y is 0.0: in [0.0, 1.0] unless a parameter is nan or huge
    (inf / inf)."""
    y = gammavariate(alpha, 1.0)
    if y:
        z = gammavariate(beta, 1.0)
        f: float = nondet_float()
        if alpha < 1e300 and beta < 1e300:
            __ESBMC_assume(f >= 0.0 and f <= 1.0)
        return f
    return 0.0


def paretovariate(alpha) -> float:
    """(1.0 - random()) ** (-1.0 / alpha): ZeroDivisionError for
    alpha == 0; >= 1.0 for alpha > 0 (OverflowError possible for a small
    alpha), in [0.0, 1.0] for alpha < 0."""
    if alpha == 0:
        raise ZeroDivisionError("float division by zero")
    f: float = nondet_float()
    if alpha > 0:
        if alpha < 0.0519 and nondet_bool():
            raise OverflowError("Numerical result out of range")
        __ESBMC_assume(f >= 1.0)
    elif alpha < 0:
        __ESBMC_assume(f >= 0.0 and f <= 1.0)
    return f


def weibullvariate(alpha, beta) -> float:
    """alpha * (-log(1.0 - random())) ** (1.0 / beta): ZeroDivisionError
    for beta == 0 (and possible for beta < 0, at random() == 0.0);
    OverflowError possible for a small |beta|."""
    if beta == 0:
        raise ZeroDivisionError("float division by zero")
    if beta < 0 and nondet_bool():
        raise ZeroDivisionError("0.0 cannot be raised to a negative power")
    if beta > -0.2 and beta < 0.2 and nondet_bool():
        raise OverflowError("Numerical result out of range")
    return nondet_float()


def binomialvariate(n=1, p=0.5) -> int:
    """An int in [0, n], with CPython's parameter checks."""
    if n < 0:
        raise ValueError("n must be non-negative")
    if p <= 0.0 or p >= 1.0:
        if p == 0.0:
            return 0
        if p == 1.0:
            return n
        raise ValueError("p must be in the range 0.0 <= p <= 1.0")
    k: int = nondet_int()
    __ESBMC_assume(k >= 0 and k <= n)
    return k


def seed(a=None, version: int = 2):
    return None


def getstate():
    return (3, (0,), None)


def setstate(state):
    return None


class Random:
    def __init__(self, x=None):
        pass

    def seed(self, a=None, version: int = 2):
        return None

    def random(self) -> float:
        return _random()

    def uniform(self, a, b):
        return uniform(a, b)

    def triangular(self, low=0.0, high=1.0, mode=None):
        return triangular(low, high, mode)

    def randint(self, a, b) -> int:
        return randint(a, b)

    def randrange(self, start, stop=None, step=1) -> int:
        return randrange(start, stop, step)

    def getrandbits(self, k: int) -> int:
        return getrandbits(k)

    def choice(self, seq):
        return choice(seq)

    def choices(self, population, weights=None, *, cum_weights=None, k=1):
        return choices(population, weights, cum_weights=cum_weights, k=k)

    def shuffle(self, x):
        return shuffle(x)

    def sample(self, population, k, *, counts=None):
        return sample(population, k, counts=counts)

    def gauss(self, mu=0.0, sigma=1.0) -> float:
        return gauss(mu, sigma)

    def normalvariate(self, mu=0.0, sigma=1.0) -> float:
        return normalvariate(mu, sigma)

    def lognormvariate(self, mu, sigma) -> float:
        return lognormvariate(mu, sigma)

    def expovariate(self, lambd=1.0) -> float:
        return expovariate(lambd)

    def vonmisesvariate(self, mu, kappa) -> float:
        return vonmisesvariate(mu, kappa)

    def gammavariate(self, alpha, beta) -> float:
        return gammavariate(alpha, beta)

    def betavariate(self, alpha, beta) -> float:
        return betavariate(alpha, beta)

    def paretovariate(self, alpha) -> float:
        return paretovariate(alpha)

    def weibullvariate(self, alpha, beta) -> float:
        return weibullvariate(alpha, beta)

    def binomialvariate(self, n=1, p=0.5) -> int:
        return binomialvariate(n, p)

    def getstate(self):
        return getstate()

    def setstate(self, state):
        return None


class SystemRandom(Random):
    pass
