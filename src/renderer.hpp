// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#pragma once

#include <array>
#include <optional>
#include <vector>

#include "machine.hpp"
#include "rift.hpp"
#include "shapes.hpp"

/** Compile and link shaders, throws std::runtime_error */
unsigned link_program(char const* vertex_source, char const* fragment_source);

/** Draws the picture of the C64 with OpenGL 3.3, optionally with a new
    landscape. Needs a current context for its whole life. */
class Renderer
{
public:
  static constexpr float PIXEL_ASPECT = 0.9365f; // PAL VIC-II

  Renderer();
  ~Renderer();
  Renderer(Renderer const&) = delete;
  Renderer& operator=(Renderer const&) = delete;

  /** Draw into a window of the given size. view replaces the landscape and
      objects of the visible rift, without it the original picture is shown. */
  void draw(Machine const& machine, std::optional<RiftView> const& view, int width,
            int height);

  /** Show the landscape only as far as the original does, in its two shades */
  void set_original_distance(bool original) { m_original_distance = original; }

private:
  void draw_landscape(Machine const& machine, RiftCamera const& camera);
  void draw_objects(Machine const& machine, RiftView const& view);
  void update_mesh(uint8_t const* ram);
  void update_shapes(uint8_t const* ram);

  unsigned m_picture_program = 0;
  unsigned m_landscape_program = 0;
  unsigned m_object_program = 0;
  unsigned m_picture = 0;
  unsigned m_shape_texture = 0;
  unsigned m_empty_vao = 0;
  unsigned m_vao = 0;
  unsigned m_heights = 0;
  unsigned m_indices = 0;
  bool m_original_distance = false;
  Landscape m_landscape;
  std::array<Shape, SHAPE_COUNT> m_shapes{};
  std::vector<uint8_t> m_pixels;
};
