"""Identical inputs to the benchmark drivers. The emitted runner checks every word."""
import sys
code = {"sum": [0x482480017fff8000, 1], "fib": [0x48307ffe7fff8000],
        "mul": [0x48507ffe7fff8000]}[sys.argv[1]] * 64
p = 2**251 + 17 * 2**192 + 1
for word in code + [0x010780017fff7fff, p - len(code)]:
    print(hex(word))
