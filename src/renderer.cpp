// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#include "renderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <utility>

#include <epoxy/gl.h>

#include "models.hpp"

namespace {

constexpr float VIEW_DISTANCE = 20; // cells
constexpr float FOG_START = 6;
constexpr int INDICES_PER_CHUNK = (Landscape::CHUNK * Landscape::DETAIL) *
                                  (Landscape::CHUNK * Landscape::DETAIL) * 6;

// The C64 picture. In the overlay pass only what is not drawn new: crosshair and
// shots, and anything that does not have one of the three colors of the landscape.
constexpr char PICTURE_VERTEX[] = R"(#version 330 core
uniform mat4 matrix;
uniform vec4 corners;       // left, bottom, right, top
out vec2 uv;                // from the top left
void main()
{
  uv = vec2(gl_VertexID & 1, gl_VertexID >> 1);
  gl_Position = matrix * vec4(mix(corners.xw, corners.zy, uv), 0.0, 1.0);
}
)";

// Inside of a black box, with a hole in the front. Rings of four sides: from the
// hole to the border of the front, to the back, and to the center of the back.
constexpr char SURROUNDINGS_VERTEX[] = R"(#version 330 core
uniform mat4 matrix;
uniform vec4 corners;       // of the hole: left, bottom, right, top
uniform int ring;
const float SIZE = 50.0;    // metres
void main()
{
  int corner = gl_VertexID / 2 % 4;
  int level = ring + gl_VertexID % 2;
  bvec2 high = bvec2(corner == 1 || corner == 2, corner >= 2);
  vec2 pos = mix(vec2(-SIZE), vec2(SIZE), high);
  if (level == 0) {
    pos = mix(corners.xy, corners.zw, high);
  } else if (level == 3) {
    pos = vec2(0.0);
  }
  gl_Position = matrix * vec4(pos, level >= 2 ? SIZE : 0.0, 1.0);
}
)";

constexpr char SURROUNDINGS_FRAGMENT[] = R"(#version 330 core
out vec4 color;
void main()
{
  color = vec4(0.0, 0.0, 0.0, 1.0);
}
)";

constexpr char PANEL_FRAGMENT[] = R"(#version 330 core
uniform sampler2D panel;
in vec2 uv;
out vec4 color;             // premultiplied
void main()
{
  color = texture(panel, vec2(uv.x, 1.0 - uv.y));
}
)";

constexpr char PICTURE_FRAGMENT[] = R"(#version 330 core
uniform usampler2D picture;
uniform vec3 palette[16];
uniform vec4 area;          // x, y, width, height in the picture
uniform bool overlay;
uniform bool smooth_edges;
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

// Distance to the crosshair in pixels of the picture, only right up to 1
float crosshair_distance(vec2 pos)
{
  float result = 2.0;
  for (int y = -1; y <= 1; ++y) {
    for (int x = -1; x <= 1; ++x) {
      vec2 corner = floor(pos) + vec2(x, y);
      if (fetch(corner + 0.5) >> 4 == 1u) {
        result = min(result, length(max(abs(pos - corner - 0.5) - 0.5, 0.0)));
      }
    }
  }
  return result;
}

