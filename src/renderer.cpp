// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#include "renderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>

#include <epoxy/gl.h>

namespace {

constexpr float VIEW_DISTANCE = 20; // cells
constexpr float FOG_START = 6;
constexpr int INDICES_PER_CHUNK = (Landscape::CHUNK * Landscape::DETAIL) *
                                  (Landscape::CHUNK * Landscape::DETAIL) * 6;

// The C64 picture. In the overlay pass only what is not drawn new: crosshair and
// shots, and anything that does not have one of the three colors of the landscape.
constexpr char PICTURE_VERTEX[] = R"(#version 330 core
out vec2 uv;
void main()
{
  uv = vec2(gl_VertexID & 1, gl_VertexID >> 1);
  gl_Position = vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
}
)";

constexpr char PICTURE_FRAGMENT[] = R"(#version 330 core
uniform usampler2D picture;
uniform vec3 palette[16];
uniform vec4 area;          // x, y, width, height in the picture
uniform bool overlay;
uniform uvec3 landscape;    // colors
uniform bool robot;          // sprites 1 and 2 are the robot
uniform float yaw;          // how far the camera has turned past the picture
uniform vec2 tilt;          // lines, lines per side/depth
in vec2 uv;
out vec4 color;

// Tags: 0 no sprite, 1 crosshair, 2 and 3 shots or robot, others saucers and hulks
const uint SHOT = 3u;

uint fetch(vec2 pos)
{
  if (pos.x < 0.0 || pos.y < 0.0 || pos.x >= area.z || pos.y >= area.w) {
    return 0u;
  }
  return texelFetch(picture, ivec2(area.xy + pos), 0).r;
}

void main()
{
  vec2 pos = uv * area.zw;
  if (!overlay) {
    color = vec4(palette[fetch(pos) & 15u], 1.0);
    return;
  }

  uint pixel = fetch(pos);
  uint tag = pixel >> 4;
  bool shot = tag == 2u && !robot;
  if (tag == 0u ? all(notEqual(uvec3(pixel), landscape)) : tag == 1u || shot) {
    color = vec4(palette[pixel & 15u], 1.0);
    return;
  }

  // This shot is as old as the picture, turn it with the camera
  float ratio = tan(atan((pos.x - 160.0) / 192.0) + yaw);
  pixel = fetch(vec2(160.0 + ratio * 192.0, pos.y + tilt.x + tilt.y * ratio));
  if (robot || pixel >> 4 != SHOT) {
    discard;
  }
  color = vec4(palette[pixel & 15u], 1.0);
}
)";

constexpr char LANDSCAPE_VERTEX[] = R"(#version 330 core
layout(location = 0) in float height;
uniform mat4 matrix;
uniform ivec4 grid;         // width in vertices, detail, first cell x and y
uniform vec2 origin;         // camera
out vec3 position;          // cells, relative to the camera to keep precision
out float depth;
void main()
{
  vec2 cell = vec2(grid.zw) + vec2(gl_VertexID % grid.x, gl_VertexID / grid.x) / float(grid.y);
  position = vec3(cell - origin, height / 128.0);
  gl_Position = matrix * vec4(cell, height, 1.0);
  depth = gl_Position.w;
}
)";

constexpr char LANDSCAPE_FRAGMENT[] = R"(#version 330 core
uniform vec3 ground;
uniform vec3 ridge;
uniform vec3 sky;
uniform float view_distance;
uniform float fog_start;
uniform vec2 origin;
uniform bool original_distance;
in vec3 position;
in float depth;
out vec4 color;
void main()
{
  // Two shades by distance like in the game, with a soft transition
  vec3 shade = mix(ground, ridge, smoothstep(2.5, 6.5, depth));

  // The game draws squares of cells around the one of the camera, 3 and 4 cells
  // wide to each side, see docs/engine.md
  vec2 cells = abs(position.xy + fract(origin) - 0.5) - 0.5;
  float ring = max(cells.x, cells.y);
  if (original_distance) {
    shade = ring > 2.0 ? ridge : ground;
  }

  // Some light from the side to give the mountains a shape
  vec3 normal = normalize(cross(dFdx(position), dFdy(position)));
  normal *= sign(normal.z);
  shade *= 1.0 + 0.30 * dot(normal.xy, normalize(vec2(-0.8, 0.6)));

  // Outlines of the cells, never more than half of the area
  vec2 width = fwidth(position.xy);
  vec2 line = abs(fract(position.xy + fract(origin) + 0.5) - 0.5) / max(width, 1e-5);
  float outline = clamp(1.3 - min(line.x, line.y), 0.0, 1.0);
  outline *= 1.0 - smoothstep(0.1, 0.4, max(width.x, width.y));
  shade = mix(shade, ridge, outline);

  if (original_distance) {
    if (ring > 3.0) {
      discard;
    }
    color = vec4(shade, 1.0);
    return;
  }
  color = vec4(mix(shade, sky, smoothstep(fog_start, view_distance, depth)), 1.0);
}
)";

