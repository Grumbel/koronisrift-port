// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#include "drive.hpp"

#include <algorithm>
#include <fstream>
#include <system_error>

namespace fs = std::filesystem;

namespace {

// PETSCII names are stored on the host as "NAME.prg" with %XX escapes

constexpr std::string_view HEX = "0123456789ABCDEF";

std::string escape(std::string_view name)
{
  std::string result;
  for (char const c : name) {
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
      result += c;
    } else {
      auto const byte = static_cast<uint8_t>(c);
      result += '%';
      result += HEX[byte >> 4];
      result += HEX[byte & 15];
    }
  }
  return result;
}

std::string unescape(std::string_view text)
{
  std::string result;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '%' && i + 2 < text.size()) {
      auto const hi = HEX.find(text[i + 1]);
      auto const lo = HEX.find(text[i + 2]);
      if (hi != HEX.npos && lo != HEX.npos) {
        result += static_cast<char>(hi * 16 + lo);
        i += 2;
        continue;
      }
    }
    result += text[i];
  }
  return result;
}

std::vector<fs::path> find_saves(fs::path const& dir, std::string_view pattern)
{
  std::vector<fs::path> result;
  std::error_code ec;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    if (it->path().extension() == ".prg" &&
        cbm_match(pattern, unescape(it->path().stem().string()))) {
      result.push_back(it->path());
    }
  }
  std::ranges::sort(result);
  return result;
}

} // namespace

Drive::Drive(D64 disk, fs::path save_dir)
  : m_disk(std::move(disk)), m_save_dir(std::move(save_dir))
{}

fs::path Drive::save_path(std::string_view name) const
{
  return m_save_dir / (escape(name) + ".prg");
}

std::optional<Bytes> Drive::load(std::string_view pattern) const
{
  if (!m_save_dir.empty()) {
    auto const saves = find_saves(m_save_dir, pattern);
    if (!saves.empty()) {
      return read_file(saves.front());
    }
  }
  return m_disk.read(pattern);
}

bool Drive::open(std::string_view name)
{
  close();
  auto file = load(name);
  if (!file) {
    return false;
  }
  m_file = std::move(*file);
  return true;
}

void Drive::close()
{
  m_file.clear();
  m_pos = 0;
}

Drive::Read Drive::read()
{
  if (m_pos >= m_file.size()) {
    return {0, true, true};
  }
  uint8_t const value = m_file[m_pos++];
  return {value, m_pos == m_file.size(), false};
}

void Drive::command(std::string_view cmd)
{
  auto const colon = cmd.find(':');
  if (!cmd.starts_with('S') || colon == cmd.npos || m_save_dir.empty()) {
    return;
  }
  for (fs::path const& path : find_saves(m_save_dir, cmd.substr(colon + 1))) {
    std::error_code ec;
    fs::remove(path, ec);
  }
}

bool Drive::save(std::string_view name, Bytes const& data)
{
  if (m_save_dir.empty() || name.empty()) {
    return false;
  }
  std::error_code ec;
  fs::create_directories(m_save_dir, ec);
  std::ofstream out(save_path(name), std::ios::binary);
  out.write(reinterpret_cast<char const*>(data.data()), static_cast<std::streamsize>(data.size()));
  out.close();
  return !out.fail();
}
