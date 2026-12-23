// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

// The game's pictures of robot, saucers and hulks, see docs/engine.md

#pragma once

#include <array>
#include <cstdint>
#include <vector>

constexpr int SHAPE_COUNT = 16;
constexpr int SHAPE_WIDTH = 24;  // pixels, each as wide as 4 pixels of the screen
constexpr int SHAPE_HEIGHT = 42; // lines

/** Pixels from the bottom to the top: 0 transparent, 1 black, 2 color of the
    object, 3 white */
using Shape = std::array<uint8_t, SHAPE_WIDTH * SHAPE_HEIGHT>;

/** Unpack a shape, the rest is transparent if the data is broken */
Shape read_shape(uint8_t const* ram, int number);

constexpr int SHAPE_SCALE_X = 16;
constexpr int SHAPE_SCALE_Y = 8;

/** Enlarge with smooth outlines. Bytes R, G, B, A for each pixel are the
    coverage with black, object color, white and with any of them. */
std::vector<uint8_t> smooth_shape(Shape const& shape);
