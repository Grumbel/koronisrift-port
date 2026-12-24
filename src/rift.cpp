// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#include "rift.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <numbers>

#include "shapes.hpp"

namespace {

constexpr double CELL_HEIGHT = 128; // height units in the size of a cell
constexpr int HULK_HEIGHT = 32;
constexpr double NEAR = RIFT_NEAR;
constexpr double FAR = RIFT_FAR;
constexpr int VIEW_ROW = 6;         // first character row of the 3D view

constexpr uint16_t HEIGHT_TILE = 0x0400;
constexpr uint16_t ALTITUDE = 0xff5d;
constexpr uint16_t HULK_COLOR = 0x7802;
constexpr uint16_t HULK_EXISTS = 0x35fc;
constexpr uint16_t HULK_LAST = 0x77d9;
constexpr uint16_t HULK_X = 0x77da;
constexpr uint16_t HULK_Y = 0x77e2;
constexpr uint16_t RIFT_MAP = 0x780a;
constexpr uint16_t RIFT_MAP_SIZE = 0x190; // up to the last row, 47
constexpr uint16_t SCREEN = 0x8000;
constexpr uint16_t TILT_SLOPE = 0xfb75;
constexpr uint16_t TILT_TABLE = 0xfb55; // 32 entries from left to right
constexpr uint16_t CAMERA_HEADING = 0xfe8f;
constexpr uint16_t CAMERA_X = 0xfea3;
constexpr uint16_t CAMERA_Y = 0xfea5;
constexpr uint16_t CAMERA_HEIGHT = 0xfea8;
constexpr uint16_t FLASH_COUNT = 0xff6a;
constexpr uint16_t FLASH_COLOR = 0xff6c;
constexpr uint16_t SKY_COLOR = 0xff8b;
constexpr uint16_t PAUSED = 0xffec;
constexpr uint16_t SPRITE_2_POINTER = 0xff8c;

// One byte for each of the four objects: two saucers, hulk, robot
constexpr uint16_t OBJECT_ACTIVE = 0xf908;
constexpr uint16_t OBJECT_COLOR = 0xf90c;
constexpr uint16_t OBJECT_SHAPE = 0xf911;
constexpr uint16_t OBJECT_X_FRACTION = 0xf915;
constexpr uint16_t OBJECT_X = 0xf919;
constexpr uint16_t OBJECT_Y_FRACTION = 0xf91d;
constexpr uint16_t OBJECT_Y = 0xf921;
constexpr uint16_t OBJECT_EXPLOSION = 0xf977;
constexpr uint16_t OBJECT_LINES = 0xf97f;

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

RiftObject mix(RiftObject const& a, RiftObject const& b, double t)
{
  constexpr double MAX_STEP = 1; // cells, anything else is a different object
  if (!a.visible || !b.visible || a.kind != b.kind || std::abs(a.x - b.x) > MAX_STEP ||
      std::abs(a.y - b.y) > MAX_STEP) {
    return b;
  }
  RiftObject object = b;
  object.x = mix(a.x, b.x, t);
  object.y = mix(a.y, b.y, t);
  object.lines = mix(a.lines, b.lines, t);
  object.dissolved = mix(a.dissolved, b.dissolved, t);
  return object;
}

RiftView mix(RiftView const& a, RiftView const& b, double t)
{
  RiftView view;
  view.camera = mix(a.camera, b.camera, t);
  for (size_t i = 0; i < view.objects.size(); ++i) {
    view.objects[i] = mix(a.objects[i], b.objects[i], t);
  }
  return view;
}

/** One of the objects the game shows itself */
RiftObject read_object(uint8_t const* ram, int i)
{
  constexpr int LINES_HIDDEN = 0x3c;    // saucer above the window
  constexpr int EXPLOSION_START = 0x28; // counts down
  constexpr int EXPLOSION_DUST = 0x1e;  // only particles from here
  constexpr int ALTITUDE_HIDDEN = 0x74; // too high for objects

  RiftObject object;
  int const explosion = ram[OBJECT_EXPLOSION + i];
  object.kind = i == 2   ? RiftObject::Kind::HULK
                : i == 3 ? RiftObject::Kind::ROBOT
                         : RiftObject::Kind::SAUCER;
  object.visible = ram[OBJECT_ACTIVE + i] && (!explosion || explosion >= EXPLOSION_DUST) &&
                   ram[ALTITUDE] < ALTITUDE_HIDDEN;
  object.x = ram[OBJECT_X + i];
  object.y = ram[OBJECT_Y + i];
  if (object.kind != RiftObject::Kind::HULK) {
    object.x += ram[OBJECT_X_FRACTION + i] / 256.0;
    object.y += ram[OBJECT_Y_FRACTION + i] / 256.0;
    object.lines = static_cast<int8_t>(ram[OBJECT_LINES + i]);
    object.visible &= ram[OBJECT_LINES + i] != LINES_HIDDEN;
  }
  if (explosion) {
    object.lines += explosion - EXPLOSION_START;
    object.dissolved = static_cast<double>(EXPLOSION_START - explosion) /
                       (EXPLOSION_START - EXPLOSION_DUST + 1);
  }
  object.shape = ram[OBJECT_SHAPE + i] & 15;
  object.color = ram[OBJECT_COLOR + i] & 15;
  return object;
}

using EdgeOffsets = std::array<float, Landscape::DETAIL + 1>;

/** Split an edge between two cells like the game does, $10C5. The sum of the
    height bytes decides if the middle moves, and is the height byte for the next
    split. That makes it look random, but it only depends on both ends. */
void split_edge(EdgeOffsets& offsets, int from, int to, uint8_t from_height, uint8_t to_height)
{
  // A quarter of the columns as lines, that is 1/8 of the length
  constexpr float AMOUNT = static_cast<float>(CELL_HEIGHT) / 8 / Landscape::DETAIL;

  if (to - from < 2) {
    return;
  }
  int const middle = (from + to) / 2;
  int const sum = from_height + to_height + 1;
  float offset = (offsets[static_cast<size_t>(from)] + offsets[static_cast<size_t>(to)]) / 2;
  if (sum & 0x80) {
    offset += static_cast<float>(sum & 0x100 ? to - from : from - to) * AMOUNT;
  }
  offsets[static_cast<size_t>(middle)] = offset;
  auto const height = static_cast<uint8_t>(sum);
  split_edge(offsets, from, middle, from_height, height);
  split_edge(offsets, middle, to, height, to_height);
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
  RiftCamera& camera = frame.view.camera;
  camera.x = word(ram, CAMERA_X) / 256.0;
  camera.y = word(ram, CAMERA_Y) / 256.0;
  camera.heading = ram[CAMERA_HEADING] * std::numbers::pi / 128;
  camera.height = ram[CAMERA_HEIGHT];
  camera.tilt = (static_cast<int8_t>(ram[TILT_TABLE + 15]) +
                 static_cast<int8_t>(ram[TILT_TABLE + 16])) /
                2.0;
  // The table has a step for every 8 of 96 units
  camera.roll = static_cast<int16_t>(word(ram, TILT_SLOPE)) / 256.0 * 12;
  frame.ridge_color = ram[SCREEN + VIEW_ROW * 40] >> 4;
  frame.ground_color = sys.color_ram[VIEW_ROW * 40] & 15;

  auto& objects = frame.view.objects;
  for (int i = 0; i < RiftView::GAME_OBJECTS; ++i) {
    objects[static_cast<size_t>(i)] = read_object(ram, i);
  }
  // The game only knows the hulk that is next to the rover
  for (int i = 0; i <= std::min<int>(ram[HULK_LAST], 7); ++i) {
    RiftObject& hulk = objects[static_cast<size_t>(RiftView::GAME_OBJECTS + i)];
    hulk.x = ram[HULK_X + i];
    hulk.y = ram[HULK_Y + i];
    hulk.shape = 8 + i;
    hulk.color = ram[HULK_COLOR + i] & 15;
    bool const active = ram[OBJECT_ACTIVE + 2] && ram[OBJECT_X + 2] == ram[HULK_X + i] &&
                        ram[OBJECT_Y + 2] == ram[HULK_Y + i];
    hulk.visible = ram[HULK_EXISTS + i] && !active;
  }
  frame.robot_sprites = ram[SPRITE_2_POINTER] == 0x15;
  return frame;
}

uint8_t rift_sky_color(uint8_t const* ram)
{
  return ram[ram[FLASH_COUNT] ? FLASH_COLOR : SKY_COLOR] & 15;
}

void rift_matrix(RiftCamera const& camera, float matrix[16])
{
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

void rift_scene_matrix(RiftCamera const& camera, double matrix[16])
{
  double const s = std::sin(camera.heading);
  double const c = std::cos(camera.heading);
  double const side[4] = {c, -s, 0, -camera.x * c + camera.y * s};
  double const depth[4] = {s, c, 0, -camera.x * s - camera.y * c};
  double const up[4] = {0, 0, 1 / CELL_HEIGHT, -camera.height / CELL_HEIGHT};
  for (int i = 0; i < 4; ++i) {
    matrix[i * 4 + 0] = side[i];
    matrix[i * 4 + 1] =
      (96.0 * up[i] + camera.tilt * depth[i] + camera.roll * side[i]) / RIFT_FOCAL_LENGTH;
    matrix[i * 4 + 2] = -depth[i];
    matrix[i * 4 + 3] = i == 3 ? 1 : 0;
  }
}

namespace {

/** Size and place of the game's picture of an object */
struct Placement
{
  double scale;  // 1 if all pixels of the shape are shown
  double lines;  // from the horizon to the bottom
  double nearer; // factor for the depth to not vanish in the ground
};

Placement place_object(RiftCamera const& camera, RiftObject const& object, double distance,
                       double depth)
{
  constexpr double MAX_SIZE = 62; // all pixels of the shape are shown

  // The game has this as table, $5A3B
  double size = 50 / (distance + 0.25);
  double lines = object.lines;
  double nearer = 1;
  switch (object.kind) {
  case RiftObject::Kind::HULK:
    // Stands on the ground, a bit lower as legs are in front of the center
    lines += 96 * (HULK_HEIGHT - camera.height) / CELL_HEIGHT / depth - std::min(size / 10, 3.0);
    nearer = 0.8;
    break;
  case RiftObject::Kind::SAUCER:
    // Always at the height of the camera, the distance to the horizon is that
    // of its size
    lines += std::min(size, 124.0) / 2 + 1;
    nearer = 0.95;
    break;
  case RiftObject::Kind::ROBOT:
    size /= 2;
    nearer = 0.5;
    break;
  }
  return {std::min(size, MAX_SIZE) / MAX_SIZE, lines, nearer};
}

constexpr double MIN_OBJECT_DEPTH = 0.05;

} // namespace

bool rift_sprite(RiftCamera const& camera, RiftObject const& object, RiftSprite& sprite)
{
  constexpr double WINDOW_LINES = 48;
  constexpr double WINDOW_COLUMNS = 40;

  double const dx = object.x - camera.x;
  double const dy = object.y - camera.y;
  double const s = std::sin(camera.heading);
  double const c = std::cos(camera.heading);
  double const depth = dx * s + dy * c;
  if (depth < MIN_OBJECT_DEPTH) {
    return false;
  }
  double const ratio = (dx * c - dy * s) / depth;
  Placement const place = place_object(camera, object, std::hypot(dx, dy), depth);
  double const lines = place.lines + camera.tilt + camera.roll * ratio;
  double const x = 48 * ratio / WINDOW_COLUMNS;
  double const half_width = place.scale * SHAPE_WIDTH / 2 / WINDOW_COLUMNS;
  sprite.left = static_cast<float>(x - half_width);
  sprite.right = static_cast<float>(x + half_width);
  sprite.bottom = static_cast<float>(lines / WINDOW_LINES);
  sprite.top = static_cast<float>((lines + place.scale * SHAPE_HEIGHT) / WINDOW_LINES);
  sprite.z = static_cast<float>((FAR + NEAR) / (FAR - NEAR) -
                                2 * FAR * NEAR / (FAR - NEAR) / (depth * place.nearer));
  sprite.depth = static_cast<float>(depth);
  return true;
}

bool rift_model(RiftCamera const& camera, RiftObject const& object, double time,
                RiftModel& model, bool all_around)
{
  constexpr double SPIN = 0.9;   // radians per second
  constexpr double WOBBLE = 2.1;
  constexpr double LEAN = 0.07;

  double const dx = object.x - camera.x;
  double const dy = object.y - camera.y;
  double const distance = std::hypot(dx, dy);
  double const depth =
    all_around ? distance : dx * std::sin(camera.heading) + dy * std::cos(camera.heading);
  if (depth < MIN_OBJECT_DEPTH) {
    return false;
  }
  // The same place for each heading of the camera, the picture is only like that
  // in the middle of the view
  Placement const place = place_object(camera, object, distance, distance);
  double const line = distance * CELL_HEIGHT / 96;
  model.x = static_cast<float>(object.x);
  model.y = static_cast<float>(object.y);
  model.height = static_cast<float>(camera.height + place.lines * line);
  model.column = static_cast<float>(place.scale * distance / 48);
  model.row = static_cast<float>(place.scale * line);
  model.nearer =
    static_cast<float>(2 * FAR * NEAR / (FAR - NEAR) * (1 / place.nearer - 1));
  model.depth = static_cast<float>(depth);

  double angle = 0; // of the right side, clockwise from +y
  model.lean_x = model.lean_y = 0;
  switch (object.kind) {
  case RiftObject::Kind::HULK:
    // Any direction, but always the same one. The first hulk of the game shows
    // its side.
    angle = std::fmod(object.x * 2.399963 + object.y * 4.1 + 5.1, 2 * std::numbers::pi);
    break;
  case RiftObject::Kind::SAUCER:
    angle = time * SPIN;
    model.lean_x = static_cast<float>(LEAN * std::cos(time * WOBBLE));
    model.lean_y = static_cast<float>(LEAN * std::sin(time * WOBBLE));
    break;
  case RiftObject::Kind::ROBOT:
    // There are pictures for both directions, so it is always seen from the front
    angle = std::atan2(dx, dy) + std::numbers::pi / 2;
    break;
  }
  model.right_x = static_cast<float>(std::sin(angle));
  model.right_y = static_cast<float>(std::cos(angle));
  return true;
}

RiftView RiftMotion::update(RiftFrame const& frame, double time)
{
  constexpr double MAX_DURATION = 0.4;
  constexpr double MAX_STEP = 2; // cells, anything else is a new place

  if (frame.serial != m_serial) {
    RiftCamera const& camera = frame.view.camera;
    bool const jump = m_serial == 0 || std::abs(camera.x - m_to.camera.x) > MAX_STEP ||
                      std::abs(camera.y - m_to.camera.y) > MAX_STEP;
    // Take as long as the game took for its last picture, and a bit more to not
    // stop when the next one is late
    m_duration = std::min((frame.time - m_frame_time) * 1.1, MAX_DURATION);
    m_from = jump ? frame.view : m_shown;
    m_to = frame.view;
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
  constexpr int CELLS_X = CHUNKS_X * CHUNK;
  constexpr int CELLS_Y = CHUNKS_Y * CHUNK;
  constexpr int CORNERS_X = CELLS_X + 1;
  constexpr int CORNERS_Y = CELLS_Y + 1;

  std::vector<uint8_t> corners(static_cast<size_t>(CORNERS_X) * CORNERS_Y);
  auto const corner = [&](int x, int y) -> uint8_t& {
    return corners[static_cast<size_t>(y) * CORNERS_X + static_cast<size_t>(x)];
  };
  for (int y = 0; y < CORNERS_Y; ++y) {
    for (int x = 0; x < CORNERS_X; ++x) {
      corner(x, y) = static_cast<uint8_t>(rift_cell_height(ram, MIN_X + x, MIN_Y + y));
    }
  }
  for (int i = 0; i <= std::min<int>(ram[HULK_LAST], 7); ++i) {
    int const x = ram[HULK_X + i] - MIN_X;
    int const y = ram[HULK_Y + i] - MIN_Y;
    if (ram[HULK_EXISTS + i] && x >= 0 && x < CORNERS_X && y >= 0 && y < CORNERS_Y) {
      corner(x, y) = HULK_HEIGHT;
    }
  }

  auto const edge = [&](int x0, int y0, int x1, int y1) {
    EdgeOffsets offsets{};
    split_edge(offsets, 0, DETAIL, corner(x0, y0), corner(x1, y1));
    return offsets;
  };

  m_heights.assign(static_cast<size_t>(WIDTH) * HEIGHT, 0);
  for (int y = 0; y < CELLS_Y; ++y) {
    for (int x = 0; x < CELLS_X; ++x) {
      EdgeOffsets const south = edge(x, y, x + 1, y);
      EdgeOffsets const north = edge(x, y + 1, x + 1, y + 1);
      EdgeOffsets const west = edge(x, y, x, y + 1);
      EdgeOffsets const east = edge(x + 1, y, x + 1, y + 1);
      // Neighbors calculate the same values for the edge they share
      for (int j = 0; j <= DETAIL; ++j) {
        for (int i = 0; i <= DETAIL; ++i) {
          float const u = static_cast<float>(i) / DETAIL;
          float const v = static_cast<float>(j) / DETAIL;
          float const flat = std::lerp(std::lerp(float(corner(x, y)), float(corner(x + 1, y)), u),
                                       std::lerp(float(corner(x, y + 1)),
                                                 float(corner(x + 1, y + 1)), u),
                                       v);
          // The game has nothing between the edges, blend to the nearest ones
          auto const si = static_cast<size_t>(i);
          auto const sj = static_cast<size_t>(j);
          float const along_x = std::lerp(south[si], north[si], v);
          float const along_y = std::lerp(west[sj], east[sj], u);
          float const du = std::min(u, 1 - u);
          float const dv = std::min(v, 1 - v);
          float const offset = du + dv > 0 ? (along_x * du + along_y * dv) / (du + dv) : 0;
          m_heights[static_cast<size_t>(y * DETAIL + j) * WIDTH +
                    static_cast<size_t>(x * DETAIL + i)] = flat + offset;
        }
      }
    }
  }
}
