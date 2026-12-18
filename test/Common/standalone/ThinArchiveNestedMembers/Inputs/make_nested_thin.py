#!/usr/bin/env python3
# Writes a thin archive whose members refer to the members of a regular GNU
# archive, the way "ar rcsT outer.a inner.a" from GNU binutils does. llvm-ar
# cannot create this layout. Each member header is named "/N:M": N is the
# offset of the regular archive's path in the string table and M is the offset
# of the member header inside the regular archive.
#
# Usage: make_nested_thin.py <regular archive> <thin archive>
import os
import struct
import sys

HDR = 60


def header(name, size, mode="644"):
    return (name.ljust(16) + "0".ljust(12) + "0".ljust(6) + "0".ljust(6) +
            mode.ljust(8) + str(size).ljust(10) + "`\n").encode()


inner_path, outer_path = sys.argv[1], sys.argv[2]
data = open(inner_path, "rb").read()
assert data.startswith(b"!<arch>\n"), "expected a regular GNU archive"

# Collect the inner archive's symbol table and its regular members.
symbols = []  # (name, inner member offset)
members = []  # (inner member offset, size)
pos = 8
while pos + HDR <= len(data):
    name = data[pos:pos + 16].decode().rstrip()
    size = int(data[pos + 48:pos + 58].decode())
    body = data[pos + HDR:pos + HDR + size]
    if name == "/":
        count = struct.unpack(">I", body[:4])[0]
        offsets = struct.unpack(">%dI" % count, body[4:4 + 4 * count])
        names = body[4 + 4 * count:].split(b"\0")[:count]
        symbols = list(zip(names, offsets))
    elif name != "//":
        members.append((pos, size))
    pos += HDR + size + (size & 1)

# Thin archive layout: magic, symbol table, string table, member headers.
rel = os.path.relpath(inner_path, os.path.dirname(os.path.abspath(outer_path)))
strtab = (rel + "/\n").encode()
if len(strtab) & 1:
    strtab += b"\n"
symtab_size = 4 + 4 * len(symbols) + sum(len(n) + 1 for n, _ in symbols)
symtab_pad = symtab_size & 1
first = 8 + HDR + symtab_size + symtab_pad + HDR + len(strtab)
outer_offset = {off: first + i * HDR for i, (off, _) in enumerate(members)}

out = bytearray(b"!<thin>\n")
out += header("/", symtab_size, "0")
out += struct.pack(">I", len(symbols))
out += b"".join(struct.pack(">I", outer_offset[o]) for _, o in symbols)
out += b"".join(n + b"\0" for n, _ in symbols)
out += b"\n" * symtab_pad
out += header("//", len(strtab), "0") + strtab
for off, size in members:
    out += header("/0:%d" % off, size)
open(outer_path, "wb").write(out)
