// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#include "rift_controls.hpp"

#include <algorithm>
#include <cmath>

#include "rift.hpp"

namespace {

constexpr uint16_t TICK_AIM = 0x22e9;    // before the automatic aiming
constexpr uint16_t TICK_CURSOR = 0x22ec; // before the joystick moves the crosshair
constexpr uint16_t TICK_FIRE = 0x22ef;   // before the fire button
constexpr uint16_t TICK_DONE = 0x22f2;

constexpr uint16_t BUTTON_COLORS = 0x255a; // addresses in the color RAM
constexpr uint16_t DRIVING = 0xfe8d;
constexpr uint16_t FIRE_LATCH = 0xfe8e; // 0xff if fire was not pressed
constexpr uint16_t TURN = 0xfe92;
constexpr uint16_t SPEED = 0xfe94;
constexpr uint16_t JOYSTICK = 0xfeba; // 0 is pressed
constexpr uint16_t TURN_RATE = 0xfebb;
constexpr uint16_t CROSSHAIR_X = 0xfee1;
constexpr uint16_t CROSSHAIR_Y = 0xfee2;
constexpr uint16_t CROSSHAIR_SPEED_X = 0xfee3;
constexpr uint16_t CROSSHAIR_SPEED_Y = 0xfee4;
constexpr uint16_t CURSOR_MODE = 0xfee7;
constexpr uint16_t UPPER_BUTTON = 0xfee8;
constexpr uint16_t LOWER_BUTTON = 0xfee9;
constexpr uint16_t UPPER_BUTTON_LAST = 0xfeea;
constexpr uint16_t LOWER_BUTTON_LAST = 0xfeeb;
constexpr uint16_t ENEMIES = 0xff21; // negative: message instead of the upper buttons
constexpr uint16_t GAME_OVER = 0xff09;
constexpr uint16_t BUSY = 0xff65;    // two bytes
constexpr uint16_t IN_SHIP = 0xffca;
constexpr uint16_t CALLING_SHIP = 0xffcb;

constexpr uint8_t MODE_CROSSHAIR = 0;
constexpr uint8_t MODE_LOWER = 1;
constexpr uint8_t MODE_UPPER = 0x80;

constexpr int ACTION_TICKS = 25; // 0.5 seconds

bool has_upper_buttons(uint8_t const* ram)
{
  return !(ram[ENEMIES] & 0x80);
}

uint8_t direction_bits(float x, float y)
{
  uint8_t bits = 0;
  if (y > 0) { bits |= C64_JOYSTICK_UP; }
  if (y < 0) { bits |= C64_JOYSTICK_DOWN; }
  if (x < 0) { bits |= C64_JOYSTICK_LEFT; }
  if (x > 0) { bits |= C64_JOYSTICK_RIGHT; }
  return bits;
}

/** Digital direction, only if the stick is moved far enough */
float digital(float value)
{
  return std::abs(value) > 0.4f ? value : 0;
}

uint8_t move(uint8_t position, float amount, float& rest, int min, int max)
{
  float const target = static_cast<float>(position) + rest + amount;
  float const whole = std::floor(target);
  rest = target - whole;
  return static_cast<uint8_t>(std::clamp(static_cast<int>(whole), min, max));
}

} // namespace

bool PadState::idle() const
{
  return move_x == 0 && move_y == 0 && aim_x == 0 && aim_y == 0 && !up && !down && !left &&
         !right && !fire && !action;
}

bool RiftControls::is_driving(uint8_t const* ram) const
{
  // The ship expects the cursor to stay on the buttons
  return m_in_rift && is_rift_code(ram) && ram[IN_SHIP] == 0 && ram[CALLING_SHIP] == 0 &&
         ram[GAME_OVER] == 0;
}

uint8_t RiftControls::set_pad(PadState const& pad, uint8_t const* ram)
{
  m_pad = pad;
  if (m_released) {
    m_active = false; // the button colors are cleared at the next tick
  }
  if (!pad.idle()) {
    m_active = true;
    m_released = false;
  }

  if (is_driving(ram)) {
    return pad.fire ? C64_JOYSTICK_BTN : 0;
  }
  uint8_t bits = direction_bits(digital(pad.move_x), digital(pad.move_y)) |
                 direction_bits(digital(pad.aim_x), digital(pad.aim_y));
  if (pad.up) { bits |= C64_JOYSTICK_UP; }
  if (pad.down) { bits |= C64_JOYSTICK_DOWN; }
  if (pad.left) { bits |= C64_JOYSTICK_LEFT; }
  if (pad.right) { bits |= C64_JOYSTICK_RIGHT; }
  if (pad.fire || pad.action) { bits |= C64_JOYSTICK_BTN; }
  return bits;
}

void RiftControls::handle(uint16_t addr, c64_t& sys)
{
  uint8_t* ram = sys.ram;
  if (!is_driving(ram)) {
    m_previous = m_pad;
    m_action_ticks = 0;
    m_in_action = false;
    return;
  }
  if (!m_active) {
    if (m_released && addr == TICK_AIM) {
      navigate(sys);
      m_released = false;
    }
    return;
  }

  switch (addr) {
  case STEERING_DONE:
    steer(ram);
    break;
  case TICK_AIM:
    navigate(sys);
    // Tells the automatic aiming to not interfere
    ram[JOYSTICK] &= static_cast<uint8_t>(~direction_bits(m_pad.aim_x, m_pad.aim_y));
    break;
  case TICK_CURSOR:
    m_crosshair_x = ram[CROSSHAIR_X];
    m_crosshair_y = ram[CROSSHAIR_Y];
    break;
  case TICK_FIRE:
    aim(ram);
    begin_action(ram);
    break;
  case TICK_DONE:
    end_action(ram);
    break;
  default:
    break;
  }
}

