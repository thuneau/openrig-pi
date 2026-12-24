#!/usr/bin/env python3
"""pack.py <out> <file> ...: raw-deflated files one after another, and <out>.h with their places."""
import sys, zlib
out, files = sys.argv[1], sys.argv[2:]
data, rows = b"", []
for f in files:
    raw = open(f, "rb").read()
    c = zlib.compressobj(9, zlib.DEFLATED, -15)
    z = c.compress(raw) + c.flush()
    name = f.rsplit("/", 1)[-1]
    rows.append('{"%s",%d,%d,%d,0x%08xu},' % (name, len(data), len(z), len(raw), zlib.crc32(raw)))
    data += z
open(out, "wb").write(data)
open(out + ".h", "w").write("\n".join(rows) + "\n")
