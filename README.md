# Koronis Rift

Runs the Commodore 64 version of Koronis Rift (Lucasfilm Games, 1985) on
Linux, written in C++20 with SDL3 and OpenGL 3.3.

The original program runs on an emulated 6510, VIC-II, SID and CIA from
[floooh/chips](https://github.com/floooh/chips). Disk access is native: the
KERNAL calls the game loads and saves with are intercepted and served straight
from the `.d64` image, so there is no 1541 emulation and no loading time.

## The game

The goal is to destroy the saucer base of the Guardians in rift 20, the last
one. On the way there the rover needs better equipment, which is found in the
hulks, the abandoned war machines of the Ancients:

1. Land in a rift. The direction display points to the nearest hulk.
2. Drive there and fight off the saucers. While they attack, the robot can not be
   sent out and the ship can not be called.
3. Loot the hulk: the robot brings back a module, if there is one.
4. Put the module in one of the six slots of the rover, or call the Scoutcraft.
   There it can be analyzed, stored, or dismantled for a better score.
5. Leave the ship to the same rift, the next one or the one after that. The
   manual mentions no way back to earlier rifts.

Things to know:

- The rover drives forward, turns and stops, it has no reverse.
- Hulks have fixed places, up to 8 in a rift. Saucers come in waves, at most two
  at once, until their base is destroyed.
- Lasers and shields have one of six colors. A shield is best against its own
  color, a laser against a very different one.
- Strong modules need a better generator and power reserve.
- Most radars only find hulks of the race that made them.
- The shield has a separate strength for each color. If one is used up, the next
  hit of that color destroys the rover.
- "End Trip" ends the game at any time and counts the score, but only destroying
  the base wins the whole planet.

Not every rift has to be looted, so it is a choice between more equipment and an
earlier attack on the base. **Spoiler:** the base is a hulk too. According to
[Wikipedia](https://en.wikipedia.org/wiki/Koronis_Rift) it is destroyed by
sending the robot into it with a bomb module switched on.

The numbers of hulks and saucers are from [docs/engine.md](docs/engine.md), the
rest is from the manual, except where noted, and not checked against the code of
the game.

## Graphics

The rifts are drawn with OpenGL: the game's map, camera and colors, but in the
resolution of the window, with a longer view distance and smooth motion. Hulks,
saucers and the robot use the game's pictures of them with smooth outlines, at
full detail at any distance. The cockpit, crosshair, shots and debris are the
original picture, except that the crosshair is brighter and has an outline to be
easier to see. With "Objects: 3D" in the menu hulks, saucers and the robot are
solid models, made from the same pictures. F2 switches to the original graphics and back at any time,
`--original` starts with them. The game itself is the same either way.

As the view is longer than in the original, mountains and hulks can be seen that
the original does not show yet. "View distance" in the menu changes that: with
"Original" the landscape ends where it does in the game, has its two shades
instead of fog, and only the hulk next to the rover is visible.

## Virtual reality

`--vr` shows the game on a headset with OpenXR. Start SteamVR, Monado or WiVRn
first. SteamVR has to be started from Steam, on NixOS it does not work if the game
starts it:

    nix run .#with-vice-roms -- --vr --skip-intro ../KORONISR.D64

The landscape is all around, the cockpit is a flat picture in front of you with
the 3D view cut out. Straight ahead everything is where the game's own picture has
it, so aiming is the same. Everything outside of the rifts, and the original
graphics, are a flat screen. F12 or pressing the right stick makes the current
place and direction of the head the new center.

"Around cockpit" in the menu, only there with `--vr`, can be changed from "Rift" to
"Black". The rift is then only visible through the window of the cockpit.

Keyboard and gamepad work as usual, the controllers of the headset are not
supported. The window needs the focus, it shows the picture of the left eye. See
[docs/vr.md](docs/vr.md) for details and problems with SteamVR on NixOS.

## Menu

Start on the gamepad or F10 stops the game and opens a menu:

- Save... makes a new savegame or overwrites one, Load... continues from there.
  These are states of the whole machine, they work at any time, also in the
  middle of a fight. They can become unusable with a new version of this
  program, the game's own saves in the Scoutcraft do not.
- View distance and Objects, see above. They are remembered.
- Symbols... explains the symbols on the modules and the displays of the rover.
  In a wide window that is also left and right of the menu.

## Running

You need the disk image, which is not included. The supported one is the
Remember release (`KORONISR.D64`, main program `KORONIS RIFT+`).

    nix run .#with-vice-roms -- --skip-intro ../KORONISR.D64

The C64 ROMs are not included either, that package takes them from VICE. The
default package needs `--rom-dir` or `$KORONISRIFT_ROM_DIR`. See `--help` for
all options.

| Key              | Function                             |
|------------------|--------------------------------------|
| Cursor keys      | Joystick (port 1)                    |
| Ctrl             | Fire                                 |
| Space            | Pause                                |
| Escape           | RUN/STOP, quits the game when paused |
| F2               | New or original graphics             |
| Tab              | Fast forward while held              |
| F9               | Swap joystick port                   |
| F10              | Menu                                 |
| F11              | Fullscreen                           |
| F12              | With `--vr`: look straight ahead     |

With a gamepad the rover does not follow the crosshair, both can be used at the
same time:

| Gamepad                  | In a rift                                       |
|--------------------------|-------------------------------------------------|
| Left stick               | Drive and turn, faster the further it is moved  |
| Right stick              | Move the crosshair                              |
| A, right shoulder or trigger | Shoot                                       |
| D-pad                    | Select a button, up and down change the row     |
| X                        | Press the selected button                       |
| Start                    | Menu, A selects and B goes back                 |
| Back                     | New or original graphics                        |
| Press right stick        | With `--vr`: look straight ahead                |

A and X are the lower and left one of the four buttons, whatever is printed on
them. Everywhere else sticks and D-pad are the joystick, A and X are fire. The
buttons of the upper row are not available while saucers attack.

With the keyboard the rover turns if the crosshair is at the left or right
border, starts to drive if it is at the top and stops if it is at the bottom. To
use the buttons below the view while driving, move the crosshair to the
bottom and press fire while still holding down.

Saved games are stored in `~/.local/share/koronisrift/`, those of the menu in
`states/` there. The disk image is never written to.

## Building

    nix develop
    cmake -B build -G Ninja && cmake --build build && ctest --test-dir build

OpenXR is used if CMake finds its loader, `-DKORONIS_OPENXR=OFF` turns it off.

## Development

`koronis-headless` runs the game from a script, faster than real time and
always with the same result. This reaches the surface of the first rift:

    build/koronis-headless ROM_DIR ../KORONISR.D64 SAVE_DIR skip-intro \
      run:25 joy:10 run:.3 joy:0 run:40 joy:10 run:.4 joy:0 run:80 \
      joy:10 run:.3 joy:0 run:50 shot:rift.ppm ram:rift.bin

What is known about the game is in [docs/engine.md](docs/engine.md). The tools
work on what `koronis-headless` writes, the game's code is not part of this
repository:

    # record 10 seconds and save the RAM at a fixed point of the main loop
    ... joy:1 trace:10:rift.trace until:08ad ram:rift.bin

    # disassemble what was executed, with names from docs/symbols.txt
    tools/disasm.py rift.bin -t rift.trace -s docs/symbols.txt > rift.asm

    # compare the game's terrain with our model of it, or print the map
    tools/terrain.py rift.bin
    tools/terrain.py --map rift.bin

`gl:FILE.ppm` instead of `shot:` gives a screenshot of the new graphics, with
solid models after `objects:3d`. `vr:0,0,64:FILE.ppm` shows both eyes of a headset.
`menu:KEYS` uses the menu: `menu:daa` makes a new savegame in `SAVE_DIR`, and
`menu:ddaa` loads the newest one, which is faster than playing to that point.

The files on the disk:

- The data files `RA.` to `RT.` are the 20 rifts. `SP.`, `SC.` and `ST.` are
  loaded with the title screen and again for the Scoutcraft.
- Files are compressed. The loader at `$02A7` reads them bytewise with the
  KERNAL's `ACPTR` (`$EE13`) and unpacks them on the fly.
- `SI.`, the colors of the Scoutcraft, and the saved games `SG.` are not
  compressed, `$0179` loads them with the KERNAL's `LOAD` (`$FFD5`).
- During the game the KERNAL is banked out, it is only used for disk access.
