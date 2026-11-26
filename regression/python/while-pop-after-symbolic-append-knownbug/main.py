SLOTS = 16
bins = [[] for i in range(SLOTS)]


def drain() -> int:
    taken = 0
    for b in range(SLOTS):
        while bins[b]:
            bins[b].pop(0)
            taken += 1
    return taken


k = nondet_int()
__CPROVER_assume(k >= 0 and k < SLOTS)
bins[k].append(7)
assert drain() == 1
