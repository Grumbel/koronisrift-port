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
      objects of the visible rift, without it the original picture is shown. time in seconds
      moves what does so on its own. */
  void draw(Machine const& machine, std::optional<RiftView> const& view, double time,
            int width, int height);

  /** Show the landscape only as far as the original does, in its two shades */
  void set_original_distance(bool original) { m_original_distance = original; }

  /** Draw saucers, hulks and robot as solid models instead of pictures */
  void set_solid_objects(bool solid) { m_solid_objects = solid; }

private:
  void draw_landscape(Machine const& machine, RiftCamera const& camera);
  void draw_objects(Machine const& machine, RiftView const& view);
  void draw_models(Machine const& machine, RiftView const& view, double time);
  void update_mesh(uint8_t const* ram);
  void update_shapes(uint8_t const* ram);
  void update_models();

  unsigned m_picture_program = 0;
  unsigned m_landscape_program = 0;
  unsigned m_object_program = 0;
  unsigned m_model_program = 0;
  unsigned m_picture = 0;
  unsigned m_shape_texture = 0;
  unsigned m_empty_vao = 0;
  unsigned m_vao = 0;
  unsigned m_heights = 0;
  unsigned m_indices = 0;
  bool m_original_distance = false;
  bool m_solid_objects = false;
  Landscape m_landscape;
  std::array<Shape, SHAPE_COUNT> m_shapes{};

  struct Model
  {
    unsigned vao = 0;
    unsigned vertices = 0;
    int count = 0;
    Shape shape{}; // it was made from
  };
  std::array<Model, SHAPE_COUNT> m_models{};
  std::vector<uint8_t> m_pixels;
};
