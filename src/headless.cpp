// SPDX-FileCopyrightText: Ingo Ruhnke <grumbel@gmail.com>

// Run the game without window or sound, driven by a script on the command line

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <stdexcept>

#include "machine.hpp"

namespace {

constexpr char USAGE[] =
  "Usage: koronis-headless ROM_DIR DISK.d64 SAVE_DIR [COMMAND]...\n"
  "\n"
  "Commands, times are emulated seconds:\n"
  "  skip-intro      Answer the crack intro and trainer pages\n"
  "  run:SECONDS     Run\n"
  "  key:HEX         Press and release a key\n"
  "  joy:HEX         Hold joystick 1, 1=up 2=down 4=left 8=right 10=fire\n"
  "  shot:FILE.ppm   Write a screenshot\n"
  "  ram:FILE        Write the 64 KiB RAM\n"
  "  colors:N        Fail unless the screen has at least N colors\n";

void write_ppm(Machine const& machine, std::string const& path)
{
  std::vector<uint32_t> pixels;
  machine.render(pixels);
  std::ofstream out(path, std::ios::binary);
  out << "P6 " << machine.width() << ' ' << machine.height() << " 255\n";
  for (uint32_t const pixel : pixels) {
    char const rgb[3] = {static_cast<char>(pixel), static_cast<char>(pixel >> 8),
                         static_cast<char>(pixel >> 16)};
    out.write(rgb, 3);
  }
  if (!out.flush()) {
    throw std::runtime_error("cannot write " + path);
  }
}

size_t count_colors(Machine const& machine)
{
  std::vector<uint32_t> pixels;
  machine.render(pixels);
  std::ranges::sort(pixels);
  return static_cast<size_t>(std::ranges::unique(pixels).begin() - pixels.begin());
}

void execute(Machine& machine, std::string const& command)
{
  auto const colon = command.find(':');
  std::string const verb = command.substr(0, colon);
  std::string const arg = colon == command.npos ? "" : command.substr(colon + 1);

  if (verb == "skip-intro") {
    machine.skip_intro();
  } else if (verb == "run") {
    machine.run(std::stod(arg));
  } else if (verb == "key") {
    machine.tap_key(std::stoi(arg, nullptr, 16));
  } else if (verb == "joy") {
    machine.joystick(static_cast<uint8_t>(std::stoi(arg, nullptr, 16)), 0);
  } else if (verb == "shot") {
    write_ppm(machine, arg);
  } else if (verb == "ram") {
    std::ofstream(arg, std::ios::binary)
      .write(reinterpret_cast<char const*>(machine.sys().ram), sizeof(machine.sys().ram));
  } else if (verb == "colors") {
    size_t const colors = count_colors(machine);
    if (colors < std::stoul(arg)) {
      throw std::runtime_error("only " + std::to_string(colors) + " colors on screen");
    }
  } else {
    throw std::runtime_error("unknown command " + command);
  }
}

} // namespace

int main(int argc, char** argv)
try {
  if (argc < 4) {
    fputs(USAGE, stderr);
    return EXIT_FAILURE;
  }
  Machine machine(Roms::load(argv[1]), Drive(D64(read_file(argv[2])), argv[3]), 44100);
  machine.set_verbose(true);
  machine.autostart("KORONIS RIFT+");
  for (int i = 4; i < argc; ++i) {
    execute(machine, argv[i]);
  }
  return EXIT_SUCCESS;
} catch (std::exception const& err) {
  fprintf(stderr, "koronis-headless: %s\n", err.what());
  return EXIT_FAILURE;
}
