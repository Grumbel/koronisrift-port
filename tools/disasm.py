#!/usr/bin/env python3
# SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

"""Disassemble a RAM dump, using execution traces to tell code from data.

Both inputs are written by koronis-headless ("ram:FILE", "trace:SECONDS:FILE").
Only code that ran in one of the traces is shown as instructions, unless
--linear is given. The symbols file has lines "ADDR NAME [; COMMENT]", a line
with "-" as name only adds a comment.
"""

import argparse
import collections
import sys

IMP, ACC, IMM, ZP, ZPX, ZPY, ABS, ABX, ABY, IND, INX, INY, REL = range(13)
SIZE = [1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 2, 2, 2]
FORMAT = ["", "a", "#${:02x}", "{}", "{},x", "{},y", "{}", "{},x", "{},y",
          "({})", "({},x)", "({}),y", "{}"]


def make_opcodes():
    table = {}
    groups = {
        "ora": 0x01, "and": 0x21, "eor": 0x41, "adc": 0x61,
        "sta": 0x81, "lda": 0xa1, "cmp": 0xc1, "sbc": 0xe1,
    }
    for name, base in groups.items():
        for offset, mode in ((0, INX), (4, ZP), (8, IMM), (12, ABS),
                             (16, INY), (20, ZPX), (24, ABY), (28, ABX)):
            table[base + offset] = (name, mode)
    del table[0x89]
    for name, base in {"asl": 0x02, "rol": 0x22, "lsr": 0x42, "ror": 0x62}.items():
        for offset, mode in ((4, ZP), (8, ACC), (12, ABS), (20, ZPX), (28, ABX)):
            table[base + offset] = (name, mode)
    for name, base in {"dec": 0xc2, "inc": 0xe2}.items():
        for offset, mode in ((4, ZP), (12, ABS), (20, ZPX), (28, ABX)):
            table[base + offset] = (name, mode)
    for text, mode in (
            ("00brk 08php 18clc 28plp 38sec 40rti 48pha 58cli 60rts 68pla 78sei 88dey "
             "8atxa 98tya 9atxs a8tay aatax b8clv baTSX c8iny cadex d8cld e8inx eanop f8sed", IMP),
            ("a0ldy a2ldx c0cpy e0cpx", IMM),
            ("24bit 84sty 86stx a4ldy a6ldx c4cpy e4cpx", ZP),
            ("20jsr 2cbit 4cjmp 8csty 8estx acldy aeldx cccpy eccpx", ABS),
            ("94sty b4ldy", ZPX), ("96stx b6ldx", ZPY), ("bcldy", ABX), ("beldx", ABY),
            ("6cjmp", IND),
            ("10bpl 30bmi 50bvc 70bvs 90bcc b0bcs d0bne f0beq", REL)):
        for item in text.split():
            table[int(item[:2], 16)] = (item[2:].lower(), mode)
    return table


OPCODES = make_opcodes()


def parse_args(argv):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("ram", help="64 KiB RAM dump")
    parser.add_argument("-t", "--trace", action="append", default=[], help="trace file, repeatable")
    parser.add_argument("-s", "--symbols", help="symbols file")
    parser.add_argument("-r", "--range", action="append", default=[], metavar="START-END",
                        help="hex range to show, end inclusive, repeatable (default: all)")
    parser.add_argument("-l", "--linear", action="store_true",
                        help="treat everything in the ranges as code")
    return parser.parse_args(argv)


def read_symbols(path):
    names, comments = {}, {}
    if path:
        with open(path, encoding="utf-8") as f:
            for line in f:
                body, _, comment = line.partition(";")
                fields = body.split()
                if not fields:
                    continue
                addr = int(fields[0], 16)
                if fields[1] != "-":
                    names[addr] = fields[1]
                if comment.strip():
                    comments[addr] = comment.strip()
    return names, comments


def read_traces(paths):
    executed = {}
    sources = collections.defaultdict(set)
    writers = collections.defaultdict(set)
    for path in paths:
        with open(path, encoding="ascii") as f:
            for line in f:
                fields = line.split()
                if fields[1][0] in "ri":
                    continue
                addr = int(fields[1], 16)
                if fields[0] == "X":
                    executed[addr] = executed.get(addr, 0) + int(fields[2])
                elif fields[0] in "CW" and fields[2][0] not in "ri":
                    target = sources if fields[0] == "C" else writers
                    target[int(fields[2], 16)].add(addr)
    return executed, sources, writers


def main(argv):
    args = parse_args(argv)
    with open(args.ram, "rb") as f:
        ram = f.read()
    names, comments = read_symbols(args.symbols)
    executed, sources, writers = read_traces(args.trace)
    ranges = [tuple(int(x, 16) for x in r.split("-")) for r in args.range] or [(0x200, 0xffff)]

    calls = {a for a, s in sources.items() if any(ram[x] == 0x20 for x in s)}
    jumps = {a for a, s in sources.items()
             if a not in calls and any(ram[x] not in (0x40, 0x60) for x in s)}

    def label(addr):
        if addr in names:
            return names[addr]
        for back in (1, 2):  # operand of a named instruction
            if addr - back in names and addr - back in executed and addr not in executed:
                return f"{names[addr - back]}+{back}"
        prefix = "sub_" if addr in calls else "l_" if addr in jumps or addr in executed else "$"
        return f"{prefix}{addr:02x}"

    for start, end in ranges:
        addr = start
        while addr <= end:
            op = OPCODES.get(ram[addr])
            if op and (args.linear or addr in executed):
                name, mode = op
                size = SIZE[mode]
                raw = ram[addr:addr + size]
                if mode == REL:
                    value = label((addr + 2 + (raw[1] ^ 0x80) - 0x80) & 0xffff)
                elif mode == IMM:
                    value = raw[1]
                elif size == 1:
                    value = None
                else:
                    value = label(int.from_bytes(raw[1:], "little"))
                if addr in calls or addr in names:
                    callers = " ".join(f"{x:04x}" for x in sorted(sources[addr])[:8]
                                       if ram[x] in (0x20, 0x4c))
                    print(f"\n{label(addr)}:" + (f"  ; from {callers}" if callers else ""))
                elif addr in jumps:
                    print(f"{label(addr)}:")
                text = f"{name} {FORMAT[mode].format(value)}".rstrip()
                notes = [comments[addr]] if addr in comments else []
                if any(writers.get(addr + i) for i in range(size)):
                    notes.append("SELF-MODIFIED")
                print(f"  {addr:04x}  {raw.hex(' '):8}  {text:28}"
                      + ("; " + ", ".join(notes) if notes else ""))
                addr += size
                continue
            first = addr
            if first in names:
                print(f"\n{names[first]}:" + (f"  ; {comments[first]}" if first in comments else ""))
            addr += 1
            while addr <= end and addr not in executed and addr not in names and addr & 15:
                addr += 1
            print(f"  {first:04x}  .byte {ram[first:addr].hex(' ')}")


if __name__ == "__main__":
    try:
        main(sys.argv[1:])
    except BrokenPipeError:
        sys.stderr.close()
