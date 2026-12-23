// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using Bytes = std::vector<uint8_t>;

Bytes read_file(std::filesystem::path const& path);

/** Match a file name against a CBM DOS pattern ('?' and trailing '*') */
bool cbm_match(std::string_view pattern, std::string_view name);

/** Read-only access to the files in a 35 track .d64 disk image */
class D64
{
public:
  struct Entry
  {
    std::string name; // PETSCII, without padding
    int track;
    int sector;
  };

  explicit D64(Bytes data);

  std::vector<Entry> const& entries() const { return m_entries; }

  /** Content of the first file matching pattern, including load address */
  std::optional<Bytes> read(std::string_view pattern) const;

private:
  std::span<uint8_t const> sector(int track, int sector) const;

  Bytes m_data;
  std::vector<Entry> m_entries;
};
