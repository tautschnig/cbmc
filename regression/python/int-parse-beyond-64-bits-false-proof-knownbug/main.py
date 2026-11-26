word = nondet_string(16)
for c in word:
    __CPROVER_assume(c in "0123456789abcdef")
value = int(word, 16)
assert value <= 0x7fffffffffffffff
