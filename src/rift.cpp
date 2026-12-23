// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#include "rift.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <numbers>

namespace {

constexpr double CELL_HEIGHT = 128; // height units in the size of a cell
constexpr int HULK_HEIGHT = 32;
constexpr int VIEW_ROW = 6;         // first character row of the 3D view

constexpr uint16_t HEIGHT_TILE = 0x0400;
constexpr uint16_t HULK_EXISTS = 0x35fc;
constexpr uint16_t HULK_LAST = 0x77d9;
constexpr uint16_t HULK_X = 0x77da;
constexpr uint16_t HULK_Y = 0x77e2;
constexpr uint16_t RIFT_MAP = 0x780a;
constexpr uint16_t RIFT_MAP_SIZE = 0x190; // up to the last row, 47
constexpr uint16_t SCREEN = 0x8000;
constexpr uint16_t TILT_SLOPE = 0xfb75;
constexpr uint16_t TILT = 0xfb77;
constexpr uint16_t CAMERA_HEADING = 0xfe8f;
constexpr uint16_t CAMERA_X = 0xfea3;
constexpr uint16_t CAMERA_Y = 0xfea5;
constexpr uint16_t CAMERA_HEIGHT = 0xfea8;
constexpr uint16_t FLASH_COUNT = 0xff6a;
constexpr uint16_t FLASH_COLOR = 0xff6c;
constexpr uint16_t SKY_COLOR = 0xff8b;
constexpr uint16_t PAUSED = 0xffec;

int word(uint8_t const* ram, uint16_t addr)
{
  return ram[addr] | ram[addr + 1] << 8;
}

double mix(double a, double b, double t)
{
  return a + (b - a) * t;
}

double mix_angle(double a, double b, double t)
{
  return a + std::remainder(b - a, 2 * std::numbers::pi) * t;
}

RiftCamera mix(RiftCamera const& a, RiftCamera const& b, double t)
{
  return {mix(a.x, b.x, t),           mix(a.y, b.y, t),       mix_angle(a.heading, b.heading, t),
          mix(a.height, b.height, t), mix(a.tilt, b.tilt, t), mix(a.roll, b.roll, t)};
}

/** Random but fixed number from -1 to 1 for a vertex */
float noise(int x, int y)
{
  auto h = static_cast<uint32_t>(x) * 0x9e3779b1u ^ static_cast<uint32_t>(y) * 0x85ebca77u;
  h = (h ^ h >> 15) * 0x2c1b3c6du;
  h = (h ^ h >> 12) * 0x297a2d39u;
  h ^= h >> 15;
  return static_cast<float>(h & 0xffff) / 32767.5f - 1.0f;
}

} // namespace

bool is_rift_code(uint8_t const* ram)
{
  constexpr uint8_t FRAME_BEGIN[] = {0x20, 0xcb, 0x1a};             // jsr move_rover
  constexpr uint8_t FRAME_DONE[] = {0x8d, 0xb9, 0xfe};              // sta swap_request
  return std::equal(std::begin(FRAME_BEGIN), std::end(FRAME_BEGIN), ram + 0x0890) &&
         std::equal(std::begin(FRAME_DONE), std::end(FRAME_DONE), ram + RIFT_FRAME_DONE);
}

bool is_rift_paused(uint8_t const* ram)
{
  return ram[PAUSED] != 0;
}

RiftFrame read_rift_frame(c64_t const& sys)
{
  uint8_t const* ram = sys.ram;
  RiftFrame frame;
  frame.camera.x = word(ram, CAMERA_X) / 256.0;
  frame.camera.y = word(ram, CAMERA_Y) / 256.0;
  frame.camera.heading = ram[CAMERA_HEADING] * std::numbers::pi / 128;
  frame.camera.height = ram[CAMERA_HEIGHT];
  frame.camera.tilt = static_cast<int8_t>(ram[TILT]);
  // The table has a step for every 8 of 96 units
  frame.camera.roll = static_cast<int16_t>(word(ram, TILT_SLOPE)) / 256.0 * 12;
  frame.ridge_color = ram[SCREEN + VIEW_ROW * 40] >> 4;
  frame.ground_color = sys.color_ram[VIEW_ROW * 40] & 15;
  return frame;
}

uint8_t rift_sky_color(uint8_t const* ram)
{
  return ram[ram[FLASH_COUNT] ? FLASH_COLOR : SKY_COLOR] & 15;
}

