"""Expected L x M for tests/sim/main/test_main_rbswap.c, computed independently of the C code: exact rational
product, rounded half up, then each row's sum forced to the exact row sum via its largest entry."""
from fractions import Fraction as Fr
import math
cam = [0xB5, -0x1C, -0x19, -0x1C, 0xC0, -0x24, 0x01, -0x44, 0xC3]
looks = {
    "teal": [4561, 681, -1146, -25, 3785, 336, -1119, 1069, 4146],
    "monored": [2457, 1516, 123, 2457, 1516, 123, 2457, 1516, 123],
    "portra": [4159, 306, -217, 89, 3916, 80, -579, 738, 3599],
}
def rnd(x):  # half up
    return math.floor(x + Fr(1, 2))
for name, L in looks.items():
    out = []
    for r in range(3):
        row = [rnd(Fr(sum(L[3*r+k]*cam[3*k+c] for k in range(3)), 4096)) for c in range(3)]
        want = rnd(Fr(sum(L[3*r+k]*sum(cam[3*k:3*k+3]) for k in range(3)), 4096))
        big = max(range(3), key=lambda c: (abs(row[c]), -c))
        row[big] += want - sum(row)
        out += row
    print(name, out, [sum(out[i:i+3]) for i in (0,3,6)])
