# How Koronis Rift works

Addresses are valid while driving in a rift. The terrain part is verified:
`tools/terrain.py` calculates it from this description and compares the result
with the RAM of the running game. Names of routines are in `symbols.txt`.

## Main loop

One frame is `$0890` to `$08D1`:

1. `$1ACB` moves the rover.
2. If it moves or turns: `$9D08` takes the camera, `$1136` transforms the
   terrain, `$5341` finds the skyline and the ridge lines. A standing rover
   skips this.
3. `$C869` fills sky and ground, `$9667` draws the ridge lines.
4. `$8EF` handles hulks and saucers. They are sprites, `$2591` scales them.
5. `$FEB9` asks the interrupt to swap the two screens, then waits for it.

With terrain this takes 0.26 seconds, 4 frames per second. Drawing lines,
scaling sprites and filling need about half of that.

The raster interrupts at `$23AE`, `$2416` and `$2198` split the screen. The last
one also runs 50 times per second what must not depend on the frame rate:
input, cockpit, sound and the clock `$FEB8`.

## Time

`$1ACB` reads and clears `$FEB8`, the number of 1/50 seconds since the last
frame, and scales the movement with it. A faster frame rate therefore does not
speed up the rover, with two limits:

- `$FEB8` * 16 is limited to 255, frames above 0.3 seconds slow the game down.
- The product has 8 bits. With one or two ticks per frame much of it would be
  lost to rounding.

Whether saucers and shots work the same way is not known yet.

## World

| Address         | Content                                                  |
|-----------------|----------------------------------------------------------|
| `$FE9A`-`$FE9B` | X of the rover, 1/256 cells, cell. Cells are 64 to 127   |
| `$FE9C`-`$FE9D` | Y, same format                                           |
| `$FE90`         | Heading, 256 is a full turn. 0 is +Y, 64 is +X           |
| `$FEA3`-`$FEA6` | X and Y of the camera, set when the terrain is drawn     |
| `$FE8F`         | Heading of the camera                                    |
| `$FEA8`         | Height of the camera                                     |
| `$FECF`         | Height of the camera above ground, 16                    |
| `$77D9`         | Number of hulks - 1                                      |
| `$77DA`, `$77E2`| X and Y cell of up to 8 hulks                            |
| `$35FC`         | 1 for each hulk that still exists                        |

A rift is 64 cells wide, one bit per cell at `$780A`, 8 bytes per row, highest
bit first. A set bit is a mountain. The bit number is `y * 64 + x`, with X
counted from 64 the first row is Y = -1.

Heights repeat every 16 cells, from the 16x16 bytes at `$0400`:

    v = tile[(x + 4 + 16 * (y + 4)) % 256]
    ground:   (v & 0x7F) >> 1            0 to 63
    mountain: 0x80 | (v | 0xC0) >> 1     224 to 255

The camera height is the height of the ground, interpolated between the four
corners of the cell, times 1.094, plus `$FECF`.

`$1351` unpacks 10x10 cells around the camera to `$0500`, 16 bytes per row, the
cell of the camera is at `$0588`. `$80` marks the cell of a hulk, its height is
32.

## Projection

45 vertices are visited along a fixed path of steps, one path for each quarter
of the heading (`$14A0`). The camera is on the surface looking along +depth,
2048 units are one cell and 128 height units:

    side  = dx * cos - dy * sin
    depth = dx * sin + dy * cos
    up    = (height - camera height) * 16

    x = 128 + 48 * side / depth
    y = 128 + 96 * up / depth + tilt

The window is X 88 to 167 and Y 80 to 175, bottom to top. One X is 4 pixels of
the 320 pixel wide screen, one Y is one line. So one unit of side/depth is 192
pixels but one of up/depth is 96 lines. The view is 80 degrees wide.

`tilt` comes from the 32 entries at `$FB55`, indexed by the X position before it
is halved. This rolls the horizon in turns.

| Tables, 48 bytes each | Content                                            |
|-----------------------|----------------------------------------------------|
| `$FB78`               | Index into `$0500`                                 |
| `$FBA8`, `$FBD8`      | Side, low and high byte                            |
| `$FC08`, `$FC38`      | Depth                                              |
| `$FC68`, `$FC98`      | Up                                                 |
| `$FCC8`               | Height, highest bit set for mountains              |
| `$FCF8`, `$FD28`      | X                                                  |
| `$FD58`, `$FD88`      | Y                                                  |
| `$FDB8`               | Flags: `$80` behind the camera, `$40` too far left, `$20` too far right, `$10` X and Y are valid |

## Drawing

There are no polygons. `$5341` goes through 72 edges between vertices, `$2108`
and `$2150`, from near to far. `$0F6B` halves each edge until it is short, which
makes the jagged lines. `$10C5` takes the sum of the height bytes at both ends
plus 1, the lower 8 bits are the height byte of the middle for the next split:

- Bit 7 clear: the middle stays where it is
- Bit 7 set, no carry: down by a quarter of the edge's columns, in lines
- Bit 7 set and carry: up by the same amount

An edge across the view and one cell long moves by 16 height units. The result
only depends on the heights of both ends. Mountains bulge up, slopes sag, ground
is straight at first and gets smaller dents.

`$5AE3` has the highest line so far for each of the 80 columns, starting at X =
0 (`$5B3B` for the first visible one). Only what is above gets drawn, as a dot
of a ridge line, and raises it. Copies after 8, 20 and 42 edges at `$CF00`,
`$CF50` and `$CFA0` are the skylines of three distances. The filler uses only the
last copy and the final line: ground, distant mountains and sky.