void rift_matrix(RiftCamera const& camera, float matrix[16])
{
  constexpr double NEAR = 0.03;
  constexpr double FAR = 40;
  double const s = std::sin(camera.heading);
  double const c = std::cos(camera.heading);

  // Rows of world to (side, up, depth) in cells
  double const side[4] = {c, -s, 0, -camera.x * c + camera.y * s};
  double const depth[4] = {s, c, 0, -camera.x * s - camera.y * c};
  double const up[4] = {0, 0, 1 / CELL_HEIGHT, -camera.height / CELL_HEIGHT};

  // x = 48 * side / depth of 40 columns, y = 96 * up / depth of 48 lines
  for (int i = 0; i < 4; ++i) {
    double const w = i == 3 ? 1 : 0;
    matrix[i * 4 + 0] = static_cast<float>(48.0 / 40.0 * side[i]);
    matrix[i * 4 + 1] = static_cast<float>(
      (96.0 * up[i] + camera.tilt * depth[i] + camera.roll * side[i]) / 48.0);
    matrix[i * 4 + 2] = static_cast<float>((FAR + NEAR) / (FAR - NEAR) * depth[i] -
                                           2 * FAR * NEAR / (FAR - NEAR) * w);
    matrix[i * 4 + 3] = static_cast<float>(depth[i]);
  }
}

RiftCamera RiftMotion::update(RiftFrame const& frame, double time)
{
  constexpr double MAX_DURATION = 0.4;
  constexpr double MAX_STEP = 2; // cells, anything else is a new place

  if (frame.serial != m_serial) {
    bool const jump = m_serial == 0 || std::abs(frame.camera.x - m_to.x) > MAX_STEP ||
                      std::abs(frame.camera.y - m_to.y) > MAX_STEP;
    // Take as long as the game took for its last picture, and a bit more to not
    // stop when the next one is late
    m_duration = std::min((frame.time - m_frame_time) * 1.1, MAX_DURATION);
    m_from = jump ? frame.camera : m_shown;
    m_to = frame.camera;
    m_start_time = time;
    m_frame_time = frame.time;
    m_serial = frame.serial;
  }
  double const t = m_duration > 0 ? (time - m_start_time) / m_duration : 1;
  m_shown = mix(m_from, m_to, std::clamp(t, 0.0, 1.0));
  return m_shown;
}

int rift_cell_height(uint8_t const* ram, int x, int y)
{
  uint8_t const value = ram[HEIGHT_TILE + ((x + 4 + 16 * (y + 4)) & 0xff)];
  bool mountain = true; // around the map
  if (x >= 64 && x < 128 && y >= -1 && y <= 46) {
    int const bit = y * 64 + x;
    mountain = ram[RIFT_MAP + (bit >> 3)] & 0x80 >> (bit & 7);
  }
  return mountain ? 0x80 | (value | 0xc0) >> 1 : (value & 0x7f) >> 1;
}

bool Landscape::update(uint8_t const* ram)
{
  std::vector<uint8_t> source;
  auto const add = [&](uint16_t addr, int size) {
    source.insert(source.end(), ram + addr, ram + addr + size);
  };
  add(HEIGHT_TILE, 0x100);
  add(RIFT_MAP, RIFT_MAP_SIZE);
  add(HULK_LAST, 1 + 8 + 8);
  add(HULK_EXISTS, 8);
  if (source == m_source) {
    return false;
  }
  m_source = std::move(source);
  build(ram);
  return true;
}

void Landscape::build(uint8_t const* ram)
{
  // How much the middle between two mountain vertices moves, in height units
  // for a distance of one cell. The game uses 16.
  constexpr float ROUGHNESS = 50;

  size_t const size = static_cast<size_t>(WIDTH) * HEIGHT;
  m_heights.assign(size, 0);
  std::vector<float> mountain(size, 0);
  auto const index = [](int x, int y) { return static_cast<size_t>(y) * WIDTH + x; };

  for (int y = 0; y < HEIGHT; y += DETAIL) {
    for (int x = 0; x < WIDTH; x += DETAIL) {
      int const cell_x = MIN_X + x / DETAIL;
      int const cell_y = MIN_Y + y / DETAIL;
      int height = rift_cell_height(ram, cell_x, cell_y);
      for (int i = 0; i <= std::min<int>(ram[HULK_LAST], 7); ++i) {
        if (ram[HULK_EXISTS + i] && ram[HULK_X + i] == cell_x && ram[HULK_Y + i] == cell_y) {
          height = HULK_HEIGHT;
        }
      }
      m_heights[index(x, y)] = static_cast<float>(height);
      mountain[index(x, y)] = height & 0x80 ? 1 : 0;
    }
  }

  // Midpoint displacement like in the game, but in the world and not on the screen
  for (int step = DETAIL; step > 1; step /= 2) {
    int const half = step / 2;
    float const amount = ROUGHNESS * static_cast<float>(step) / DETAIL;
    auto const split = [&](int x, int y, int dx, int dy) {
      size_t const a = index(x - dx, y - dy);
      size_t const b = index(x + dx, y + dy);
      size_t const i = index(x, y);
      float const m = std::min(mountain[a], mountain[b]);
      mountain[i] = (mountain[a] + mountain[b]) / 2;
      m_heights[i] = (m_heights[a] + m_heights[b]) / 2 + m * amount * noise(x, y);
    };
    for (int y = 0; y < HEIGHT; y += step) {
      for (int x = half; x < WIDTH; x += step) {
        split(x, y, half, 0);
      }
    }
    for (int y = half; y < HEIGHT; y += step) {
      for (int x = 0; x < WIDTH; x += half) {
        split(x, y, 0, half);
      }
    }
  }
}
