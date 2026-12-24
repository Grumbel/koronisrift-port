// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#pragma once

#include "d64.hpp"

/** File level replacement for the 1541. The disk image is never modified,
    saved files go to a host directory and shadow those on the disk. */
class Drive
{
public:
  Drive(D64 disk, std::filesystem::path save_dir);

  bool open(std::string_view name);
  void close();

  struct Read
  {
    uint8_t value;
    bool eof;   // value was the last byte
    bool error; // nothing to read
  };
  Read read();

  /** Execute a DOS command, only scratch ("S0:NAME") is supported */
  void command(std::string_view cmd);

  bool save(std::string_view name, Bytes const& data);

  std::optional<Bytes> load(std::string_view pattern) const;

  // The open file, for the state of the machine
  Bytes const& open_file() const { return m_file; }
  size_t open_pos() const { return m_pos; }
  void restore(Bytes file, size_t pos)
  {
    m_file = std::move(file);
    m_pos = pos;
  }

private:
  std::filesystem::path save_path(std::string_view name) const;

  D64 m_disk;
  std::filesystem::path m_save_dir;
  Bytes m_file;
  size_t m_pos = 0;
};
