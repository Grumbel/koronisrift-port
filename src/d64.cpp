// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#include "d64.hpp"

#include <fstream>
#include <iterator>
#include <stdexcept>

namespace {

constexpr int TRACKS = 35;
constexpr int SECTORS = 683;
constexpr int DIR_TRACK = 18;

int sectors_per_track(int track)
{
  return track < 18 ? 21 : track < 25 ? 19 : track < 31 ? 18 : 17;
}

} // namespace

Bytes read_file(std::filesystem::path const& path)
{
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    throw std::runtime_error("cannot open " + path.string());
  }
  Bytes data(std::istreambuf_iterator<char>(in), {});
  if (in.bad()) {
    throw std::runtime_error("cannot read " + path.string());
  }
  return data;
}

bool cbm_match(std::string_view pattern, std::string_view name)
{
  for (size_t i = 0; i < pattern.size(); ++i) {
    if (pattern[i] == '*') {
      return true;
    }
    if (i >= name.size() || (pattern[i] != '?' && pattern[i] != name[i])) {
      return false;
    }
  }
  return pattern.size() == name.size();
}

D64::D64(Bytes data)
  : m_data(std::move(data))
{
  if (m_data.size() < SECTORS * 256) {
    throw std::runtime_error("not a 35 track .d64 image");
  }

  int track = DIR_TRACK;
  int sec = 1;
  for (int count = 0; track != 0; ++count) {
    if (count > SECTORS) {
      throw std::runtime_error("directory loop in .d64 image");
    }
    auto const block = sector(track, sec);
    for (size_t i = 0; i < 8; ++i) {
      auto const entry = block.subspan(i * 32, 32);
      if ((entry[2] & 0x07) == 0) { // deleted
        continue;
      }
      std::string name(entry.begin() + 5, entry.begin() + 21);
      name.erase(std::min(name.find('\xa0'), name.size()));
      m_entries.push_back({std::move(name), entry[3], entry[4]});
    }
    track = block[0];
    sec = block[1];
  }
}

std::span<uint8_t const> D64::sector(int track, int sector) const
{
  if (track < 1 || track > TRACKS || sector >= sectors_per_track(track)) {
    throw std::runtime_error("bad sector link in .d64 image");
  }
  size_t offset = static_cast<size_t>(sector);
  for (int t = 1; t < track; ++t) {
    offset += static_cast<size_t>(sectors_per_track(t));
  }
  return std::span(m_data).subspan(offset * 256, 256);
}

std::optional<Bytes> D64::read(std::string_view pattern) const
{
  for (Entry const& entry : m_entries) {
    if (!cbm_match(pattern, entry.name)) {
      continue;
    }
    Bytes result;
    int track = entry.track;
    int sec = entry.sector;
    for (int count = 0; track != 0; ++count) {
      if (count > SECTORS) {
        throw std::runtime_error("file loop in .d64 image");
      }
      auto const block = sector(track, sec);
      track = block[0];
      sec = block[1];
      // the last sector stores the index of its last byte instead of a link
      size_t const end = track != 0 ? 256 : std::max(sec + 1, 2);
      result.insert(result.end(), block.begin() + 2, block.begin() + static_cast<long>(end));
    }
    return result;
  }
  return std::nullopt;
}
