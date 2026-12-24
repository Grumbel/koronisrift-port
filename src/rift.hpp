// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

// The game's data while driving in a rift, see docs/engine.md

#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "chips.h"

constexpr uint16_t RIFT_FRAME_DONE = 0x08ce;  // main loop asks to show the picture
constexpr uint16_t RIFT_FRAME_SHOWN = 0x2267; // interrupt has done so

/** Window of the 3D view in the picture */
constexpr int VIEW_X = 32;
constexpr int VIEW_Y = 84;
constexpr int VIEW_WIDTH = 320;
constexpr int VIEW_HEIGHT = 96;

/** Depth range in cells of all projections */
constexpr double RIFT_NEAR = 0.03;
constexpr double RIFT_FAR = 40;

/** Distance in lines from which the picture has the same angles as the scene of
    rift_scene_matrix(). One unit of side/depth is 192 pixels. */
constexpr double RIFT_FOCAL_LENGTH = 192 * 0.9365;

struct RiftCamera
{
  double x = 0; // cells
  double y = 0;
  double heading = 0; // radians, 0 is +y, clockwise
  double height = 0;  // height units, 128 are the size of a cell
  double tilt = 0;    // lines the horizon is moved up
  double roll = 0;    // additional lines per side/depth
};

/** Robot, saucer or hulk */
struct RiftObject
{
  enum class Kind { ROBOT, SAUCER, HULK };

  bool visible = false;
  Kind kind = Kind::HULK;
  double x = 0; // cells
  double y = 0;
  double lines = 0; // moved up on the screen
  int shape = 0;
  uint8_t color = 0; // C64 color
  double dissolved = 0; // part of the pixels lost in an explosion
};

/** What there is to see */
struct RiftView
{
  static constexpr int GAME_OBJECTS = 4; // the others are hulks further away

  RiftCamera camera;
  std::array<RiftObject, GAME_OBJECTS + 8> objects;
};

struct RiftFrame
{
  unsigned serial = 0; // counts the pictures, 0 is none
  double time = 0;     // when it became visible
  RiftView view;
  bool robot_sprites = false; // sprites 1 and 2 are the robot, not shots
  uint8_t ground_color = 0; // C64 colors
  uint8_t ridge_color = 0;  // also distant mountains
};

/** The main loop of a rift is in memory */
bool is_rift_code(uint8_t const* ram);
bool is_rift_paused(uint8_t const* ram);

RiftFrame read_rift_frame(c64_t const& sys);
uint8_t rift_sky_color(uint8_t const* ram);

/** Column major matrix for (x, y, height, 1) that gives the picture the same
    projection as the game */
void rift_matrix(RiftCamera const& camera, float matrix[16]);

/** Column major matrix for (x, y, height, 1) that gives cells to the right, up and
    back from the camera. This is not distorted: seen from the camera, everything
    is in the direction in which the picture shows it. */
void rift_scene_matrix(RiftCamera const& camera, double matrix[16]);

/** Where the picture of an object is, in normalized device coordinates */
struct RiftSprite
{
  float left, right, bottom, top;
  float z;     // for the depth test
  float depth; // cells
};

/** Returns false if the object is not in front of the camera */
bool rift_sprite(RiftCamera const& camera, RiftObject const& object, RiftSprite& sprite);

/** Where the solid model of an object is. It has the size of the picture. */
struct RiftModel
{
  float x, y, height;        // center of the bottom, as in the landscape
  float column, row;         // size of the picture's pixels in cells and height units
  float right_x, right_y;    // where the right side of the picture points to
  float lean_x, lean_y;      // rows it gets higher per column in these directions
  float nearer;              // to subtract from z for the depth test
  float depth;               // cells
};

/** Saucers spin with the time in seconds. Returns false if the object is not in
    front of the camera, or too close if the view is all around. The depth is then
    the distance. */
bool rift_model(RiftCamera const& camera, RiftObject const& object, double time,
                RiftModel& model, bool all_around = false);

/** Moves camera and objects smoothly from one of the game's pictures to the next */
class RiftMotion
{
public:
  /** View for the given time, frame is the latest picture of the game */
  RiftView update(RiftFrame const& frame, double time);
  void reset() { m_serial = 0; }

private:
  unsigned m_serial = 0;
  double m_start_time = 0;
  double m_duration = 0;
  double m_frame_time = 0;
  RiftView m_from;
  RiftView m_to;
  RiftView m_shown;
};

/** Mesh of a whole rift */
class Landscape
{
public:
  static constexpr int DETAIL = 16;     // vertices per cell, a power of two
  static constexpr int CHUNK = 8;       // cells per chunk
  static constexpr int MIN_X = 56;      // the map is 64 to 127
  static constexpr int MIN_Y = -9;      // the map is -1 to 46
  static constexpr int CHUNKS_X = 10;
  static constexpr int CHUNKS_Y = 8;
  static constexpr int WIDTH = CHUNKS_X * CHUNK * DETAIL + 1;
  static constexpr int HEIGHT = CHUNKS_Y * CHUNK * DETAIL + 1;

  /** Rebuild if map or hulks are different, returns true if so */
  bool update(uint8_t const* ram);

  /** WIDTH * HEIGHT heights, row by row */
  std::vector<float> const& heights() const { return m_heights; }

private:
  void build(uint8_t const* ram);

  std::vector<uint8_t> m_source;
  std::vector<float> m_heights;
};

/** Height of a map cell as used by the game */
int rift_cell_height(uint8_t const* ram, int x, int y);
