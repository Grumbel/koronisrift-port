// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

#include "savestates.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <ctime>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <tuple>

#include <sys/stat.h>

namespace fs = std::filesystem;

namespace {

constexpr std::string_view PREFIX = "state-";
constexpr std::string_view EXTENSION = ".krs";

/** Number in the name of a state, 0 if it is another file */
int state_number(fs::path const& path)
{
  std::string const name = path.filename().string();
  if (!name.starts_with(PREFIX) || !name.ends_with(EXTENSION)) {
    return 0;
  }
  int number = 0;
  char const* const end = name.data() + name.size() - EXTENSION.size();
  auto const result = std::from_chars(name.data() + PREFIX.size(), end, number);
  return result.ptr == end && number > 0 ? number : 0;
}

template<typename Function>
void for_each_state(fs::path const& dir, Function function)
{
  std::error_code ec;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    if (int const number = state_number(it->path())) {
      function(number, it->path());
    }
  }
}

} // namespace

std::vector<SaveStates::Entry> SaveStates::list() const
{
  std::vector<std::tuple<std::time_t, int, Entry>> found;
  for_each_state(m_dir, [&](int number, fs::path const& path) {
    std::ifstream in(path, std::ios::binary);
    Bytes header(Machine::STATE_HEADER_SIZE);
    in.read(reinterpret_cast<char*>(header.data()), static_cast<std::streamsize>(header.size()));
    auto const rift = in ? Machine::state_rift(header) : std::nullopt;
    struct stat info{};
    std::tm local{};
    if (!rift || stat(path.c_str(), &info) != 0 || !localtime_r(&info.st_mtime, &local)) {
      return;
    }
    std::array<char, 32> time{};
    std::strftime(time.data(), time.size(), "%Y-%m-%d %H:%M", &local);
    std::string const place = *rift ? "Rift " + std::to_string(*rift) : "Intro";
    found.emplace_back(info.st_mtime, number,
                       Entry{path, place + std::string(9 - place.size(), ' ') + time.data()});
  });
  std::ranges::sort(found, [](auto const& a, auto const& b) {
    return std::tie(std::get<0>(a), std::get<1>(a)) > std::tie(std::get<0>(b), std::get<1>(b));
  });
  std::vector<Entry> result;
  for (auto& item : found) {
    result.push_back(std::move(std::get<Entry>(item)));
  }
  return result;
}

void SaveStates::create(Machine const& machine) const
{
  int last = 0;
  for_each_state(m_dir, [&](int number, fs::path const&) { last = std::max(last, number); });
  std::string number = std::to_string(last + 1);
  number.insert(0, number.size() < 3 ? 3 - number.size() : 0, '0');
  overwrite(m_dir / (std::string(PREFIX) + number + std::string(EXTENSION)), machine);
}

void SaveStates::overwrite(fs::path const& path, Machine const& machine) const
{
  Bytes const data = machine.save_state();
  std::error_code ec;
  fs::create_directories(m_dir, ec);
  // Never leave half a file under the final name
  fs::path temporary = path;
  temporary += ".tmp";
  std::ofstream out(temporary, std::ios::binary);
  out.write(reinterpret_cast<char const*>(data.data()), static_cast<std::streamsize>(data.size()));
  out.close();
  if (!out.fail()) {
    fs::rename(temporary, path, ec);
    if (!ec) {
      return;
    }
  }
  fs::remove(temporary, ec);
  throw std::runtime_error("cannot write " + path.string());
}

void SaveStates::load(fs::path const& path, Machine& machine) const
{
  machine.load_state(read_file(path));
}
