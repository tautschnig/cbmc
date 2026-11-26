word = nondet_string(2)
__CPROVER_assume(word == "1f")
assert int(word, 16) == 30
