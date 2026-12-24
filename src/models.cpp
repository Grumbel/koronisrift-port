// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#include "models.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>
#include <utility>

namespace {

constexpr int SIDES = 40; // of a section
constexpr float CENTER = SHAPE_WIDTH / 2.0f;

using Mask = std::array<bool, SHAPE_WIDTH * SHAPE_HEIGHT>;

bool get(Mask const& mask, int x, int y)
{
  return x >= 0 && x < SHAPE_WIDTH && y >= 0 && y < SHAPE_HEIGHT &&
         mask[static_cast<size_t>(y * SHAPE_WIDTH + x)];
}

void set(Mask& mask, int x, int y, bool value)
{
  mask[static_cast<size_t>(y * SHAPE_WIDTH + x)] = value;
}

/** Pixels in a row, from left to before right */
struct Run
{
  int left, right;
};

/** Runs of successive rows that belong together */
struct Part
{
  int first_row = 0;
  std::vector<Run> runs;
};

struct Section
{
  float y;
  float left, right;
  float depth; // half of it, columns
  float row;   // that has the colors
};

/** Barrels, arms and the like: longer than high, and at most a few rows. They are
    parts of their own, otherwise the body would get a disc there. */
Mask find_barrels(Mask const& all)
{
  constexpr int BODY_COLUMNS = 3;
  constexpr int BODY_ROWS = 6;
  constexpr int MIN_LENGTH = 3;

  // What a block of the size of a body fits into is not one
  Mask rest = all;
  for (int y = 0; y + BODY_ROWS <= SHAPE_HEIGHT; ++y) {
    for (int x = 0; x + BODY_COLUMNS <= SHAPE_WIDTH; ++x) {
      bool fits = true;
      for (int i = 0; i < BODY_ROWS * BODY_COLUMNS && fits; ++i) {
        fits = get(all, x + i % BODY_COLUMNS, y + i / BODY_COLUMNS);
      }
      for (int i = 0; i < BODY_ROWS * BODY_COLUMNS && fits; ++i) {
        set(rest, x + i % BODY_COLUMNS, y + i / BODY_COLUMNS, false);
      }
    }
  }

  Mask barrels{};
  Mask todo = rest;
  for (int start = 0; start < SHAPE_WIDTH * SHAPE_HEIGHT; ++start) {
    if (!todo[static_cast<size_t>(start)]) {
      continue;
    }
    std::vector<int> pixels{start};
    todo[static_cast<size_t>(start)] = false;
    bool at_body = false;
    int left = SHAPE_WIDTH;
    int right = 0;
    int bottom = SHAPE_HEIGHT;
    int top = 0;
    for (size_t i = 0; i < pixels.size(); ++i) {
      int const x = pixels[i] % SHAPE_WIDTH;
      int const y = pixels[i] / SHAPE_WIDTH;
      left = std::min(left, x);
      right = std::max(right, x + 1);
      bottom = std::min(bottom, y);
      top = std::max(top, y + 1);
      for (auto const& [dx, dy] : {std::pair{-1, 0}, {1, 0}, {0, -1}, {0, 1}}) {
        if (get(todo, x + dx, y + dy)) {
          set(todo, x + dx, y + dy, false);
          pixels.push_back((y + dy) * SHAPE_WIDTH + x + dx);
        }
        at_body |= dx != 0 && get(all, x + dx, y + dy) && !get(rest, x + dx, y + dy);
      }
    }
    if (at_body && right - left >= MIN_LENGTH && top - bottom <= BODY_ROWS) {
      for (int const pixel : pixels) {
        barrels[static_cast<size_t>(pixel)] = true;
      }
    }
  }
  return barrels;
}

std::vector<Run> find_runs(Mask const& mask, int y)
{
  std::vector<Run> runs;
  for (int x = 0; x < SHAPE_WIDTH; ++x) {
    if (get(mask, x, y)) {
      if (!get(mask, x - 1, y)) {
        runs.push_back({x, x});
      }
      runs.back().right = x + 1;
    }
  }
  return runs;
}

bool touches(Run const& a, Run const& b)
{
  return a.left < b.right && b.left < a.right;
}

/** Runs continue in the next row if there is just one on each side, and if it has
    a similar size */
std::vector<Part> find_parts(Mask const& mask)
{
  constexpr int MAX_STEP = 3;

  std::vector<Part> parts;
  std::vector<Run> below;
  std::vector<size_t> below_parts;
  for (int y = 0; y < SHAPE_HEIGHT; ++y) {
    std::vector<Run> const runs = find_runs(mask, y);
    std::vector<size_t> run_parts;
    for (Run const& run : runs) {
      std::optional<size_t> found;
      for (size_t i = 0; i < below.size(); ++i) {
        Run const& other = below[i];
        auto const count = [&](std::vector<Run> const& list, Run const& to) {
          return std::ranges::count_if(list, [&](Run const& r) { return touches(r, to); });
        };
        if (touches(run, other) && count(below, run) == 1 && count(runs, other) == 1 &&
            std::abs(run.left - other.left) <= MAX_STEP &&
            std::abs(run.right - other.right) <= MAX_STEP) {
          found = below_parts[i];
        }
      }
      if (!found) {
        found = parts.size();
        parts.push_back({y, {}});
      }
      parts[*found].runs.push_back(run);
      run_parts.push_back(*found);
    }
    below = runs;
    below_parts = run_parts;
  }
  return parts;
}

/** Remove the steps of the pixels, but keep both ends */
void smooth(std::vector<float>& values)
{
  for (int pass = 0; pass < 3; ++pass) {
    std::vector<float> const old = values;
    for (size_t i = 1; i + 1 < values.size(); ++i) {
      values[i] = (old[i - 1] + 2 * old[i] + old[i + 1]) / 4;
    }
  }
}

/** Hips and shoulders are wide, but only as deep as the body between the legs or
    arms. Gives half of the depth, or nothing if the part is not a joint. */
std::optional<float> joint_depth(std::vector<Part> const& parts, Part const& joint)
{
  constexpr size_t MAX_ROWS = 8;

  if (joint.runs.size() > MAX_ROWS) {
    return std::nullopt;
  }
  bool branches = false;
  int widest = 0;
  int const last_row = joint.first_row + static_cast<int>(joint.runs.size()) - 1;
  for (auto const& [end, row] : {std::pair{joint.runs.front(), joint.first_row - 1},
                                 std::pair{joint.runs.back(), last_row + 1}}) {
    int count = 0;
    for (Part const& part : parts) {
      int const i = row - part.first_row;
      if (i < 0 || i >= static_cast<int>(part.runs.size())) {
        continue;
      }
      Run const& run = part.runs[static_cast<size_t>(i)];
      if (touches(run, end)) {
        ++count;
        widest = std::max(widest, run.right - run.left);
      }
    }
    branches |= count > 1;
  }
  return branches ? std::optional(static_cast<float>(widest) / 2) : std::nullopt;
}

std::vector<Section> make_sections(Part const& part, bool barrel, std::optional<float> max_depth)
{
  constexpr float BEVEL = 0.8f;    // size of the ends
  constexpr float FLATTENED = 0.7f; // bodies that only have a side view

  std::vector<float> left;
  std::vector<float> right;
  float widest = 0;
  float off_center = 0;
  for (Run const& run : part.runs) {
    left.push_back(static_cast<float>(run.left));
    right.push_back(static_cast<float>(run.right));
    widest = std::max(widest, right.back() - left.back());
    off_center = std::max(off_center, std::abs((left.back() + right.back()) / 2 - CENTER));
  }
  smooth(left);
  smooth(right);

  auto const count = static_cast<float>(part.runs.size());
  // Lying tubes in the middle of a picture. At the bottom these are feet or shadows
  bool const lying = off_center > 1.4f && part.first_row > 3 &&
                     count < widest * SHAPE_PIXEL_ASPECT * 0.35f;
  bool const flattened = off_center > 1.5f && widest > 6;

  std::vector<Section> sections;
  for (size_t i = 0; i < part.runs.size(); ++i) {
    float const row = static_cast<float>(i) + 0.5f;
    float depth = (right[i] - left[i]) / 2;
    if (barrel || lying) {
      float const height = 2 * row / count - 1;
      float const tube = std::sqrt(1 - height * height) * count / 2 / SHAPE_PIXEL_ASPECT;
      depth = std::min(depth, std::max(tube, 0.3f));
    } else if (flattened) {
      depth *= FLATTENED;
    }
    depth = std::min(depth, max_depth.value_or(depth));
    float const y = static_cast<float>(part.first_row) + row;
    sections.push_back({y, left[i], right[i], depth, y});
  }
  auto const add_end = [&](Section end, float y) {
    float const inset = (end.right - end.left) / 2 * (1 - BEVEL);
    end.y = y;
    end.left += inset;
    end.right -= inset;
    end.depth *= BEVEL;
    return end;
  };
  Section const bottom = add_end(sections.front(), sections.front().y - 0.5f);
  Section const top = add_end(sections.back(), sections.back().y + 0.5f);
  sections.insert(sections.begin(), bottom);
  sections.push_back(top);
  return sections;
}

void add_part(std::vector<ModelVertex>& out, std::vector<Section> const& sections, float fold)
{
  auto const vertex = [&](size_t i, int side, float size) {
    Section const& s = sections[i];
    Section const& below = sections[i > 0 ? i - 1 : i];
    Section const& above = sections[std::min(i + 1, sections.size() - 1)];
    float const angle = static_cast<float>(side % SIDES) * 2 * std::numbers::pi_v<float> / SIDES;
    float const c = std::cos(angle);
    float const n = std::sin(angle);
    float const half = (s.right - s.left) / 2;
    float const middle = (s.left + s.right) / 2;

    // Tangents along the outline to the next side and to the next section
    auto const point = [&](Section const& at) {
      return std::pair{(at.left + at.right) / 2 + c * (at.right - at.left) / 2, n * at.depth};
    };
    auto const [x0, z0] = point(below);
    auto const [x1, z1] = point(above);
    float const up_x = (x1 - x0) * SHAPE_PIXEL_ASPECT;
    float const up_z = (z1 - z0) * SHAPE_PIXEL_ASPECT;
    float const up_y = above.y - below.y;
    float const nx = c * s.depth * up_y;
    float const nz = n * half * up_y;
    float const ny = -(up_x * c * s.depth + up_z * n * half);
    float const length = std::max(std::hypot(nx, ny, nz), 1e-6f);
    return ModelVertex{middle + c * half * size - CENTER, s.y, n * s.depth * size,
                       nx / length, ny / length, nz / length, c * size, n * size,
                       middle, half, s.row, fold};
  };

  for (size_t i = 0; i + 1 < sections.size(); ++i) {
    for (int side = 0; side < SIDES; ++side) {
      ModelVertex const a = vertex(i, side, 1);
      ModelVertex const b = vertex(i, side + 1, 1);
      ModelVertex const c = vertex(i + 1, side, 1);
      ModelVertex const d = vertex(i + 1, side + 1, 1);
      out.insert(out.end(), {a, b, c, b, d, c});
    }
  }
  for (bool const top : {false, true}) {
    size_t const i = top ? sections.size() - 1 : 0;
    for (int side = 0; side < SIDES; ++side) {
      for (auto [at, size] : {std::pair{side, 0.0f}, {side, 1.0f}, {side + 1, 1.0f}}) {
        ModelVertex v = vertex(i, at, size);
        v.nx = v.nz = 0;
        v.ny = top ? 1.0f : -1.0f;
        out.push_back(v);
      }
    }
  }
}

} // namespace

