// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

// Tests the gamepad controls on made up memory of the game

#include <cstdio>
#include <cstdlib>
#include <memory>

#include "rift_controls.hpp"

#define CHECK(expr)                                                      \
  do {                                                                   \
    if (!(expr)) {                                                       \
      fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #expr); \
      return EXIT_FAILURE;                                               \
    }                                                                    \
  } while (false)

int main()
{
  auto const sys = std::make_unique<c64_t>();
  uint8_t* ram = sys->ram;
  RiftControls controls;

  // Not in a rift: the gamepad is a joystick
  PadState pad;
  pad.move_y = 1;
  pad.left = true;
  pad.action = true;
  CHECK(controls.set_pad(pad, ram) ==
        (C64_JOYSTICK_UP | C64_JOYSTICK_LEFT | C64_JOYSTICK_BTN));

  ram[0x0890] = 0x20; // main loop
  ram[0x0891] = 0xcb;
  ram[0x0892] = 0x1a;
  ram[0x08ce] = 0x8d;
  ram[0x08cf] = 0xb9;
  ram[0x08d0] = 0xfe;
  uint8_t& fire_latch = ram[0xfe8e];
  uint8_t& joystick = ram[0xfeba];
  uint8_t& mode = ram[0xfee7];
  uint8_t& upper = ram[0xfee8];
  uint8_t& lower = ram[0xfee9];
  ram[0xfebb] = 4;    // turn rate
  ram[0xfee1] = 0x80; // crosshair
  ram[0xfee2] = 0x30;
  ram[0xfeea] = 1; // last buttons
  ram[0xfeeb] = 5;
  // One run of the interrupt, returns the mode in which fire was pressed or -1
  auto const tick = [&] {
    joystick = 0xff;
    controls.on_instruction(0x22e9, *sys);
    controls.on_instruction(0x22ec, *sys);
    controls.on_instruction(0x22ef, *sys);
    int const pressed = fire_latch == 0xff && !(joystick & C64_JOYSTICK_BTN) ? mode : -1;
    controls.on_instruction(0x22f2, *sys);
    return pressed;
  };
  auto const steer = [&] {
    ram[0xfe94] = 40; // the game has calculated the speed
    controls.on_instruction(0x1be2, *sys);
  };

  // The first menu of the ship, before the game sets the flag for it
  mode = 0x80;
  controls.on_instruction(0x22e9, *sys);
  CHECK(mode == 0x80);
  CHECK(controls.set_pad(pad, ram) != 0);
  controls.on_instruction(0x0890, *sys);

  // Untouched as long as no gamepad is used
  RiftControls unused;
  unused.on_instruction(0x0890, *sys);
  CHECK(unused.set_pad({}, ram) == 0);
  mode = 0x80;
  unused.on_instruction(0x22e9, *sys);
  CHECK(mode == 0x80);

  // Drive, turn and aim at once
  pad = {};
  pad.move_x = -1;
  pad.move_y = 0.35f;
  pad.aim_x = 1;
  CHECK(controls.set_pad(pad, ram) == 0);
  CHECK(tick() == -1);
  steer();
  CHECK(mode == 0);
  CHECK(ram[0xfe92] == 0xfc && ram[0xfe8d] == 1 && ram[0xfe94] == 19);
  CHECK(ram[0xfee1] == 0x84 && ram[0xfee2] == 0x30);
  for (int i = 0; i < 100; ++i) {
    tick();
  }
  CHECK(ram[0xfee1] == 0xd0);
  controls.set_pad({}, ram);
  tick();
  steer();
  CHECK(ram[0xfe92] == 0 && ram[0xfe8d] == 0 && ram[0xfe94] == 0);
  CHECK(ram[0xfee1] == 0xd0);

  // Buttons: one step for each press, one action for each press
  pad = {};
  pad.right = true;
  controls.set_pad(pad, ram);
  tick();
  tick();
  CHECK(upper == 1);
  pad = {};
  pad.action = true;
  controls.set_pad(pad, ram);
  CHECK(tick() == 0x80);
  CHECK(mode == 0);
  fire_latch = 0;
  CHECK(tick() == -1);
  controls.set_pad({}, ram);
  tick();

  // While saucers attack only the lower row can be used
  ram[0xff21] = 0x80;
  controls.set_pad(pad, ram);
  CHECK(tick() == -1);
  pad.action = false;
  pad.down = true;
  controls.set_pad(pad, ram);
  tick();
  pad.down = false;
  pad.right = true;
  controls.set_pad(pad, ram);
  tick();
  CHECK(lower == 1 && upper == 1);
  pad.right = false;
  pad.action = true;
  controls.set_pad(pad, ram);
  CHECK(tick() == 1);

  // The ship needs the cursor on its buttons
  ram[0xffcb] = 1;
  mode = 0x80;
  tick();
  CHECK(mode == 0x80);
  ram[0xffcb] = 0;

  // The joystick takes over
  controls.set_pad({}, ram);
  controls.release();
  controls.set_pad({}, ram);
  tick();
  mode = 0x80;
  tick();
  CHECK(mode == 0x80);
  return EXIT_SUCCESS;
}