constexpr char OBJECT_VERTEX[] = R"(#version 330 core
uniform vec4 area;          // left, bottom, right, top
uniform float z;
out vec2 uv;
void main()
{
  uv = vec2(gl_VertexID & 1, gl_VertexID >> 1);
  gl_Position = vec4(mix(area.xy, area.zw, uv), z, 1.0);
}
)";

constexpr char OBJECT_FRAGMENT[] = R"(#version 330 core
uniform sampler2DArray shapes; // coverage with black, object color, white, any
uniform float shape;
uniform vec3 black;
uniform vec3 object;
uniform vec3 white;
uniform vec3 sky;
uniform float fog;
uniform float dissolved;
in vec2 uv;
out vec4 color;             // premultiplied
void main()
{
  vec2 pixel = floor(uv * vec2(24.0, 42.0)); // of the original
  if (fract(sin(dot(pixel, vec2(12.9898, 78.233))) * 43758.5453) < dissolved) {
    discard;
  }
  vec4 part = texture(shapes, vec3(uv, shape));
  vec3 shade = part.r * black + part.g * object + part.b * white;
  color = vec4(mix(shade, sky * part.a, fog), part.a);
}
)";

unsigned compile(GLenum type, char const* source)
{
  unsigned const shader = glCreateShader(type);
  glShaderSource(shader, 1, &source, nullptr);
  glCompileShader(shader);
  int ok = 0;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    std::array<char, 2048> log{};
    glGetShaderInfoLog(shader, log.size(), nullptr, log.data());
    glDeleteShader(shader);
    throw std::runtime_error("shader: " + std::string(log.data()));
  }
  return shader;
}

std::array<float, 3> to_rgb(uint32_t rgba)
{
  return {static_cast<float>(rgba & 0xff) / 255.0f, static_cast<float>(rgba >> 8 & 0xff) / 255.0f,
          static_cast<float>(rgba >> 16 & 0xff) / 255.0f};
}

} // namespace

unsigned link_program(char const* vertex_source, char const* fragment_source)
{
  unsigned const vertex = compile(GL_VERTEX_SHADER, vertex_source);
  unsigned const fragment = compile(GL_FRAGMENT_SHADER, fragment_source);
  unsigned const program = glCreateProgram();
  glAttachShader(program, vertex);
  glAttachShader(program, fragment);
  glLinkProgram(program);
  glDeleteShader(vertex);
  glDeleteShader(fragment);
  int ok = 0;
  glGetProgramiv(program, GL_LINK_STATUS, &ok);
  if (!ok) {
    std::array<char, 2048> log{};
    glGetProgramInfoLog(program, log.size(), nullptr, log.data());
    glDeleteProgram(program);
    throw std::runtime_error("shader: " + std::string(log.data()));
  }
  return program;
}