void main()
{
  vec2 pos = clamp(uv * area.zw, vec2(0.0), area.zw - 0.01); // borders can be a bit outside
  if (!overlay && smooth_edges) {
    // Mix neighbors only where a pixel of the screen covers both
    vec2 part = clamp((fract(pos - 0.5) - 0.5) / max(fwidth(pos), 1e-5) + 0.5, 0.0, 1.0);
    vec2 first = clamp(floor(pos - 0.5) + 0.5, vec2(0.5), area.zw - 0.5);
    vec2 second = clamp(floor(pos - 0.5) + 1.5, vec2(0.5), area.zw - 0.5);
    vec3 above = mix(palette[fetch(first) & 15u],
                     palette[fetch(vec2(second.x, first.y)) & 15u], part.x);
    vec3 below = mix(palette[fetch(vec2(first.x, second.y)) & 15u],
                     palette[fetch(second) & 15u], part.x);
    color = vec4(mix(above, below, part.y), 1.0);
    return;
  }
  if (!overlay) {
    color = vec4(palette[fetch(pos) & 15u], 1.0);
    return;
  }

  uint pixel = fetch(pos);
  uint tag = pixel >> 4;
  bool shot = tag == 2u && !robot;

  // The crosshair has the color of the laser, black without one. Dark ones are hard
  // to see on the landscape, so use full brightness and a black outline.
  if (tag == 1u) {
    vec3 laser = palette[pixel & 15u];
    float brightness = max(laser.r, max(laser.g, laser.b));
    color = vec4(brightness > 0.0 ? laser / brightness : vec3(0.6), 1.0);
    return;
  }
  if (!shot && crosshair_distance(pos) < 0.8) {
    color = vec4(0.0, 0.0, 0.0, 1.0);
    return;
  }

  if (tag == 0u ? all(notEqual(uvec3(pixel), landscape)) : shot) {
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
uniform bool all_around;
out vec3 position;          // cells, relative to the camera to keep precision
out float depth;
void main()
{
  vec2 cell = vec2(grid.zw) + vec2(gl_VertexID % grid.x, gl_VertexID / grid.x) / float(grid.y);
  position = vec3(cell - origin, height / 128.0);
  gl_Position = matrix * vec4(cell, height, 1.0);
  depth = all_around ? length(position.xy) : gl_Position.w;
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

// The same with a place in the landscape
constexpr char BILLBOARD_VERTEX[] = R"(#version 330 core
uniform mat4 matrix;
uniform vec3 origin;        // center of the bottom
uniform vec3 size;          // to the right side, height
uniform float nearer;
out vec2 uv;
void main()
{
  uv = vec2(gl_VertexID & 1, gl_VertexID >> 1);
  vec3 offset = vec3(size.xy * (uv.x * 2.0 - 1.0), size.z * uv.y);
  gl_Position = matrix * vec4(origin + offset, 1.0);
  gl_Position.z -= nearer;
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

constexpr char MODEL_VERTEX[] = R"(#version 330 core
layout(location = 0) in vec3 position; // columns, rows, columns to the front
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 section;
layout(location = 3) in vec4 texture_area; // center, half width, row, fold
uniform mat4 matrix;
uniform vec3 origin;
uniform vec2 scale;         // cells per column, height units per row
uniform vec2 right;
uniform vec2 lean;
uniform float nearer;
uniform vec3 camera;
out vec3 shape_position;
out vec3 world_normal;
out vec3 to_camera;
out vec2 around;
flat out float fold;
out vec3 area;
void main()
{
  vec2 front = vec2(right.y, -right.x);
  vec2 offset = right * position.x + front * position.z;
  float height = origin.z + (position.y + dot(offset, lean)) * scale.y;
  vec3 world = vec3(origin.xy + offset * scale.x, height);
  gl_Position = matrix * vec4(world, 1.0);
  gl_Position.z -= nearer;
  shape_position = position;
  world_normal = vec3(right * normal.x + front * normal.z, normal.y);
  // One unit up is half as long on the screen as one to the side
  to_camera = (camera - world) * vec3(1.0, 1.0, 0.5 / 128.0);
  around = section;
  area = texture_area.xyz;
  fold = texture_area.w;
}
)";

constexpr char MODEL_FRAGMENT[] = R"(#version 330 core
uniform sampler2DArray shapes; // coverage with black, object color, white, any
uniform float shape;
uniform vec3 black;
uniform vec3 object;
uniform vec3 white;
uniform vec3 sky;
uniform float fog;
uniform float dissolved;
in vec3 shape_position;
in vec3 world_normal;
in vec3 to_camera;
in vec2 around;
in vec3 area;
flat in float fold;
out vec4 color;
void main()
{
  vec3 block = floor(shape_position * vec3(1.0, 0.5, 1.0));
  if (fract(sin(dot(block, vec3(12.9898, 78.233, 37.719))) * 43758.5453) < dissolved) {
    discard;
  }

  // The front and the back have the picture, the sides repeat its outer part
  float edge = sqrt(1.0 - fold * fold);
  float ratio = abs(around.x) * edge > abs(around.y) * fold
    ? sign(around.x) * abs(around.y) * fold / edge : around.x;
  vec2 uv = vec2(area.x + ratio * area.y, area.z) / vec2(24.0, 42.0);
  vec4 part = texture(shapes, vec3(uv, shape));
  vec3 base = part.a > 0.1
    ? (part.r * black + part.g * object + part.b * white) / part.a : object;

  vec3 normal = normalize(world_normal);
  vec3 eye = normalize(to_camera);
  if (dot(normal, eye) < 0.0) { // the inside, visible through the holes of an explosion
    normal = -normal;
  }
  vec3 light = normalize(vec3(-0.8, 0.6, 1.1)); // from the side of the landscape's
  float diffuse = 0.55 + 0.45 * dot(normal, light);
  // Some of the sky at the outline, otherwise black parts have no shape
  float rim = pow(1.0 - clamp(dot(normal, eye), 0.0, 1.0), 3.0);
  float shine = pow(max(dot(normal, normalize(light + eye)), 0.0), 40.0);
  vec3 shade = base * (0.35 + 0.8 * diffuse) + sky * 0.18 * rim + vec3(0.22 * shine);
  color = vec4(mix(shade, sky, fog), 1.0);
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

/** Part of the sky in the color, the same as in the shader of the landscape */
float fog_amount(float depth)
{
  float const t = std::clamp((depth - FOG_START) / (VIEW_DISTANCE - FOG_START), 0.0f, 1.0f);
  return t * t * (3 - 2 * t);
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
  m_model_program = link_program(MODEL_VERTEX, MODEL_FRAGMENT);
  m_billboard_program = link_program(BILLBOARD_VERTEX, OBJECT_FRAGMENT);
  m_panel_program = link_program(PICTURE_VERTEX, PANEL_FRAGMENT);
  m_surroundings_program = link_program(SURROUNDINGS_VERTEX, SURROUNDINGS_FRAGMENT);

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
  for (Model const& model : m_models) {
    glDeleteBuffers(1, &model.vertices);
    glDeleteVertexArrays(1, &model.vao);
  }
  glDeleteProgram(m_surroundings_program);
  glDeleteProgram(m_panel_program);
  glDeleteProgram(m_billboard_program);
  glDeleteProgram(m_model_program);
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

void Renderer::update_models()
{
  for (size_t i = 0; i < m_models.size(); ++i) {
    Model& model = m_models[i];
    if (model.vao != 0 && model.shape == m_shapes[i]) {
      continue;
    }
    if (model.vao == 0) {
      glGenVertexArrays(1, &model.vao);
      glGenBuffers(1, &model.vertices);
      glBindVertexArray(model.vao);
      glBindBuffer(GL_ARRAY_BUFFER, model.vertices);
      auto const attribute = [](GLuint index, int size, size_t offset) {
        glVertexAttribPointer(index, size, GL_FLOAT, GL_FALSE, sizeof(ModelVertex),
                              reinterpret_cast<void const*>(offset));
        glEnableVertexAttribArray(index);
      };
      attribute(0, 3, offsetof(ModelVertex, x));
      attribute(1, 3, offsetof(ModelVertex, nx));
      attribute(2, 2, offsetof(ModelVertex, around_x));
      attribute(3, 4, offsetof(ModelVertex, center));
    }
    auto const vertices = build_model(m_shapes[i]);
    glBindBuffer(GL_ARRAY_BUFFER, model.vertices);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size() * sizeof(ModelVertex)),
                 vertices.data(), GL_STATIC_DRAW);
    model.count = static_cast<int>(vertices.size());
    model.shape = m_shapes[i];
  }
}

void Renderer::set_object_colors(Machine const& machine, unsigned program)
{
  auto const set_color = [&](char const* name, int color) {
    glUniform3fv(glGetUniformLocation(program, name), 1,
                 to_rgb(machine.palette()[color]).data());
  };
  glUniform1i(glGetUniformLocation(program, "shapes"), 0);
  set_color("black", 0);
  set_color("white", 1);
  set_color("sky", rift_sky_color(machine.sys().ram));
}

void Renderer::draw_models(Machine const& machine, RiftView const& view, double time,
                           Matrix const& matrix, bool all_around)
{
  unsigned const program = m_model_program;
  auto const uniform = [&](char const* name) { return glGetUniformLocation(program, name); };
  auto const set_color = [&](char const* name, int color) {
    glUniform3fv(uniform(name), 1, to_rgb(machine.palette()[color]).data());
  };
  RiftCamera const& camera = view.camera;

  update_shapes(machine.sys().ram);
  update_models();
  glUseProgram(program);
  glUniformMatrix4fv(uniform("matrix"), 1, GL_FALSE, matrix.data());
  glUniform3f(uniform("camera"), static_cast<float>(camera.x), static_cast<float>(camera.y),
              static_cast<float>(camera.height));
  set_object_colors(machine, program);

  glEnable(GL_DEPTH_TEST);
  size_t const count = m_original_distance ? RiftView::GAME_OBJECTS : view.objects.size();
  for (size_t i = 0; i < count; ++i) {
    RiftObject const& object = view.objects[i];
    RiftModel place;
    if (!object.visible || !rift_model(camera, object, time, place, all_around) ||
        place.depth >= VIEW_DISTANCE) {
      continue;
    }
    glUniform3f(uniform("origin"), place.x, place.y, place.height);
    glUniform2f(uniform("scale"), place.column, place.row);
    glUniform2f(uniform("right"), place.right_x, place.right_y);
    glUniform2f(uniform("lean"), place.lean_x, place.lean_y);
    glUniform1f(uniform("nearer"), place.nearer);
    glUniform1f(uniform("shape"), static_cast<float>(object.shape));
    glUniform1f(uniform("fog"), m_original_distance ? 0.0f : fog_amount(place.depth));
    glUniform1f(uniform("dissolved"), static_cast<float>(object.dissolved));
    set_color("object", object.color);
    Model const& model = m_models[static_cast<size_t>(object.shape)];
    glBindVertexArray(model.vao);
    glDrawArrays(GL_TRIANGLES, 0, model.count);
  }
  glDisable(GL_DEPTH_TEST);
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
  set_object_colors(machine, program);

  glEnable(GL_DEPTH_TEST);
  glDepthMask(GL_FALSE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  glBindVertexArray(m_empty_vao);
  for (auto const& [sprite, object] : sprites) {
    glUniform4f(glGetUniformLocation(program, "area"), sprite.left, sprite.bottom, sprite.right,
                sprite.top);
    glUniform1f(glGetUniformLocation(program, "z"), sprite.z);
    glUniform1f(glGetUniformLocation(program, "shape"), static_cast<float>(object->shape));
    glUniform1f(glGetUniformLocation(program, "fog"),
                m_original_distance ? 0.0f : fog_amount(sprite.depth));
    glUniform1f(glGetUniformLocation(program, "dissolved"),
                static_cast<float>(object->dissolved));
    set_color("object", object->color);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  }
  glDisable(GL_BLEND);
  glDepthMask(GL_TRUE);
  glDisable(GL_DEPTH_TEST);
}

void Renderer::draw_billboards(Machine const& machine, RiftView const& view, double time,
                               Matrix const& matrix)
{
  RiftCamera const& camera = view.camera;
  std::vector<std::pair<RiftModel, RiftObject const*>> places;
  size_t const count = m_original_distance ? RiftView::GAME_OBJECTS : view.objects.size();
  for (size_t i = 0; i < count; ++i) {
    RiftObject const& object = view.objects[i];
    RiftModel place;
    if (object.visible && rift_model(camera, object, time, place, true) &&
        place.depth < VIEW_DISTANCE) {
      places.emplace_back(place, &object);
    }
  }
  std::sort(places.begin(), places.end(),
            [](auto const& a, auto const& b) { return a.first.depth > b.first.depth; });

  unsigned const program = m_billboard_program;
  auto const uniform = [&](char const* name) { return glGetUniformLocation(program, name); };
  update_shapes(machine.sys().ram);
  glUseProgram(program);
  glUniformMatrix4fv(uniform("matrix"), 1, GL_FALSE, matrix.data());
  set_object_colors(machine, program);

  glEnable(GL_DEPTH_TEST);
  glDepthMask(GL_FALSE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  glBindVertexArray(m_empty_vao);
  for (auto const& [place, object] : places) {
    // Always seen from the front. The distance is that to the seat, both eyes
    // have to see the same picture.
    float const half_width = SHAPE_WIDTH / 2.0f * place.column / place.depth;
    glUniform3f(uniform("origin"), place.x, place.y, place.height);
    glUniform3f(uniform("size"), (place.y - static_cast<float>(camera.y)) * half_width,
                (static_cast<float>(camera.x) - place.x) * half_width, SHAPE_HEIGHT * place.row);
    glUniform1f(uniform("nearer"), place.nearer);
    glUniform1f(uniform("shape"), static_cast<float>(object->shape));
    glUniform1f(uniform("fog"), m_original_distance ? 0.0f : fog_amount(place.depth));
    glUniform1f(uniform("dissolved"), static_cast<float>(object->dissolved));
    glUniform3fv(uniform("object"), 1, to_rgb(machine.palette()[object->color]).data());
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  }
  glDisable(GL_BLEND);
  glDepthMask(GL_TRUE);
  glDisable(GL_DEPTH_TEST);
}

void Renderer::draw_landscape(Machine const& machine, RiftCamera const& camera,
                              Matrix const& matrix, bool all_around)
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
  glUniformMatrix4fv(glGetUniformLocation(program, "matrix"), 1, GL_FALSE, matrix.data());
  glUniform1i(glGetUniformLocation(program, "all_around"), all_around);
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

void Renderer::begin_picture(Machine const& machine)
{
  machine.render_indexed(m_pixels);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, m_picture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R8UI, machine.width(), machine.height(), 0, GL_RED_INTEGER,
               GL_UNSIGNED_BYTE, m_pixels.data());

  glUseProgram(m_picture_program);
  std::array<std::array<float, 3>, 16> palette{};
  std::transform(machine.palette(), machine.palette() + 16, palette.begin(), to_rgb);
  glUniform3fv(glGetUniformLocation(m_picture_program, "palette"), 16, palette[0].data());
  glUniform1i(glGetUniformLocation(m_picture_program, "picture"), 0);
}

void Renderer::draw_picture(Area const& area, Matrix const& matrix,
                            std::array<float, 4> const& corners)
{
  unsigned const program = m_picture_program;
  glBindTexture(GL_TEXTURE_2D, m_picture);
  glUseProgram(program);
  glUniform1i(glGetUniformLocation(program, "overlay"), 0);
  glUniform4f(glGetUniformLocation(program, "area"), static_cast<float>(area[0]),
              static_cast<float>(area[1]), static_cast<float>(area[2]),
              static_cast<float>(area[3]));
  glUniformMatrix4fv(glGetUniformLocation(program, "matrix"), 1, GL_FALSE, matrix.data());
  glUniform4fv(glGetUniformLocation(program, "corners"), 1, corners.data());
  glBindVertexArray(m_empty_vao);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void Renderer::draw_overlay(Machine const& machine, RiftCamera const& camera, Matrix const& matrix,
                            std::array<float, 4> const& corners)
{
  unsigned const program = m_picture_program;
  RiftFrame const& frame = machine.rift_frame();
  RiftCamera const& picture_camera = frame.view.camera;
  glBindTexture(GL_TEXTURE_2D, m_picture);
  glUseProgram(program);
  glUniform4f(glGetUniformLocation(program, "area"), VIEW_X, VIEW_Y, VIEW_WIDTH, VIEW_HEIGHT);
  glUniformMatrix4fv(glGetUniformLocation(program, "matrix"), 1, GL_FALSE, matrix.data());
  glUniform4fv(glGetUniformLocation(program, "corners"), 1, corners.data());
  glUniform1i(glGetUniformLocation(program, "robot"), frame.robot_sprites);
  glUniform1i(glGetUniformLocation(program, "overlay"), 1);
  glUniform3ui(glGetUniformLocation(program, "landscape"), rift_sky_color(machine.sys().ram),
               frame.ground_color, frame.ridge_color);
  glUniform1f(glGetUniformLocation(program, "yaw"),
              static_cast<float>(std::remainder(camera.heading - picture_camera.heading,
                                                2 * 3.14159265358979)));
  glUniform2f(glGetUniformLocation(program, "tilt"),
              static_cast<float>(camera.tilt - picture_camera.tilt),
              static_cast<float>(camera.roll - picture_camera.roll));
  glBindVertexArray(m_empty_vao);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void Renderer::draw(Machine const& machine, std::optional<RiftView> const& view, double time,
                    int width, int height)
{
  constexpr Matrix IDENTITY = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  constexpr std::array<float, 4> WHOLE_VIEWPORT = {-1, -1, 1, 1};

  int const picture_width = machine.width();
  int const picture_height = machine.height();

  // Letterbox
  float const aspect_width = static_cast<float>(picture_width) * PIXEL_ASPECT;
  float const scale = std::min(static_cast<float>(width) / aspect_width,
                               static_cast<float>(height) / static_cast<float>(picture_height));
  float const scale_x = scale * PIXEL_ASPECT;
  float const left = (static_cast<float>(width) - aspect_width * scale) / 2;
  float const top =
    (static_cast<float>(height) - static_cast<float>(picture_height) * scale) / 2;

  /** Set the viewport to an area of the picture on whole pixels */
  auto const set_area = [&](Area const& area) {
    auto const [x, y, w, h] = area;
    int const x0 = static_cast<int>(std::lround(left + static_cast<float>(x) * scale_x));
    int const x1 = static_cast<int>(std::lround(left + static_cast<float>(x + w) * scale_x));
    int const y0 = static_cast<int>(std::lround(top + static_cast<float>(y) * scale));
    int const y1 = static_cast<int>(std::lround(top + static_cast<float>(y + h) * scale));
    glViewport(x0, height - y1, x1 - x0, y1 - y0);
    glScissor(x0, height - y1, x1 - x0, y1 - y0);
  };

  glDisable(GL_SCISSOR_TEST);
  glViewport(0, 0, width, height);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);

  begin_picture(machine);
  glUniform1i(glGetUniformLocation(m_picture_program, "smooth_edges"), 0);
  Area const whole = {0, 0, picture_width, picture_height};
  set_area(whole);
  draw_picture(whole, IDENTITY, WHOLE_VIEWPORT);

  if (view) {
    Matrix matrix{};
    rift_matrix(view->camera, matrix.data());
    set_area({VIEW_X, VIEW_Y, VIEW_WIDTH, VIEW_HEIGHT});
    glEnable(GL_SCISSOR_TEST);
    draw_landscape(machine, view->camera, matrix, false);
    if (m_solid_objects) {
      draw_models(machine, *view, time, matrix, false);
    } else {
      draw_objects(machine, *view);
    }
    draw_overlay(machine, view->camera, IDENTITY, WHOLE_VIEWPORT);
    glDisable(GL_SCISSOR_TEST);
  }
  glBindVertexArray(0);
}

void Renderer::draw_eye(Machine const& machine, std::optional<RiftView> const& view, double time,
                        vr::Eye const& eye, int width, int height, unsigned menu)
{
  constexpr double CELL_SIZE = 32;        // metres, the eyes are then 2 m above the ground
  constexpr double COCKPIT_DISTANCE = 0.8;
  constexpr double SCREEN_DISTANCE = 2;   // of the pictures outside of a rift
  constexpr double SCREEN_SCALE = 0.7;
  constexpr double NEAR = 0.05;
  constexpr double FAR = 100;

  // What the game shows on the screen, a row above the view and one below
  constexpr int SCREEN_TOP = 36;
  constexpr int SCREEN_BOTTOM = 236;
  constexpr int VIEW_BOTTOM = VIEW_Y + VIEW_HEIGHT;

  auto const to_float = [](vr::Matrix const& matrix) {
    Matrix result{};
    std::transform(matrix.begin(), matrix.end(), result.begin(),
                   [](double v) { return static_cast<float>(v); });
    return result;
  };
  /** Rectangle at a distance, the middle of the 3D view is straight ahead. From
      the seat an area has the size it has for the game's projection. */
  auto const corners = [](Area const& area, double scale) {
    double const x = VIEW_X + VIEW_WIDTH / 2.0;
    double const y = VIEW_Y + VIEW_HEIGHT / 2.0;
    double const line = scale / RIFT_FOCAL_LENGTH;
    double const column = line * double(PIXEL_ASPECT);
    return std::array<float, 4>{
      static_cast<float>((area[0] - x) * column),
      static_cast<float>((y - area[1] - area[3]) * line),
      static_cast<float>((area[0] + area[2] - x) * column),
      static_cast<float>((y - area[1]) * line),
    };
  };
  vr::Matrix const projection = vr::projection(eye, NEAR, FAR);
  auto const at_distance = [&](vr::Matrix const& eye_view, double distance) {
    return to_float(
      vr::multiply(projection, vr::multiply(eye_view, vr::pose(0, 0, 0, 1, {0, 0, -distance}))));
  };

  glDisable(GL_SCISSOR_TEST);
  glViewport(0, 0, width, height);
  Area const whole = {0, 0, machine.width(), machine.height()};
  bool const cockpit = machine.in_rift();
  double const distance = cockpit ? COCKPIT_DISTANCE : SCREEN_DISTANCE;
  double const scale = distance * (cockpit ? 1 : SCREEN_SCALE);
  Matrix const picture_matrix = at_distance(eye.view, distance);

  begin_picture(machine);
  glUniform1i(glGetUniformLocation(m_picture_program, "smooth_edges"), 1);
  if (view) {
    vr::Matrix scene{};
    rift_scene_matrix(view->camera, scene.data());
    Matrix const matrix = to_float(
      vr::multiply(vr::projection(eye, RIFT_NEAR, RIFT_FAR),
                   vr::multiply(vr::scale_distance(eye.view, 1 / CELL_SIZE), scene)));
    draw_landscape(machine, view->camera, matrix, true);
    if (m_solid_objects) {
      draw_models(machine, *view, time, matrix, true);
    } else {
      draw_billboards(machine, *view, time, matrix);
    }

    // Crosshair and shots are at infinity, so that both eyes and any place of the
    // head see them on the target
    draw_overlay(machine, view->camera, at_distance(vr::scale_distance(eye.view, 0), 1),
                 corners({VIEW_X, VIEW_Y, VIEW_WIDTH, VIEW_HEIGHT}, 1));
    if (m_black_surroundings) {
      unsigned const program = m_surroundings_program;
      glUseProgram(program);
      glUniformMatrix4fv(glGetUniformLocation(program, "matrix"), 1, GL_FALSE,
                         picture_matrix.data());
      glUniform4fv(glGetUniformLocation(program, "corners"), 1,
                   corners({VIEW_X, VIEW_Y, VIEW_WIDTH, VIEW_HEIGHT}, scale).data());
      for (int ring = 0; ring < 3; ++ring) {
        glUniform1i(glGetUniformLocation(program, "ring"), ring);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 10);
      }
    }
    for (Area const& area : {Area{VIEW_X, SCREEN_TOP, VIEW_WIDTH, VIEW_Y - SCREEN_TOP},
                             Area{VIEW_X, VIEW_BOTTOM, VIEW_WIDTH, SCREEN_BOTTOM - VIEW_BOTTOM}}) {
      draw_picture(area, picture_matrix, corners(area, scale));
    }
  } else {
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    draw_picture(whole, picture_matrix, corners(whole, scale));
  }

  if (menu) {
    unsigned const program = m_panel_program;
    glUseProgram(program);
    glBindTexture(GL_TEXTURE_2D, menu);
    glUniform1i(glGetUniformLocation(program, "panel"), 0);
    glUniformMatrix4fv(glGetUniformLocation(program, "matrix"), 1, GL_FALSE,
                       picture_matrix.data());
    glUniform4fv(glGetUniformLocation(program, "corners"), 1, corners(whole, scale).data());
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glBindVertexArray(m_empty_vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisable(GL_BLEND);
  }
  glBindVertexArray(0);
}
