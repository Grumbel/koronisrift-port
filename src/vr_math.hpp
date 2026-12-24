// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

// Geometry of a head-mounted display, without OpenXR and OpenGL

#pragma once

#include <array>
#include <cmath>

namespace vr {

/** Column major. Spaces are those of OpenXR: metres, x right, y up, z back */
using Matrix = std::array<double, 16>;

struct Eye
{
  Matrix view{}; // from the seat to the eye
  double left = -1; // tangents of the picture's borders
  double right = 1;
  double top = 1;
  double bottom = -1;
};
using Eyes = std::array<Eye, 2>;

inline Matrix multiply(Matrix const& a, Matrix const& b)
{
  Matrix result{};
  for (size_t col = 0; col < 4; ++col) {
    for (size_t row = 0; row < 4; ++row) {
      for (size_t i = 0; i < 4; ++i) {
        result[col * 4 + row] += a[i * 4 + row] * b[col * 4 + i];
      }
    }
  }
  return result;
}

/** From the space of a unit quaternion and position to the one they are given in */
inline Matrix pose(double x, double y, double z, double w, std::array<double, 3> const& pos)
{
  return {1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0,
          2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 0,
          2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0,
          pos[0], pos[1], pos[2], 1};
}

/** Inverse of a rotation and translation */
inline Matrix inverse(Matrix const& m)
{
  Matrix result{};
  for (size_t col = 0; col < 3; ++col) {
    for (size_t row = 0; row < 3; ++row) {
      result[col * 4 + row] = m[row * 4 + col];
      result[12 + row] -= m[row * 4 + col] * m[12 + col];
    }
  }
  result[15] = 1;
  return result;
}

/** A seat at the place of the head that looks in the same direction, but level */
inline Matrix level_seat(Matrix const& head)
{
  double const yaw = std::atan2(head[8], head[10]);
  return pose(0, std::sin(yaw / 2), 0, std::cos(yaw / 2), {head[12], head[13], head[14]});
}

/** The same view from a head movement multiplied by factor, 0 is for things at infinity */
inline Matrix scale_distance(Matrix view, double factor)
{
  view[12] *= factor;
  view[13] *= factor;
  view[14] *= factor;
  return view;
}

/** To OpenGL's clip space, w is the depth */
inline Matrix projection(Eye const& eye, double near, double far)
{
  double const width = eye.right - eye.left;
  double const height = eye.top - eye.bottom;
  return {2 / width, 0, 0, 0,
          0, 2 / height, 0, 0,
          (eye.right + eye.left) / width, (eye.top + eye.bottom) / height,
          -(far + near) / (far - near), -1,
          0, 0, -2 * far * near / (far - near), 0};
}

/** Eyes of a head at the seat, turned right by yaw and up by pitch in radians */
inline Eyes make_eyes(double yaw, double pitch, double eye_distance, double tan_x, double tan_y)
{
  Matrix const head =
    multiply(pose(0, std::sin(-yaw / 2), 0, std::cos(yaw / 2), {0, 0, 0}),
             pose(std::sin(pitch / 2), 0, 0, std::cos(pitch / 2), {0, 0, 0}));
  Eyes eyes;
  for (size_t i = 0; i < 2; ++i) {
    double const x = (i == 0 ? -0.5 : 0.5) * eye_distance;
    eyes[i] = {inverse(multiply(head, pose(0, 0, 0, 1, {x, 0, 0}))), -tan_x, tan_x, tan_y, -tan_y};
  }
  return eyes;
}

} // namespace vr