Renderer::Renderer()
{
  if (epoxy_gl_version() < 33) {
    throw std::runtime_error("OpenGL 3.3 is needed");
  }
  m_picture_program = link_program(PICTURE_VERTEX, PICTURE_FRAGMENT);
  m_landscape_program = link_program(LANDSCAPE_VERTEX, LANDSCAPE_FRAGMENT);

  m_object_program = link_program(OBJECT_VERTEX, OBJECT_FRAGMENT);

  glGenTextures(1, &m_shape_texture);
  glBindTexture(GL_TEXTURE_2D_ARRAY, m_shape_texture);
  glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, SHAPE_WIDTH * SHAPE_SCALE_X,
               SHAPE_HEIGHT * SHAPE_SCALE_Y, SHAPE_COUNT, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  m_shapes.fill(Shape{});
  m_shapes[0][0] = 0xff; // not a color, fills the texture at the first use

  glGenTextures(1, &m_picture);
  glBindTexture(GL_TEXTURE_2D, m_picture);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glGenVertexArrays(1, &m_empty_vao);

  // The same for each chunk, only the first vertex is different
  constexpr int QUADS = Landscape::CHUNK * Landscape::DETAIL;
  std::vector<uint32_t> indices;
  indices.reserve(INDICES_PER_CHUNK);
  for (int y = 0; y < QUADS; ++y) {
    for (int x = 0; x < QUADS; ++x) {
      auto const i = static_cast<uint32_t>(y * Landscape::WIDTH + x);
      constexpr auto ROW = static_cast<uint32_t>(Landscape::WIDTH);
      indices.insert(indices.end(), {i, i + 1, i + ROW, i + 1, i + ROW + 1, i + ROW});
    }
  }
  glGenVertexArrays(1, &m_vao);
  glBindVertexArray(m_vao);
  glGenBuffers(1, &m_heights);
  glBindBuffer(GL_ARRAY_BUFFER, m_heights);
  glVertexAttribPointer(0, 1, GL_FLOAT, GL_FALSE, 0, nullptr);
  glEnableVertexAttribArray(0);
  glGenBuffers(1, &m_indices);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_indices);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER,
               static_cast<GLsizeiptr>(indices.size() * sizeof(indices[0])), indices.data(),
               GL_STATIC_DRAW);
  glBindVertexArray(0);
}

Renderer::~Renderer()
{
  glDeleteBuffers(1, &m_indices);
  glDeleteBuffers(1, &m_heights);
  glDeleteVertexArrays(1, &m_vao);
  glDeleteVertexArrays(1, &m_empty_vao);
  glDeleteTextures(1, &m_picture);
  glDeleteTextures(1, &m_shape_texture);
  glDeleteProgram(m_object_program);
  glDeleteProgram(m_landscape_program);
  glDeleteProgram(m_picture_program);
}

void Renderer::update_mesh(uint8_t const* ram)
{
  if (m_landscape.update(ram)) {
    auto const& heights = m_landscape.heights();
    glBindBuffer(GL_ARRAY_BUFFER, m_heights);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(heights.size() * sizeof(float)),
                 heights.data(), GL_STATIC_DRAW);
  }
}

void Renderer::update_shapes(uint8_t const* ram)
{
  std::array<Shape, SHAPE_COUNT> shapes;
  for (int i = 0; i < SHAPE_COUNT; ++i) {
    shapes[static_cast<size_t>(i)] = read_shape(ram, i);
  }
  glBindTexture(GL_TEXTURE_2D_ARRAY, m_shape_texture);
  if (shapes == m_shapes) {
    return;
  }
  for (int i = 0; i < SHAPE_COUNT; ++i) {
    auto const image = smooth_shape(shapes[static_cast<size_t>(i)]);
    glTexSubImage3D(GL_TEXTURE_2D_ARRAY, 0, 0, 0, i, SHAPE_WIDTH * SHAPE_SCALE_X,
                    SHAPE_HEIGHT * SHAPE_SCALE_Y, 1, GL_RGBA, GL_UNSIGNED_BYTE, image.data());
  }
  glGenerateMipmap(GL_TEXTURE_2D_ARRAY);
  m_shapes = shapes;
}

