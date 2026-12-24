// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "machine.hpp"

/** Directory with states of the whole machine, unlike the game's own saves
    they can be made at any time */
class SaveStates
{
public:
  struct Entry
  {
    std::filesystem::path path;
    std::string label; // place and time
  };

  explicit SaveStates(std::filesystem::path dir) : m_dir(std::move(dir)) {}

  /** Newest first, without files that are not states */
  std::vector<Entry> list() const;

  // These throw std::runtime_error, an existing state then stays as it is
  void create(Machine const& machine) const;
  void overwrite(std::filesystem::path const& path, Machine const& machine) const;
  void load(std::filesystem::path const& path, Machine& machine) const;

private:
  std::filesystem::path m_dir;
};