So the landscape is a square around the cell of the camera: the first 42 edges
reach 2 cells beyond that cell on each side, all 72 reach 3. What is only in the
larger one has the color of the ridges, and there is nothing behind it. The view
distance "Original" does the same.

## Symbols

8x8 pixels, 8 bytes each from top to bottom, 0 is a set pixel:

- `$95FF`: 13 systems. Laser, shield, generator, drive, ECM, radar, power
  reserve, and six that the manual does not name
- `$C740`: 32 makers of the modules. 0 is the equipment the rover starts with, 31
  is a question mark

They are in memory once the title pictures are over.

## Objects

Four objects have one byte each in these tables: 0 and 1 are saucers, 2 is the
hulk next to the rover, 3 the robot that loots it.

| Table             | Content                                                 |
|-------------------|---------------------------------------------------------|
| `$F908`           | 1 if it exists                                          |
| `$F90C`           | Color                                                   |
| `$F911`           | Shape, 0 to 15                                          |
| `$F915`, `$F919`  | X, 1/256 cells and cell. Hulks use only the cell        |
| `$F91D`, `$F921`  | Y                                                       |
| `$F925`, `$F929`  | X and Y on the screen, bottom center                    |
| `$F92D`           | Size, 62 and more is the full shape                     |
| `$F977`           | Explosion, counts down from `$28`. The object sinks and falls apart, below `$1E` there is only debris |
| `$F97F`           | Lines above the usual position. A saucer at `$3C` is hidden |

`size = 50 / (distance + 0.25)`, from the table at `$5A3B`. The bottom of a hulk
is 3 lines below the vertex of its cell, that of a saucer `size / 2 + 1` lines
above the horizon, that of the robot is at the horizon plus `$F97F`. The robot
has half the size.

`$36B7` has the addresses of the 16 shapes: 0 and 1 robot, 2 to 7 saucers, 8 to
15 the eight hulks of the rift, with colors at `$7802`. A shape is 24x42 pixels
from the bottom left to the top right, each 4 pixels of the screen wide. The
first byte is the length, the packed bytes follow in reverse order:

- `1xaabbcc`: three pixels
- `0nnnnnaa`: n + 1 pixels of color a

Colors are 0 transparent, 1 black, 2 color of the object, 3 white. `$3604`
unpacks a shape, `$2591` scales it to sprites by leaving out rows and columns,
and pixels below the skyline of the object's distance (`$2584`, `$F945`). Sprites
3 to 6 are an object of any size. If there are two, the other one is sprite 7,
or 1 and 2 for the robot, and limited to size 30.

## Controls

The interrupt reads the joystick to `$FEBA`, 0 is pressed. `$FEE7` is what it
controls:

- 0: the crosshair at `$FEE1` (`$30` to `$D0`) and `$FEE2` (`$05` to `$5B`)
- `$80`: the 2 to 4 buttons below the view, `$FEE8` is the selected one. They are
  missing while `$FF21` is negative, that is during an attack
- 1: the 6 modules, `$FEE9`

The rover only moves in mode 0. `$1BAC` turns it (`$FE92`) if the crosshair is
left of `$40` or right of `$C0`, starts it (`$FE8D`) above `$59` and stops it
below `$14`. `$6314` aims on its own with the right module, by changing `$FEBA`
while the joystick is not used.

`src/rift_controls.cpp` replaces this for gamepads: it sets turn and speed at
`$1BE2`, and moves the crosshair at `$22EF`. For a button it presses fire in the
mode of that button, but only for the one call of `$410A` that handles fire.
It is only used once the main loop has drawn a frame (`$0890`) and until the ship
sets up its buttons at `$6F8C`. The flag `$FFCA` for being in the ship is set a
bit later, so it is not enough to not disturb the menu.

## New landscape

`src/rift.cpp` reads the camera when the main loop has finished a picture
(`$08CE`) and uses it from when the interrupt shows it (`$2267`). Between two
pictures the camera is interpolated, so the new view is up to one picture of
the game behind.

The mesh splits the edges between cells with the same rule, so ridge lines have
the shape of the original. The game moves the middle on the screen, the mesh in
the world, as if each edge was seen from the side. Otherwise mountains would
change when the rover turns. Between the edges the mesh blends their offsets.

The view is 320x96 pixels at 32, 84 of the 392x272 picture. The emulated
VIC-II marks which sprite a pixel is from. Landscape and objects are drawn new,
on top of them from the original picture:

- Sprite 0, the crosshair, and sprites 1 and 2, shots. If `$FF8C` is `$15` they
  are the robot instead and left out. The crosshair has the color of the laser
  (`$FF1C`, from the table at `$2552`), it is drawn brighter and with an outline.
- All pixels that have none of the three colors of the landscape, like debris.

Sky, ground and ridge colors are taken from the game: `$FF8B` (`$FF6C` while
`$FF6A` counts down a flash), color RAM and screen RAM of the view.

## Solid models

`src/models.cpp` makes a model from each shape, there is no other data for them.
There are 35 different hulks in the 20 rifts, and most look like turned on a lathe:

- Each run of pixels in a row is a round section. Runs that continue in the next
  row with a similar size are one part, for example a leg or a body.
- What is long and only a few rows high at the side of a body, like a gun, is cut
  off first and becomes a tube.
- Hips and shoulders, short parts with several others above or below, are only as
  deep as the widest one of those.
- The front and the back have the colors of the picture, the sides repeat its
  outer part. Symmetric shapes look the same from all four sides.

Size and place are those of the picture, so aiming is the same. Hulks have a fixed
direction that is not from the game, saucers spin, and the robot faces the rover as
there are pictures of its front and back.
