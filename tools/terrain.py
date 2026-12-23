#!/usr/bin/env python3
# SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

"""Model of the Koronis Rift terrain, written from docs/engine.md.

Reads RAM dumps taken at $08AD in the main loop, recalculates the height grid
and the projected vertices from map, camera position and heading, and compares
them with what the game calculated.
"""

import argparse
import math
import sys

MAP = 0x780a
TILE = 0x0400
GRID = 0x0500
GRID_CENTER = 0x88
VERTICES = 45
CELL = 2048      # camera space units per map cell
HULK = 0x80      # grid marker: cell with a hulk, flattened
HULK_HEIGHT = 0x20
PROJECTED = 0x10  # vertex flag


class Dump:
    def __init__(self, path):
        with open(path, "rb") as f:
            self.ram = f.read()
        if len(self.ram) != 0x10000:
            raise ValueError(f"{path}: not a 64 KiB RAM dump")

    def word(self, addr):
        return self.ram[addr] | self.ram[addr + 1] << 8

    def split(self, base, i):
        """Signed 16 bit value from tables with 48 low bytes, then high bytes"""
        value = self.ram[base + i] | self.ram[base + 48 + i] << 8
        return value - 0x10000 if value & 0x8000 else value


def cell_height(dump, x, y):
    """Height of a map cell, 0-63 for ground, 224-255 for mountains"""
    bit = (y * 64 + x) & 0xffff
    mountain = dump.ram[MAP + (bit >> 3)] & (0x80 >> (bit & 7))
    value = dump.ram[TILE + ((x + 4 + 16 * (y + 4)) & 0xff)]
    return 0x80 | (value | 0xc0) >> 1 if mountain else (value & 0x7f) >> 1


def eye_height(dump, height, x, y):
    cx, cy = int(x), int(y)
    fx, fy = x - cx, y - cy
    top = height(cx, cy) * (1 - fx) + height(cx + 1, cy) * fx
    bottom = height(cx, cy + 1) * (1 - fx) + height(cx + 1, cy + 1) * fx
    ground = top * (1 - fy) + bottom * fy
    return ground * (1 + 1 / 16 + 1 / 32) + dump.ram[0xfecf]


def check(dump, verbose):
    ram = dump.ram
    x, y = dump.word(0xfea3) / 256, dump.word(0xfea5) / 256
    angle = ram[0xfe8f] * math.tau / 256
    hulks = 0

    # Height grid, 10x10 cells around the camera
    grid_errors = 0
    grid = {}
    for dy in range(-4, 6):
        for dx in range(-4, 6):
            value = ram[GRID_CENTER + GRID + dy * 16 + dx]
            cell = (int(x) + dx, int(y) + dy)
            if value == HULK:
                hulks += 1
                grid[cell] = HULK_HEIGHT
                continue
            grid[cell] = cell_height(dump, *cell)
            grid_errors += grid[cell] != value

    eye = eye_height(dump, lambda *c: grid[c], x, y)
    eye_error = abs(eye - ram[0xfea8])

    sine, cosine = (v - 0x10000 if v & 0x8000 else v
                    for v in (dump.word(0xfe84), dump.word(0xfe86)))
    space_error = screen_error = 0.0
    projected = 0
    for i in range(VERTICES):
        index = ram[0xfb78 + i]
        cx = int(x) + ((index - GRID_CENTER + 8) & 15) - 8
        cy = int(y) + (index - GRID_CENTER + 8 >> 4)
        dx, dy = cx - x, cy - y
        up = (grid[cx, cy] - ram[0xfea8]) * 16
        flags = ram[0xfdb8 + i]
        if flags & 0x80:  # behind the camera
            continue
        # Camera space with the game's sine and cosine, those are up to 2% off
        space_error = max(space_error,
                          abs(dx * cosine - dy * sine - dump.split(0xfba8, i)),
                          abs(dx * sine + dy * cosine - dump.split(0xfc08, i)),
                          abs(up - dump.split(0xfc68, i)))
        if not flags & PROJECTED:
            continue
        # Screen position with exact math
        side = (dx * math.cos(angle) - dy * math.sin(angle)) * CELL
        depth = (dx * math.sin(angle) + dy * math.cos(angle)) * CELL
        sx, sy = 128 + 48 * side / depth, 128 + 96 * up / depth
        tilt = ram[0xfb55 + min(max(int(128 + 96 * side / depth), 0), 255) // 8]
        sy += tilt - 256 if tilt & 0x80 else tilt
        gx, gy = dump.split(0xfcf8, i), dump.split(0xfd58, i)
        if verbose:
            print(f"  vertex {i:2} cell {cx},{cy} model {sx:7.1f} {sy:7.1f}  game {gx:4} {gy:4}")
        if 88 <= sx < 168 and 80 <= sy < 176:
            projected += 1
            screen_error = max(screen_error, abs(sx - gx), abs(sy - gy))

    print(f"pos {x:7.3f},{y:7.3f} heading {ram[0xfe8f]:3} hulks {hulks}: "
          f"{grid_errors} grid errors, eye off by {eye_error:.1f}, "
          f"vertices off by {space_error:.0f}/{CELL} cells, "
          f"{projected} on screen off by {screen_error:.1f}")
    return grid_errors == 0 and eye_error < 3 and space_error < 24 and screen_error < 3


def print_map(dump):
    """Map as text, @ is the player and numbers are the hulks"""
    marks = {(ram_x, ram_y): str(i) for i in range(dump.ram[0x77d9] + 1)
             for ram_x, ram_y in [(dump.ram[0x77da + i], dump.ram[0x77e2 + i])]}
    marks[dump.ram[0xfe9b], dump.ram[0xfe9d]] = "@"
    for y in range(-1, 47):
        print("".join(marks.get((x, y)) or ("#" if cell_height(dump, x, y) & 0x80 else ".")
                      for x in range(64, 128)))


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("dump", nargs="+", help="64 KiB RAM dump")
    parser.add_argument("-v", "--verbose", action="store_true", help="print every vertex")
    parser.add_argument("-m", "--map", action="store_true", help="print the rift map instead")
    args = parser.parse_args(argv)
    if args.map:
        for path in args.dump:
            print_map(Dump(path))
        return 0
    return 0 if all([check(Dump(path), args.verbose) for path in args.dump]) else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
