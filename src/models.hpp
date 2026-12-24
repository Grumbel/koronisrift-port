// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

// Solid models of robot, saucers and hulks, made from the game's pictures

#pragma once

#include <vector>

#include "shapes.hpp"

/** Width of a pixel of a shape divided by its height, as seen on the screen */
constexpr float SHAPE_PIXEL_ASPECT = 4 * 0.9365f;

struct ModelVertex
{
  float x, y, z;    // columns from the center, rows from the bottom, columns to the front
  float nx, ny, nz; // normal, in units that are the same in all directions
  // To find the color in the picture, see the shader
  float around_x, around_z; // position in the section, 1 is the outside
  float center, half_width; // columns of the picture
  float row;                // of the picture
  float fold;               // part of the width that is seen from the front
};

/** Triangles. Each row of a part becomes a section, round for bodies and legs,
    flatter for what sticks out to the side. */
std::vector<ModelVertex> build_model(Shape const& shape);
