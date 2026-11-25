def parse(word: str) -> int:
    return int(word[2:], 16)


n = parse("0x10")
total = 0
for i in range(n):
    total += 1
assert total == 16
assert parse("0x-8000000000000000") == -0x7fffffffffffffff - 1
