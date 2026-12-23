// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#include "shapes.hpp"

#include <algorithm>
#include <cmath>

namespace {

constexpr uint16_t SHAPE_TABLE = 0x36b7;

} // namespace

Shape read_shape(uint8_t const* ram, int number)
{
  int const entry = SHAPE_TABLE + number * 2;
  int const data = ram[entry] | ram[entry + 1] << 8;

  Shape shape{};
  size_t out = 0;
  auto const put = [&](int color) {
    if (out < shape.size()) {
      shape[out++] = static_cast<uint8_t>(color & 3);
    }
  };
  // Length, then the packed bytes from the last to the first
  for (int i = ram[data]; i > 0; --i) {
    int const value = ram[(data + i) & 0xffff];
    if (value & 0x80) {
      put(value >> 4);
      put(value >> 2);
      put(value);
    } else {
      for (int n = value >> 2; n >= 0; --n) {
        put(value);
      }
    }
  }
  return shape;
}

std::vector<uint8_t> smooth_shape(Shape const& shape)
{
  constexpr int WIDTH = SHAPE_WIDTH * SHAPE_SCALE_X;
  constexpr int HEIGHT = SHAPE_HEIGHT * SHAPE_SCALE_Y;
  auto const color_at = [&](int x, int y) {
    bool const inside = x >= 0 && x < SHAPE_WIDTH && y >= 0 && y < SHAPE_HEIGHT;
    return inside ? shape[static_cast<size_t>(y * SHAPE_WIDTH + x)] : uint8_t{0};
  };

  std::vector<uint8_t> image(static_cast<size_t>(WIDTH) * HEIGHT * 4);
  for (int y = 0; y < HEIGHT; ++y) {
    for (int x = 0; x < WIDTH; ++x) {
      // Interpolate each color on its own, the strongest one gets the pixel
      double const sx = (x + 0.5) / SHAPE_SCALE_X - 0.5;
      double const sy = (y + 0.5) / SHAPE_SCALE_Y - 0.5;
      int const x0 = static_cast<int>(std::floor(sx));
      int const y0 = static_cast<int>(std::floor(sy));
      double const fx = sx - x0;
      double const fy = sy - y0;
      std::array<double, 4> weight{};
      weight[color_at(x0, y0)] += (1 - fx) * (1 - fy);
      weight[color_at(x0 + 1, y0)] += fx * (1 - fy);
      weight[color_at(x0, y0 + 1)] += (1 - fx) * fy;
      weight[color_at(x0 + 1, y0 + 1)] += fx * fy;
      auto const color = std::max_element(weight.begin(), weight.end()) - weight.begin();
      if (color != 0) {
        size_t const i = (static_cast<size_t>(y) * WIDTH + static_cast<size_t>(x)) * 4;
        image[i + static_cast<size_t>(color) - 1] = 255;
        image[i + 3] = 255;
      }
    }
  }
  return image;
}
