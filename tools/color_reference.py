#!/usr/bin/env python3
"""Independent double-precision reference for the ST 428-1 colour pipeline.

Generates the golden X'Y'Z' code values used in tests/unit/test_color.cpp.
Prints each value with its unrounded code value so cases that sit close to a
.5 rounding boundary (where float32 and float64 may disagree) are visible.

Usage: python3 -I tools/color_reference.py
"""

L = 48.0
NORM = 52.37

D65 = (0.3127, 0.3290)
DCI_W = (0.314, 0.351)
REC709 = ((0.640, 0.330), (0.300, 0.600), (0.150, 0.060), D65)
P3D65 = ((0.680, 0.320), (0.265, 0.690), (0.150, 0.060), D65)
P3DCI = ((0.680, 0.320), (0.265, 0.690), (0.150, 0.060), DCI_W)


def mat_mul(a, b):
    return [[sum(a[i][k] * b[k][j] for k in range(3)) for j in range(3)] for i in range(3)]


def mat_vec(m, v):
    return [sum(m[i][k] * v[k] for k in range(3)) for i in range(3)]


def inv(m):
    (a, b, c), (d, e, f), (g, h, i) = m
    A, B, C = e * i - f * h, -(d * i - f * g), d * h - e * g
    det = a * A + b * B + c * C
    return [[A / det, -(b * i - c * h) / det, (b * f - c * e) / det],
            [B / det, (a * i - c * g) / det, -(a * f - c * d) / det],
            [C / det, -(a * h - b * g) / det, (a * e - b * d) / det]]


def white_xyz(w):
    x, y = w
    return [x / y, 1.0, (1 - x - y) / y]


def npm(cs):
    r, g, b, w = cs
    p = [[r[0], g[0], b[0]], [r[1], g[1], b[1]],
         [1 - r[0] - r[1], 1 - g[0] - g[1], 1 - b[0] - b[1]]]
    s = mat_vec(inv(p), white_xyz(w))
    return [[p[i][j] * s[j] for j in range(3)] for i in range(3)]


BRADFORD = [[0.8951, 0.2664, -0.1614], [-0.7502, 1.7135, 0.0367], [0.0389, -0.0685, 1.0296]]


def bradford(src, dst):
    s = mat_vec(BRADFORD, white_xyz(src))
    d = mat_vec(BRADFORD, white_xyz(dst))
    scale = [[d[0] / s[0], 0, 0], [0, d[1] / s[1], 0], [0, 0, d[2] / s[2]]]
    return mat_mul(inv(BRADFORD), mat_mul(scale, BRADFORD))


def encode(v):
    v = L * v / NORM
    if v <= 0:
        return 0, 0.0
    if v >= 1:
        return 4095, 4095.0
    raw = 4095 * v ** (1 / 2.6)
    return int(raw + 0.5), raw


def pixel(cs, gamma, rgb, adapt=False):
    m = npm(cs)
    if adapt:
        m = mat_mul(bradford(cs[3], DCI_W), m)
    lin = [max(c, 0.0) ** gamma for c in rgb]
    return [encode(v) for v in mat_vec(m, lin)]


CASES = [
    ("rec709 white", REC709, 2.4, (1, 1, 1), False),
    ("rec709 black", REC709, 2.4, (0, 0, 0), False),
    ("rec709 grey 0.5", REC709, 2.4, (0.5, 0.5, 0.5), False),
    ("rec709 red", REC709, 2.4, (1, 0, 0), False),
    ("rec709 green", REC709, 2.4, (0, 1, 0), False),
    ("rec709 blue", REC709, 2.4, (0, 0, 1), False),
    ("rec709 white bradford", REC709, 2.4, (1, 1, 1), True),
    ("p3d65 white", P3D65, 2.6, (1, 1, 1), False),
    ("p3dci white", P3DCI, 2.6, (1, 1, 1), False),
    ("p3dci red", P3DCI, 2.6, (1, 0, 0), False),
]

if __name__ == "__main__":
    print("rec709 NPM:")
    for row in npm(REC709):
        print("  ", ["%.7f" % v for v in row])
    for name, cs, g, rgb, adapt in CASES:
        vals = pixel(cs, g, rgb, adapt)
        print("%-24s %s   raw %s" % (name, [v[0] for v in vals], ["%.3f" % v[1] for v in vals]))
