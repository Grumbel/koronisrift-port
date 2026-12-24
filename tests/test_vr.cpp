// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

// Tests the geometry of a head-mounted display

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>

#include "rift.hpp"
#include "vr_math.hpp"

#define CHECK(expr)                                                   \
  do {                                                                \
    if (!(expr)) {                                                    \
      fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #expr); \
      return EXIT_FAILURE;                                            \
    }                                                                 \
  } while (false)

namespace {

using Vector = std::array<double, 4>;

Vector transform(vr::Matrix const& m, Vector const& v)
{
  Vector out{};
  for (size_t row = 0; row < 4; ++row) {
    for (size_t col = 0; col < 4; ++col) {
      out[row] += m[col * 4 + row] * v[col];
    }
  }
  return out;
}

bool near(double a, double b)
{
  return std::abs(a - b) < 0.0001;
}

bool near(Vector const& a, Vector const& b)
{
  return near(a[0], b[0]) && near(a[1], b[1]) && near(a[2], b[2]) && near(a[3], b[3]);
}

} // namespace

int main()
{
  constexpr double RIGHT_ANGLE = std::numbers::pi / 2;

  // Turned to the right, x of the seat is ahead. Then up, y is ahead.
  auto eyes = vr::make_eyes(RIGHT_ANGLE, 0, 0, 1, 1);
  CHECK(near(transform(eyes[0].view, {1, 0, 0, 1}), {0, 0, -1, 1}));
  eyes = vr::make_eyes(0, RIGHT_ANGLE, 0, 1, 1);
  CHECK(near(transform(eyes[0].view, {0, 1, 0, 1}), {0, 0, -1, 1}));

  // The left eye sees near things further right, but not those at infinity
  eyes = vr::make_eyes(0, 0, 0.064, 1, 1);
  CHECK(near(transform(eyes[0].view, {0, 0, -1, 1}), {0.032, 0, -1, 1}));
  CHECK(near(transform(eyes[1].view, {0, 0, -1, 1}), {-0.032, 0, -1, 1}));
  CHECK(near(transform(vr::scale_distance(eyes[0].view, 0), {0, 0, -1, 1}), {0, 0, -1, 1}));

  // The new seat has place and direction of the head, but is level
  vr::Matrix const turned = vr::pose(0, std::sin(0.3), 0, std::cos(0.3), {1, 2, 3});
  vr::Matrix const head =
    vr::multiply(turned, vr::pose(std::sin(0.2), 0, 0, std::cos(0.2), {0, 0, 0}));
  vr::Matrix const seat = vr::level_seat(head);
  CHECK(near(transform(seat, {0, 0, 0, 1}), {1, 2, 3, 1}));
  CHECK(near(transform(seat, {0, 1, 0, 0}), {0, 1, 0, 0}));
  CHECK(near(transform(seat, {0, 0, -1, 0}), transform(turned, {0, 0, -1, 0})));
  CHECK(near(transform(vr::inverse(seat), {1, 2, 3, 1}), {0, 0, 0, 1}));

  // An asymmetric picture reaches exactly to its borders
  vr::Eye const eye{{}, -1.2, 0.8, 1.1, -0.9};
  vr::Matrix const projection = vr::projection(eye, 0.1, 10);
  Vector const corner = transform(projection, {-1.2 * 2, 1.1 * 2, -2, 1});
  CHECK(near(corner[0] / corner[3], -1) && near(corner[1] / corner[3], 1) && near(corner[3], 2));
  CHECK(near(transform(projection, {0, 0, -0.1, 1})[2], -0.1));
  CHECK(near(transform(projection, {0, 0, -10, 1})[2], 10));

  // With the field of view of the cockpit window, the scene is the game's picture
  RiftCamera camera;
  camera.x = 70;
  camera.y = 35;
  camera.height = 50;
  camera.heading = 0.4;
  camera.tilt = 5;
  camera.roll = 8;
  float game[16];
  rift_matrix(camera, game);
  vr::Matrix expected{};
  std::copy(game, game + 16, expected.begin());
  vr::Matrix scene{};
  rift_scene_matrix(camera, scene.data());
  double const tan_x = VIEW_WIDTH / 2 * 0.9365 / RIFT_FOCAL_LENGTH;
  double const tan_y = VIEW_HEIGHT / 2 / RIFT_FOCAL_LENGTH;
  vr::Eye const window{{}, -tan_x, tan_x, tan_y, -tan_y};
  vr::Matrix const ours = vr::multiply(vr::projection(window, RIFT_NEAR, RIFT_FAR), scene);
  for (Vector const& point : {Vector{71, 37, 90, 1}, Vector{69.5, 40, 0, 1}}) {
    CHECK(near(transform(ours, point), transform(expected, point)));
  }

  // Models behind the camera are only there if the view is all around
  RiftObject const hulk{true, RiftObject::Kind::HULK, 70, 33, 0, 8, 2, 0};
  RiftModel model;
  CHECK(!rift_model(camera, hulk, 0, model));
  CHECK(rift_model(camera, hulk, 0, model, true) && near(model.depth, 2));
  return EXIT_SUCCESS;
}
