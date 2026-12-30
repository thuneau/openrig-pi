#!/usr/bin/env python3
"""Makes an effect file for OpenRig on the Raspberry Pi: build.py my_effect.c [out.rfx]

Needs aarch64-linux-gnu-gcc (PREFIX64 names another one). The C file defines `const rig_fx_t rig_fx`; see README.md.

The file: the header below, the code as it lies in memory, then the places in it that hold addresses (u32 each):
the Pi adds to them where it has put the code.
"""
import os, re, struct, subprocess, sys, tempfile, zlib

MAGIC, FORMAT, HEAD, LIMIT = 0x31584652, 1, 64, 128 * 1024  # "RFX1"
LINK = "SECTIONS { . = 0; .text : { *(.text .text.*) *(.rodata .rodata.* .srodata*) . = ALIGN(16); *(.data.rel.ro .data.rel.ro.*) . = ALIGN(16); } " \
       ".writable : { *(.data .data.* .bss .bss.* COMMON) } .got : { *(.got .got.*) } .rela.dyn : { *(.rela*) } /DISCARD/ : { *(.comment .note* .eh_frame*) } " \
       ".dynamic : { *(.dynamic) } .dynsym : { *(.dynsym) } .dynstr : { *(.dynstr) } .hash : { *(.hash .gnu.hash) } }"

def fail(text):
    sys.exit("build.py: " + text)

def build(source, out):
    p = os.environ.get("PREFIX64", "aarch64-linux-gnu-")
    here = os.path.dirname(os.path.abspath(__file__))
    with tempfile.TemporaryDirectory() as t:
        f = lambda n: os.path.join(t, n)
        open(f("l.ld"), "w").write(LINK)
        run = lambda *a: subprocess.run(a, check=True, capture_output=True, text=True).stdout
        flags = "-std=gnu11 -O3 -ffast-math -mcpu=cortex-a72 -ffreestanding -fPIE -fvisibility=hidden -fno-stack-protector -mno-outline-atomics " \
                "-fno-asynchronous-unwind-tables -fno-tree-loop-distribute-patterns -Wall -Wextra".split() + ["-I" + os.path.join(here, "..", "engine")]
        try:
            subprocess.run([p + "gcc", *flags, "-c", source, "-o", f("a.o")], check=True)
            subprocess.run([p + "gcc", *flags, "-c", os.path.join(here, "lib.c"), "-o", f("b.o")], check=True)
            subprocess.run([p + "ld", "-pie", "--no-dynamic-linker", "-z", "norelro", "--no-warn-rwx-segments", "--no-undefined", "--orphan-handling=place", "-T", f("l.ld"), "-e", "0", f("a.o"), f("b.o"), "-o", f("x.elf")], check=True)
        except subprocess.CalledProcessError as e:
            sys.exit(e.returncode)
        except FileNotFoundError:
            fail(f"{p}gcc isn't installed (Debian, Ubuntu: apt install gcc-aarch64-linux-gnu)")
        for line in run(p + "readelf", "-SW", f("x.elf")).splitlines():
            m = re.match(r"\s*\[\s*\d+\]\s+(\S+)\s+\S+\s+[0-9a-f]+\s+[0-9a-f]+\s+([0-9a-f]+)", line)
            if m and m[1] == ".writable" and int(m[2], 16):
                fail("the effect has global variables that can change. Two blocks can play it at once, so everything belongs in the memory it is given")
            if m and m[1] == ".got" and int(m[2], 16) > 32: # its reserved words are never used
                fail("something in it is reached through a table, which doesn't work here: declare it static")
        run(p + "objcopy", "-O", "binary", "-j", ".text", f("x.elf"), f("x.bin"))
        code = bytearray(open(f("x.bin"), "rb").read())
        code += bytes(-len(code) % 16)
        at = [int(m[1], 16) for m in re.finditer(r"^([0-9a-f]+)\s+\S+ rig_fx$|^\s*\d+:\s+([0-9a-f]+)\s.*\srig_fx$", run(p + "nm", f("x.elf")), re.M) if m[1]]
        if len(at) != 1:
            fail("there is no `const rig_fx_t rig_fx` in it")
        places = []
        for line in run(p + "readelf", "-rW", f("x.elf")).splitlines():
            m = re.match(r"([0-9a-f]{12,16})\s+[0-9a-f]+\s+(R_AARCH64_\w+)\s+([0-9a-f]+)$", line.strip())
            if m:
                if m[2] != "R_AARCH64_RELATIVE":
                    fail(f"something in it needs {m[2]}, which doesn't work here")
                where, value = int(m[1], 16), int(m[3], 16)
                if where + 8 > len(code) or value > len(code):
                    fail("an address in it points outside")
                struct.pack_into("<Q", code, where, value)
                places.append(where)
    if len(code) > LIMIT:
        fail(f"{len(code)} bytes of code: {LIMIT} is the most")
    # The same as text, to tell what was built. Layout: rig_fx.h
    def text(where):
        a = struct.unpack_from("<Q", code, where)[0]
        return code[a:code.index(0, a)].decode() if a else ""
    r = at[0]
    version, = struct.unpack_from("<I", code, r)
    bytes_, knobs = struct.unpack_from("<II", code, r + 16)
    more = struct.unpack_from("<I", code, r + 440)[0] if version >= 2 else 0
    name, author, about = text(r + 8), text(r + 24 + 8 * 48 + 16), text(r + 24 + 8 * 48 + 24)
    if not name or len(name) > 23 or len(author) > 31 or len(about) > 119 or knobs > 6 or bytes_ > 256 * 1024 or more > 4 << 20:
        fail("a name, author or description is too long, or it has more than 6 knobs, 256 KB of memory or 4 MB more")
    print(f'"{name}" by {author or "?"}: {about}\n{len(code)} bytes of code, {bytes_} of memory' + (f', {more} more for recordings' if more else ''))
    for k in range(knobs):
        q = r + 24 + 48 * k
        lo, hi, normal = struct.unpack_from("<fff", code, q + 8)
        print(f"  {text(q)}: " + (text(q + 40) or f"{lo:g} to {hi:g} {text(q + 24)}") + f", starts at {normal:g}")
    body = struct.pack("<IIIII", FORMAT, len(code), r, len(places), 0).ljust(HEAD - 8, b"\0") + bytes(code) + b"".join(struct.pack("<I", x) for x in places)
    open(out, "wb").write(struct.pack("<II", MAGIC, zlib.crc32(body)) + body)
    print("->", out, 8 + len(body), "bytes")

if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    build(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else os.path.splitext(sys.argv[1])[0] + ".rfx")
