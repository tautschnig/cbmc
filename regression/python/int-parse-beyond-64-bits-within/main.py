word = nondet_string(16)
for c in word:
    __CPROVER_assume(c in "0123456789abcdef")
__CPROVER_assume(word[0] in "01234567")
value = int(word, 16)
assert value <= 0x7fffffffffffffff and value >= 0
