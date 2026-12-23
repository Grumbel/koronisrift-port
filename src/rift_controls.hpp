// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

// Controls for gamepads. The game has one joystick for a crosshair that also
// steers the rover and has to leave the window to use the buttons below. Here
// all of that is separate, see docs/engine.md.

#pragma once

#include <cstdint>

#include "chips.h"

struct PadState
{
  float move_x = 0; // sticks, -1 to 1, right and up are positive
  float move_y = 0;
  float aim_x = 0;
  float aim_y = 0;
  bool up = false;
  bool down = false;
  bool left = false;
  bool right = false;
  bool fire = false;
  bool action = false;

  bool idle() const;
};

class RiftControls
{
public:
  /** Set the state of the gamepad, returns what to press on the joystick */
  uint8_t set_pad(PadState const& pad, uint8_t const* ram);

  /** Give the control back to the joystick until the gamepad is used again */
  void release() { m_released = true; }

  /** To be called for each instruction, before it runs */
  void on_instruction(uint16_t addr, c64_t& sys)
  {
    if (addr == FRAME_BEGIN) {
      m_in_rift = true;
    } else if (addr == GAME_INIT || addr == SHIP_INIT) {
      m_in_rift = false;
    } else if (addr == STEERING_DONE || (addr >= CONTROLS_BEGIN && addr <= CONTROLS_END)) {
      handle(addr, sys);
    }
  }

private:
  static constexpr uint16_t FRAME_BEGIN = 0x0890;
  static constexpr uint16_t GAME_INIT = 0x0b4b; // these two set the cursor mode
  static constexpr uint16_t SHIP_INIT = 0x6f8c;
  static constexpr uint16_t STEERING_DONE = 0x1be2;
  static constexpr uint16_t CONTROLS_BEGIN = 0x22e9;
  static constexpr uint16_t CONTROLS_END = 0x22f2;

  bool is_driving(uint8_t const* ram) const;
  void handle(uint16_t addr, c64_t& sys);
  void steer(uint8_t* ram) const;
  void navigate(c64_t& sys);
  void aim(uint8_t* ram);
  void begin_action(uint8_t* ram);
  void end_action(uint8_t* ram);

  PadState m_pad;
  PadState m_previous; // when the buttons were last handled
  bool m_in_rift = false; // the flag of the game for the ship is set too late
  bool m_active = false;
  bool m_released = false;
  bool m_lower_row = false;
  int m_action_ticks = 0; // how long to still try the action
  bool m_in_action = false;
  uint8_t m_fire_latch = 0;
  uint8_t m_crosshair_x = 0; // before the game has moved it
  uint8_t m_crosshair_y = 0;
  float m_rest_x = 0; // fractions of the movement
  float m_rest_y = 0;
};
