#!/usr/bin/env python3
"""nam2bin.py out.bin [capture.nam]: both sizes of an A2 capture as raw float32 (Lite, then Full)."""
import json, math, struct, sys
KERNELS = [6] * 14 + [15, 15] + [6] * 7
DILATIONS = [1, 3, 7, 17, 41, 101, 239] * 2 + [1, 13] + [1, 3, 7, 17, 41, 101, 239]
out = b""
if len(sys.argv) > 2:
    d = json.load(open(sys.argv[2], encoding="utf-8"))
    if d.get("architecture") != "SlimmableContainer":
        sys.exit("Not an A2 capture: " + str(d.get("architecture")))
    sizes = {}
    for sub in d["config"]["submodels"]:
        m = sub["model"]; layer = m["config"]["layers"]
        if m["architecture"] != "WaveNet" or len(layer) != 1 or m.get("sample_rate") not in (48000, None):
            sys.exit("Unexpected model inside the capture")
        l = layer[0]
        if l["kernel_sizes"] != KERNELS or l["dilations"] != DILATIONS or \
                any(a != {"type": "LeakyReLU", "negative_slope": 0.01} for a in l["activation"]):
            sys.exit("Not the A2 layout this engine runs")
        if not all(math.isfinite(w) for w in m["weights"]):
            sys.exit("Bad weights")
        sizes[l["channels"]] = m["weights"]
    if len(sizes.get(3, ())) != 1871 or len(sizes.get(8, ())) != 12146:
        sys.exit("The capture needs both A2-Lite and A2-Full")
    for ch in (3, 8):
        out += struct.pack("<%df" % len(sizes[ch]), *sizes[ch])
open(sys.argv[1], "wb").write(out)
