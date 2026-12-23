// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

// Tests projection, camera motion and mesh with made up data

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <vector>

#include "rift.hpp"

#define CHECK(expr)                                                   \
  do {                                                                \
    if (!(expr)) {                                                    \
      fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #expr); \
      return EXIT_FAILURE;                                            \
    }                                                                 \
  } while (false)

namespace {

bool near(double a, double b)
{
  return std::abs(a - b) < 0.01;
}

struct Point
{
  double x, y; // in the game's units, 128/128 is the center
};

Point project(RiftCamera const& camera, double x, double y, double height)
{
  float m[16];
  rift_matrix(camera, m);
  double out[4];
  for (int i = 0; i < 4; ++i) {
    out[i] = m[i] * x + m[4 + i] * y + m[8 + i] * height + m[12 + i];
  }
  return {128 + 40 * out[0] / out[3], 128 + 48 * out[1] / out[3]};
}

} // namespace

int main()
{
  // x = 128 + 48 * side / depth, y = 128 + 96 * up / depth, up is 1/128 cells
  RiftCamera camera;
  camera.x = 70;
  camera.y = 35;
  camera.height = 50;
  Point p = project(camera, 71, 37, 50 + 64);
  CHECK(near(p.x, 128 + 24) && near(p.y, 128 + 24));

  // Heading 90 degrees looks along +x, -y is right
  camera.heading = std::numbers::pi / 2;
  p = project(camera, 72, 34, 50);
  CHECK(near(p.x, 128 + 24) && near(p.y, 128));

  // The horizon goes up by tilt, and by roll for each side/depth
  camera.tilt = 5;
  camera.roll = 8;
  p = project(camera, 72, 34, 50);
  CHECK(near(p.x, 128 + 24) && near(p.y, 128 + 5 + 4));

  // Motion: starts at the first picture, then is continuous
  RiftMotion motion;
  RiftFrame frame;
  frame.serial = 1;
  frame.time = 10;
  frame.camera.x = 70;
  frame.camera.heading = 2 * std::numbers::pi * 250 / 256;
  CHECK(near(motion.update(frame, 10).x, 70));
  frame.serial = 2;
  frame.time = 10.2;
  frame.camera.x = 70.5;
  frame.camera.heading = 2 * std::numbers::pi * 6 / 256;
  CHECK(near(motion.update(frame, 10.2).x, 70));
  RiftCamera const half = motion.update(frame, 10.2 + 0.11);
  CHECK(near(half.x, 70.25));
  CHECK(near(std::remainder(half.heading, 2 * std::numbers::pi), 0)); // the short way
  frame.serial = 3;
  frame.time = 10.31;
  frame.camera.x = 71;
  CHECK(near(motion.update(frame, 10.31).x, 70.25));
  CHECK(near(motion.update(frame, 12).x, 71));
  frame.serial = 4;
  frame.camera.x = 100; // a new place is not a motion
  CHECK(near(motion.update(frame, 12).x, 100));

  // Mesh: same corners as the game's grid, mountains around the map
  std::vector<uint8_t> ram(0x10000);
  for (int i = 0; i < 256; ++i) {
    ram[0x0400 + i] = static_cast<uint8_t>(i * 37);
  }
  ram[0x780a + (10 * 64 + 70) / 8] = 0x80 >> (70 & 7);
  ram[0x77da] = 80; // hulk
  ram[0x77e2] = 20;
  ram[0x35fc] = 1;
  CHECK(rift_cell_height(ram.data(), 70, 10) >= 224);
  CHECK(rift_cell_height(ram.data(), 71, 10) < 64);
  CHECK(rift_cell_height(ram.data(), 63, 10) >= 224);
  Landscape landscape;
  CHECK(landscape.update(ram.data()));
  CHECK(!landscape.update(ram.data()));
  auto const height = [&](int x, int y) {
    return landscape.heights()[static_cast<size_t>((y - Landscape::MIN_Y) * Landscape::DETAIL *
                                                     Landscape::WIDTH +
                                                   (x - Landscape::MIN_X) * Landscape::DETAIL)];
  };
  CHECK(near(height(70, 10), rift_cell_height(ram.data(), 70, 10)));
  CHECK(near(height(71, 10), rift_cell_height(ram.data(), 71, 10)));
  CHECK(near(height(80, 20), 32));
  ram[0x35fc] = 0;
  CHECK(landscape.update(ram.data()));
  CHECK(near(height(80, 20), rift_cell_height(ram.data(), 80, 20)));
  return EXIT_SUCCESS;
}