void Renderer::draw_objects(Machine const& machine, RiftView const& view)
{
  std::vector<std::pair<RiftSprite, RiftObject const*>> sprites;
  // The original does not show the hulks further away
  size_t const count = m_original_distance ? RiftView::GAME_OBJECTS : view.objects.size();
  for (size_t i = 0; i < count; ++i) {
    RiftObject const& object = view.objects[i];
    RiftSprite sprite;
    if (object.visible && rift_sprite(view.camera, object, sprite) &&
        sprite.depth < VIEW_DISTANCE) {
      sprites.emplace_back(sprite, &object);
    }
  }
  std::sort(sprites.begin(), sprites.end(),
            [](auto const& a, auto const& b) { return a.first.depth > b.first.depth; });

  unsigned const program = m_object_program;
  auto const set_color = [&](char const* name, int color) {
    glUniform3fv(glGetUniformLocation(program, name), 1,
                 to_rgb(machine.palette()[color]).data());
  };
  glUseProgram(program);
  update_shapes(machine.sys().ram);
  glUniform1i(glGetUniformLocation(program, "shapes"), 0);
  set_color("black", 0);
  set_color("white", 1);
  set_color("sky", rift_sky_color(machine.sys().ram));

  glEnable(GL_DEPTH_TEST);
  glDepthMask(GL_FALSE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  glBindVertexArray(m_empty_vao);
  for (auto const& [sprite, object] : sprites) {
    float const fog = (sprite.depth - FOG_START) / (VIEW_DISTANCE - FOG_START);
    float const t = m_original_distance ? 0.0f : std::clamp(fog, 0.0f, 1.0f);
    glUniform4f(glGetUniformLocation(program, "area"), sprite.left, sprite.bottom, sprite.right,
                sprite.top);
    glUniform1f(glGetUniformLocation(program, "z"), sprite.z);
    glUniform1f(glGetUniformLocation(program, "shape"), static_cast<float>(object->shape));
    glUniform1f(glGetUniformLocation(program, "fog"), t * t * (3 - 2 * t)); // smoothstep
    glUniform1f(glGetUniformLocation(program, "dissolved"),
                static_cast<float>(object->dissolved));
    set_color("object", object->color);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  }
  glDisable(GL_BLEND);
  glDepthMask(GL_TRUE);
  glDisable(GL_DEPTH_TEST);
}

void Renderer::draw_landscape(Machine const& machine, RiftCamera const& camera)
{
  update_mesh(machine.sys().ram);

  RiftFrame const& frame = machine.rift_frame();
  auto const sky = to_rgb(machine.palette()[rift_sky_color(machine.sys().ram)]);
  auto const ground = to_rgb(machine.palette()[frame.ground_color]);
  auto const ridge = to_rgb(machine.palette()[frame.ridge_color]);

  glClearColor(sky[0], sky[1], sky[2], 1);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glEnable(GL_DEPTH_TEST);

  unsigned const program = m_landscape_program;
  glUseProgram(program);
  std::array<float, 16> matrix{};
  rift_matrix(camera, matrix.data());
  glUniformMatrix4fv(glGetUniformLocation(program, "matrix"), 1, GL_FALSE, matrix.data());
  glUniform4i(glGetUniformLocation(program, "grid"), Landscape::WIDTH, Landscape::DETAIL,
              Landscape::MIN_X, Landscape::MIN_Y);
  glUniform2f(glGetUniformLocation(program, "origin"), static_cast<float>(camera.x),
              static_cast<float>(camera.y));
  glUniform3fv(glGetUniformLocation(program, "sky"), 1, sky.data());
  glUniform3fv(glGetUniformLocation(program, "ground"), 1, ground.data());
  glUniform3fv(glGetUniformLocation(program, "ridge"), 1, ridge.data());
  glUniform1f(glGetUniformLocation(program, "view_distance"), VIEW_DISTANCE);
  glUniform1f(glGetUniformLocation(program, "fog_start"), FOG_START);
  glUniform1i(glGetUniformLocation(program, "original_distance"), m_original_distance);

  glBindVertexArray(m_vao);
  for (int y = 0; y < Landscape::CHUNKS_Y; ++y) {
    for (int x = 0; x < Landscape::CHUNKS_X; ++x) {
      double const x0 = Landscape::MIN_X + x * Landscape::CHUNK;
      double const y0 = Landscape::MIN_Y + y * Landscape::CHUNK;
      double const dx = camera.x - std::clamp(camera.x, x0, x0 + Landscape::CHUNK);
      double const dy = camera.y - std::clamp(camera.y, y0, y0 + Landscape::CHUNK);
      if (std::hypot(dx, dy) > VIEW_DISTANCE * 1.4) { // the corners are further away
        continue;
      }
      constexpr int QUADS = Landscape::CHUNK * Landscape::DETAIL;
      glDrawElementsBaseVertex(GL_TRIANGLES, INDICES_PER_CHUNK, GL_UNSIGNED_INT, nullptr,
                               (y * Landscape::WIDTH + x) * QUADS);
    }
  }
  glDisable(GL_DEPTH_TEST);
}

void Renderer::draw(Machine const& machine, std::optional<RiftView> const& view, int width,
                    int height)
{
  int const picture_width = machine.width();
  int const picture_height = machine.height();

  machine.render_indexed(m_pixels);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, m_picture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R8UI, picture_width, picture_height, 0, GL_RED_INTEGER,
               GL_UNSIGNED_BYTE, m_pixels.data());

  // Letterbox
  float const aspect_width = static_cast<float>(picture_width) * PIXEL_ASPECT;
  float const scale = std::min(static_cast<float>(width) / aspect_width,
                               static_cast<float>(height) / static_cast<float>(picture_height));
  float const scale_x = scale * PIXEL_ASPECT;
  float const left = (static_cast<float>(width) - aspect_width * scale) / 2;
  float const top =
    (static_cast<float>(height) - static_cast<float>(picture_height) * scale) / 2;

  /** Set the viewport to an area of the picture, gives the area on whole pixels */
  auto const set_area = [&](int x, int y, int w, int h) {
    int const x0 = static_cast<int>(std::lround(left + static_cast<float>(x) * scale_x));
    int const x1 = static_cast<int>(std::lround(left + static_cast<float>(x + w) * scale_x));
    int const y0 = static_cast<int>(std::lround(top + static_cast<float>(y) * scale));
    int const y1 = static_cast<int>(std::lround(top + static_cast<float>(y + h) * scale));
    glViewport(x0, height - y1, x1 - x0, y1 - y0);
    glScissor(x0, height - y1, x1 - x0, y1 - y0);
    glUniform4f(glGetUniformLocation(m_picture_program, "area"), static_cast<float>(x),
                static_cast<float>(y), static_cast<float>(w), static_cast<float>(h));
  };

  glDisable(GL_SCISSOR_TEST);
  glViewport(0, 0, width, height);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);

  unsigned const program = m_picture_program;
  glUseProgram(program);
  std::array<std::array<float, 3>, 16> palette{};
  std::transform(machine.palette(), machine.palette() + 16, palette.begin(), to_rgb);
  glUniform3fv(glGetUniformLocation(program, "palette"), 16, palette[0].data());
  glUniform1i(glGetUniformLocation(program, "picture"), 0);
  glUniform1i(glGetUniformLocation(program, "overlay"), 0);
  set_area(0, 0, picture_width, picture_height);
  glBindVertexArray(m_empty_vao);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

  if (view) {
    RiftCamera const& camera = view->camera;
    set_area(VIEW_X, VIEW_Y, VIEW_WIDTH, VIEW_HEIGHT);
    glEnable(GL_SCISSOR_TEST);
    draw_landscape(machine, camera);
    draw_objects(machine, *view);

    RiftFrame const& frame = machine.rift_frame();
    RiftCamera const& picture_camera = frame.view.camera;
    glBindTexture(GL_TEXTURE_2D, m_picture);
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "robot"), frame.robot_sprites);
    glUniform1i(glGetUniformLocation(program, "overlay"), 1);
    glUniform3ui(glGetUniformLocation(program, "landscape"),
                 rift_sky_color(machine.sys().ram), frame.ground_color, frame.ridge_color);
    glUniform1f(glGetUniformLocation(program, "yaw"),
                static_cast<float>(std::remainder(camera.heading - picture_camera.heading,
                                                  2 * 3.14159265358979)));
    glUniform2f(glGetUniformLocation(program, "tilt"),
                static_cast<float>(camera.tilt - picture_camera.tilt),
                static_cast<float>(camera.roll - picture_camera.roll));
    glBindVertexArray(m_empty_vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisable(GL_SCISSOR_TEST);
  }
  glBindVertexArray(0);
}