void RiftControls::steer(uint8_t* ram) const
{
  // The game has set all this from the position of the crosshair
  float const amount = std::abs(m_pad.move_x);
  int turn = static_cast<int>(std::lround(static_cast<float>(ram[TURN_RATE]) * amount));
  if (amount > 0) {
    turn = std::max(turn, 1);
  }
  ram[TURN] = static_cast<uint8_t>(m_pad.move_x < 0 ? -turn : turn);

  // Full speed also when steering a bit
  float const speed = std::clamp(m_pad.move_y * 1.4f, 0.0f, 1.0f);
  ram[DRIVING] = speed > 0 ? 1 : 0;
  ram[SPEED] = static_cast<uint8_t>(static_cast<float>(ram[SPEED]) * speed);
}

void RiftControls::navigate(c64_t& sys)
{
  uint8_t* ram = sys.ram;
  bool const upper_buttons = has_upper_buttons(ram);

  if (m_active) {
    // The rover stands still in the other modes
    ram[CURSOR_MODE] = MODE_CROSSHAIR;

    if (m_pad.up && !m_previous.up) { m_lower_row = false; }
    if (m_pad.down && !m_previous.down) { m_lower_row = true; }
    uint8_t& button = ram[m_lower_row ? LOWER_BUTTON : UPPER_BUTTON];
    int const last = ram[m_lower_row ? LOWER_BUTTON_LAST : UPPER_BUTTON_LAST];
    int const step = (m_pad.right && !m_previous.right) - (m_pad.left && !m_previous.left);
    button = static_cast<uint8_t>(std::clamp(button + step, 0, last));

    if (m_pad.action && !m_previous.action && (m_lower_row || upper_buttons)) {
      m_action_ticks = ACTION_TICKS;
    }
  }
  m_previous = m_pad;

  // The table has the low bytes of 6 lower buttons, then their high bytes, and
  // the same for 4 upper ones
  auto const set_color = [&](int table, int count, int index, int width, bool selected) {
    int const addr = ram[BUTTON_COLORS + table + index] |
                     ram[BUTTON_COLORS + table + count + index] << 8;
    for (int i = 0; i < width; ++i) {
      sys.color_ram[(addr + i) & 0x3ff] = selected ? 8 : 0;
    }
  };
  for (int i = 0; i < 6; ++i) {
    set_color(0, 6, i, 3, m_active && m_lower_row && i == ram[LOWER_BUTTON]);
  }
  for (int i = 0; i < 4; ++i) {
    set_color(12, 4, i, 2, m_active && !m_lower_row && upper_buttons && i == ram[UPPER_BUTTON]);
  }
}

void RiftControls::aim(uint8_t* ram)
{
  // Of the 50 per second. The crosshair can be at $30 to $D0 and $05 to $5B.
  constexpr float SPEED_X = 4;
  constexpr float SPEED_Y = 2.5f;

  if (m_pad.aim_x != 0 || m_pad.aim_y != 0) {
    ram[CROSSHAIR_X] = move(m_crosshair_x, m_pad.aim_x * std::abs(m_pad.aim_x) * SPEED_X,
                            m_rest_x, 0x30, 0xd0);
    ram[CROSSHAIR_Y] = move(m_crosshair_y, m_pad.aim_y * std::abs(m_pad.aim_y) * SPEED_Y,
                            m_rest_y, 0x05, 0x5b);
    ram[CROSSHAIR_SPEED_X] = 0;
    ram[CROSSHAIR_SPEED_Y] = 0;
  } else if ((ram[JOYSTICK] & 0x0f) == 0x0f) {
    // The game moves it away from the borders to not steer
    ram[CROSSHAIR_X] = m_crosshair_x;
    ram[CROSSHAIR_Y] = m_crosshair_y;
  }
  // Down and fire would switch to the buttons
  ram[JOYSTICK] |= 0x0f;
}

void RiftControls::begin_action(uint8_t* ram)
{
  if (m_action_ticks == 0) {
    return;
  }
  --m_action_ticks;
  if (ram[BUSY] || ram[BUSY + 1] || !(m_lower_row || has_upper_buttons(ram))) {
    return;
  }
  // The game sees a press of fire in the mode of the button, for this one call
  m_action_ticks = 0;
  m_in_action = true;
  m_fire_latch = ram[FIRE_LATCH];
  ram[FIRE_LATCH] = 0xff;
  ram[JOYSTICK] &= static_cast<uint8_t>(~C64_JOYSTICK_BTN);
  ram[CURSOR_MODE] = m_lower_row ? MODE_LOWER : MODE_UPPER;
}

void RiftControls::end_action(uint8_t* ram)
{
  if (m_in_action) {
    m_in_action = false;
    ram[FIRE_LATCH] = m_fire_latch;
    ram[CURSOR_MODE] = MODE_CROSSHAIR;
  }
}
