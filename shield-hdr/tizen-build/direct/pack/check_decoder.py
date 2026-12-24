#!/usr/bin/env python3
"""Check the staged DEX against SDK symbols and exercise the packer's failure paths offline."""
import argparse
import os
from pathlib import Path
import struct
import tempfile
import xml.etree.ElementTree as ET
import zipfile

from pack_decoder import verify


def newer_symbols(data, versions):
    classes = {n.get("name"): n for n in ET.parse(versions).getroot().findall("class")}

    def u32(off):
        return struct.unpack_from("<I", data, off)[0]

    def u16(off):
        return struct.unpack_from("<H", data, off)[0]

    def offsets(table, size):
        base = u32(table + 4)
        return range(base, base + size * u32(table), size)

    def string(index):
        off = u32(u32(60) + 4 * index)
        while data[off] & 0x80:
            off += 1
        return data[off + 1:data.index(b"\0", off + 1)].decode("utf-8", errors="replace")

    types = [string(u32(off)) for off in offsets(64, 4)]
    for typ in types:
        desc = typ[1:-1]
        if desc in classes and int(classes[desc].get("since", "1")) > 30:
            yield desc
    for table, kind in ((80, "field"), (88, "method")):
        for off in offsets(table, 8):
            owner = types[u16(off)][1:-1]
            if owner not in classes:
                continue
            name = string(u32(off + 4))
            if kind == "method":
                proto = u32(76) + u16(off + 2) * 12
                args = u32(proto + 8)
                params = "".join(types[u16(args + 4 + 2 * i)] for i in range(u32(args))) if args else ""
                name += "(" + params + ")" + types[u32(proto + 4)]
            for member in classes[owner].findall(kind):
                if member.get("name") == name and int(member.get("since", "1")) > 30:
                    yield owner + "." + name


def rejects(dex, host, reason):
    try:
        verify(dex, host)
    except SystemExit as error:
        if reason in str(error):
            return
        raise
    raise AssertionError("Expected rejection for " + reason)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stock", type=Path)
    parser.add_argument("decoder", type=Path)
    args = parser.parse_args()
    verify(args.decoder, args.stock)
    raw = args.decoder.read_bytes()
    sdk = Path(os.getenv("ANDROID_HOME") or os.getenv("ANDROID_SDK_ROOT") or Path.home() / "Library/Android/sdk")
    newer = sorted(newer_symbols(raw, sdk / "platforms/android-36/data/api-versions.xml"))
    if newer:
        raise SystemExit("Review post-API-30 symbols " + ", ".join(newer[:12]))
    with tempfile.TemporaryDirectory() as folder:
        duplicate = Path(folder) / "host.apk"
        with zipfile.ZipFile(duplicate, "w") as archive:
            archive.write(args.decoder, "classes.dex")
        rejects(args.decoder, duplicate, "Class collision")
        copy = Path(folder) / "test.dex"
        copy.write_bytes(raw.replace(b"nPrepareCached\0", b"xPrepareCached\0"))
        rejects(copy, args.stock, "Missing JNI names")
        copy.write_bytes(raw.replace(b"ShieldDecoderProvider;", b"ShieldDecoderProvideX;"))
        rejects(copy, args.stock, "Missing decoder or interpreter")
    print("API 30 symbol check and three negative packaging checks passed.")


if __name__ == "__main__":
    main()
