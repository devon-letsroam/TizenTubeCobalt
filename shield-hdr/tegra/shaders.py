# SPDX-License-Identifier: LGPL-2.1-or-later
"""Embed the verified compute shaders in the Android decoder library."""
import pathlib
import struct

names = ("inter4", "inter8", "inter16", "intra", "filter", "output", "large", "strips", "narrow", "direct4", "direct8", "direct16", "compound8")
for name in names:
    raw = pathlib.Path(name + ".spv").read_bytes()
    print("static const uint32_t shader_" + name + "[] = {")
    for i, (word,) in enumerate(struct.iter_unpack("<I", raw)):
        print("0x%08xu," % word, end="\n" if i % 8 == 7 else " ")
    print("};")
print("static const struct { size_t size; const uint32_t *code; } compiledShaders[] = {")
for name in names:
    print("{sizeof(shader_%s),shader_%s}," % (name, name))
print("};")
