def f(d):
    n = 0
    for i in range(len(d["N"])):
        if d["N"][i] != "x":
            continue
        n += d["I"][i]
    return n


df = {"N": ["x", "y"], "I": [1, 2]}
assert f(df) == 1
