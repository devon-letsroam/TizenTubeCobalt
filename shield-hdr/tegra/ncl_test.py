#!/usr/bin/env python3
"""Check the BT.2020 non-constant-luminance math in pq.frag without a GPU."""

from fractions import Fraction
from math import floor, lcm
from pathlib import Path
import random
import struct
import sys

shader = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).with_name("pq.frag")
glsl = "".join(shader.read_text().split())
kr, kb = Fraction(2627, 10000), Fraction(593, 10000)
kg = 1 - kr - kb
red, blue = 2 * (1 - kr), 2 * (1 - kb)
green_u, green_v = -kb * blue / kg, -kr * red / kg
rows = ((0, red), (green_u, green_v), (blue, 0))
# A 4:2:0 chroma sample can have sixteenths after two quarter-phase mixes.
def factors(u, v):
    terms = (Fraction(1023, 876), Fraction(1023, 896 * 16) * u, Fraction(1023, 896 * 16) * v)
    d = lcm(*(term.denominator for term in terms))
    return (d, *(int(term * d) for term in terms))

matrix = [factors(*row) for row in rows]
splits = (2, 14, 2)
def column(index):
    return [divmod(row[index], 1 << bits) for row, bits in zip(matrix, splits)]

def high(index):
    def scalar(n):
        return f"uint({n})" if n < 0 else f"{n}u"
    return "uvec3(" + ",".join(scalar(a) for a, _ in column(index)) + ")"

u, v = ([low for _, low in column(i)] for i in (2, 3))
assert all(low == 0 for i in (0, 1) for _, low in column(i))
for term in (f"denominator={high(0)}", f"high=uint(y)*{high(1)}",
             f"high+=uint(u)*{high(2)}", f"high+=uint(v)*{high(3)}",
             f"low=ivec3({v[0]}*v,{u[1]}*u+{v[1]}*v,u)",
             "low>>ivec3(2,14,2)", "low&ivec3(3,16383,3)", "base&1",
             "high-=uvec3(base)*denominator+denominator/2u", "greaterThan(signBits,ivec3(0))",
             f"Y+{float(red)}*C.y", f"Y+{float(blue)}*C.x", "luma*(1023.0/876.0)",
             "delta*(1023.0/896.0)", "roundEven(rgb)", "1.0/2048.0", "chroma*16.0",
             f"Y{float(green_u):.16f}*C.x{float(green_v):.16f}*C.y"):
    assert term in glsl, f"check shader term {term}"

def f32(value):
    return struct.unpack("f", struct.pack("f", value))[0]

def check(y, u, v):
    luma = y - 64
    approx_y = f32(luma * f32(1023 / 876))
    cu, cv = (f32(c * f32(1023 / 896) / 16) for c in (u, v))
    result = []
    for (d, a, b, c), bits, (k1, k2) in zip(matrix, splits, coefficients):
        exact = a * luma + b * u + c * v
        ideal = round(Fraction(exact, d))
        approx = f32(f32(approx_y + f32(cu * k1)) + f32(cv * k2))
        assert abs(approx - exact / d) < 1 / 2048
        base = floor(approx)
        # Emulate uint32 wrapping and signed remainder arithmetic in the shader.
        mask = (1 << bits) - 1
        low = (b & mask) * u + (c & mask) * v
        high = ((a >> bits) * luma + (b >> bits) * u + (c >> bits) * v +
                (low >> bits) - (d >> bits) * base - (d >> bits) // 2)
        signed = (high + (1 << 31)) % (1 << 32) - (1 << 31)
        actual = base + ((signed | (low & mask) | (base & 1)) > 0)
        assert actual == ideal, (y, u, v, actual, ideal)
        if abs(approx - base - 0.5) >= 1 / 2048:
            assert round(approx) == ideal
        result.append(max(0, min(1023, actual)))
    return result

coefficients = [(f32(a), f32(b)) for a, b in rows]
for y in range(1024):
    neutral = check(y, 0, 0)
    assert neutral == [max(0, min(1023, round(Fraction((y - 64) * 1023, 876))))] * 3
for y in (0, 63, 64, 65, 210, 502, 794, 939, 940, 941, 1023):
    for u in (-8192, -1, 0, 1, 8176):
        for v in (-8192, -1, 0, 1, 8176):
            check(y, u, v)
# Signed chroma values in sixteenths. The green cases are within
# 245 / 11825766400000 of a half code on either side of the boundary.
for sample in ((86, 0, 6527), (743, 0, -3663), (918, 0, -6527), (261, 0, 3663),
               (213, 1966, -5631), (505, 1966, -5631), (791, -1966, 5631), (499, -1966, 5631),
               (475, 1300, 0), (183, 1300, 0), (529, -1300, 0), (237, -1300, 0)):
    check(*sample)
rng = random.Random(2020)
for _ in range(65536):
    check(rng.randrange(1024), rng.randrange(-8192, 8177), rng.randrange(-8192, 8177))
print("BT.2020 NCL matched on 1,024 neutrals, 275 corners, 12 near-ties and 65,536 fractional chroma samples")