std::vector<ModelVertex> build_model(Shape const& shape)
{
  // How much of the picture the front shows, the sides repeat it. All four sides
  // of a symmetric shape look the same, others should look like the picture.
  constexpr float FOLD_SYMMETRIC = 0.7071f;
  constexpr float FOLD = 0.9f;

  Mask all{};
  std::ranges::transform(shape, all.begin(), [](uint8_t color) { return color != 0; });
  int differences = 0;
  int rows = 0;
  for (int y = 0; y < SHAPE_HEIGHT; ++y) {
    auto const runs = find_runs(all, y);
    if (!runs.empty()) {
      differences += std::abs(runs.front().left + runs.back().right - SHAPE_WIDTH);
      ++rows;
    }
  }
  bool const symmetric = differences <= rows * 5 / 4; // some are off by one

  Mask const barrels = symmetric ? Mask{} : find_barrels(all);
  Mask bodies = all;
  for (size_t i = 0; i < all.size(); ++i) {
    bodies[i] = all[i] && !barrels[i];
  }

  std::vector<ModelVertex> vertices;
  std::vector<Part> const parts = find_parts(bodies);
  for (Part const& part : parts) {
    add_part(vertices, make_sections(part, false, joint_depth(parts, part)), symmetric ? FOLD_SYMMETRIC : FOLD);
  }
  for (Part const& part : find_parts(barrels)) {
    add_part(vertices, make_sections(part, true, std::nullopt), FOLD);
  }
  return vertices;
}
