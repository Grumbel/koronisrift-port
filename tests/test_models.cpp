// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

// Tests the solid models with made up shapes

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "models.hpp"

#define CHECK(expr)                                                      \
  do {                                                                   \
    if (!(expr)) {                                                       \
      fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #expr); \
      return EXIT_FAILURE;                                               \
    }                                                                    \
  } while (false)

namespace {

void fill(Shape& shape, int left, int right, int bottom, int top)
{
  for (int y = bottom; y < top; ++y) {
    for (int x = left; x < right; ++x) {
      shape[static_cast<size_t>(y * SHAPE_WIDTH + x)] = 2;
    }
  }
}

/** Largest distance from the plane of the picture, for rows from bottom to top */
float depth(std::vector<ModelVertex> const& model, float bottom, float top, float left = -12,
            float right = 12)
{
  float result = 0;
  for (auto const& v : model) {
    if (v.y > bottom && v.y < top && v.x > left && v.x < right) {
      result = std::max(result, std::abs(v.z));
    }
  }
  return result;
}

bool near(float a, float b)
{
  return std::abs(a - b) < 0.01f;
}

} // namespace

int main()
{
  Shape shape{};
  CHECK(build_model(shape).empty());

  // A column is round, inside of the picture, and the normals point away from it
  fill(shape, 8, 16, 0, 20);
  auto model = build_model(shape);
  CHECK(!model.empty() && model.size() % 3 == 0);
  CHECK(near(depth(model, 0, 20), 4));
  for (auto const& v : model) {
    CHECK(std::abs(v.x) <= 4.01f && v.y >= 0 && v.y <= 20);
    CHECK(near(std::hypot(v.nx, v.ny, v.nz), 1));
    CHECK(v.nx * v.x + v.nz * v.z >= -0.01f);
  }

  // All pixels set, and single ones in the corners
  shape.fill(1);
  CHECK(!build_model(shape).empty());
  shape.fill(0);
  shape.front() = shape.back() = 3;
  for (auto const& v : build_model(shape)) {
    CHECK(std::isfinite(v.nx) && std::isfinite(v.ny) && std::isfinite(v.nz));
  }

  // Hips above two legs are as deep as the body on them, not as they are wide
  shape.fill(0);
  fill(shape, 2, 5, 0, 10);
  fill(shape, 19, 22, 0, 10);
  fill(shape, 2, 22, 10, 14);
  fill(shape, 9, 15, 14, 30);
  model = build_model(shape);
  CHECK(near(depth(model, 10, 14), 3) && near(depth(model, 14, 30), 3));
  CHECK(near(depth(model, 0, 9), 1.5f));

  // A barrel at the side of a body is thin
  shape.fill(0);
  fill(shape, 10, 22, 0, 30);
  fill(shape, 2, 10, 14, 17);
  model = build_model(shape);
  CHECK(depth(model, 13, 18, -12, -3) < 0.6f);
  CHECK(depth(model, 0, 30) > 3);
  return EXIT_SUCCESS;
}
